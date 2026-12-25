// Copyright (c) Choreo contributors

#include "choreo/document/persistence_service.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "choreo/async/callback.hpp"

namespace choreo::document::persistence {
namespace {

using namespace application;

std::string ExceptionMessage(std::exception_ptr error) {
  try {
    std::rethrow_exception(error);
  } catch (const std::exception& exception) {
    return exception.what();
  } catch (...) {
    return "unknown persistence error";
  }
}

bool HasFiles(const SaveSet& set) {
  return set.project || set.variables || !set.trajectories.empty();
}

}  // namespace

// Mutable scheduling state is confined to the sequential executor. A batch
// carries the captured snapshot and worker results back to that executor.
struct PersistenceService::State : std::enable_shared_from_this<State> {
  struct Batch {
    ProjectToken token;
    std::shared_ptr<const Document> snapshot;
    DocumentFiles files;
    SaveSet selected;
    PendingTrajectoryFiles changes;
    PendingTrajectoryFiles completed;
    std::map<std::string, std::string> deletionErrors;
    std::optional<SerializedDocument> serialized;
    std::optional<SaveResult> result;
  };

  State(DocumentCoordinator& coordinator, SequentialExecutor& executor,
        filesystem::FilesystemQueue& filesystemQueue)
      : coordinator{coordinator},
        executor{executor},
        filesystemQueue{filesystemQueue} {}

  void RequireExecutorContext() const {
    if (!executor.IsCurrent()) {
      throw std::logic_error(
          "persistence service requires its executor context");
    }
  }

  // Publish a per-file or overall save status for the current project token.
  void Status(const std::string& id, ServiceStatusState state,
              const std::string& message) {
    auto result = coordinator.PublishStatus(
        {ServiceKind::persistence, id, state, std::nullopt, message}, token);
    if (const auto* error = std::get_if<CoordinatorError>(&result)) {
      throw std::runtime_error(error->message);
    }
  }

  // Deliver the outstanding flush result once and clear the flushing state.
  void FinishFlush(OperationResult<std::monostate> result) {
    if (flushCompletion) {
      auto completion = std::move(flushCompletion);
      flushCompletion = {};
      flushing = false;
      completion(std::move(result));
    }
  }

  // Once all batches drain, report any flush error, pending file changes, or
  // dirty files; otherwise complete successfully.
  void MaybeFinishFlush() {
    if (!flushing || inFlight || pending) {
      return;
    }
    if (flushError) {
      FinishFlush(std::exchange(flushError, {}).value());
      return;
    }
    const auto changes = coordinator.GetPendingTrajectoryFiles(token);
    if (const auto* error = std::get_if<CoordinatorError>(&changes)) {
      FinishFlush(*error);
      return;
    }
    const auto& files = std::get<PendingTrajectoryFiles>(changes);
    if (!files.create.empty() || !files.remove.empty()) {
      FinishFlush(CoordinatorError{
          CoordinatorErrorCode::operation_failed,
          "one or more trajectory file changes could not be saved"});
      return;
    }
    const auto result = coordinator.GetView();
    if (const auto* error = std::get_if<CoordinatorError>(&result)) {
      FinishFlush(*error);
      return;
    }
    const auto& view = std::get<DocumentView>(result);
    if (view.dirty.project || view.dirty.variables ||
        std::any_of(view.dirty.trajectories.begin(),
                    view.dirty.trajectories.end(),
                    [](const auto& item) { return item.second; })) {
      FinishFlush(
          CoordinatorError{CoordinatorErrorCode::operation_failed,
                           "one or more document files could not be saved"});
    } else {
      FinishFlush(std::monostate{});
    }
  }

  // Stop the current scheduling attempt, publish its failure, and fail a
  // waiting flush. A later retry or document notification can schedule work.
  void Fail(std::exception_ptr error) {
    inFlight = false;
    pending = false;
    const auto message = ExceptionMessage(error);
    try {
      Status("save", ServiceStatusState::failed, message);
    } catch (const std::exception& statusError) {
      std::cerr << "Cannot publish persistence failure: " << statusError.what()
                << '\n';
    } catch (...) {
      std::cerr << "Cannot publish persistence failure\n";
    }
    if (flushing) {
      flushError =
          CoordinatorError{CoordinatorErrorCode::operation_failed, message};
      MaybeFinishFlush();
    }
  }

  // Suppress a repeat attempt for a file that failed on this exact snapshot.
  bool ShouldAttempt(const std::string& id,
                     const std::shared_ptr<const Document>& snapshot) const {
    const auto failed = failedAt.find(id);
    return failed == failedAt.end() || failed->second != snapshot;
  }

  // Record or clear the failed snapshot and publish the file's terminal status.
  void ReportResult(const std::string& id,
                    const std::optional<std::string>& error,
                    const std::shared_ptr<const Document>& snapshot,
                    const char* success) {
    if (error) {
      failedAt.insert_or_assign(id, snapshot);
    } else {
      failedAt.erase(id);
    }
    Status(id,
           error ? ServiceStatusState::failed : ServiceStatusState::succeeded,
           error.value_or(success));
  }

  // Apply completed deletions, successful creations, saved baselines, and
  // per-file statuses. Schedule another batch when newer or pending work
  // exists.
  void Complete(const std::shared_ptr<Batch>& batch, std::exception_ptr error) {
    try {
      if (!batch->completed.remove.empty()) {
        const auto result =
            coordinator.CompleteTrajectoryFiles(batch->completed, batch->token);
        if (const auto* failure = std::get_if<CoordinatorError>(&result)) {
          throw std::runtime_error(failure->message);
        }
        pending = true;
      }
      for (const auto& [id, path] : batch->changes.remove) {
        const auto failure = batch->deletionErrors.find(id);
        if (failure != batch->deletionErrors.end()) {
          ReportResult("trajectory:" + id, failure->second, batch->snapshot,
                       "deleted");
        } else if (batch->completed.remove.contains(id)) {
          ReportResult("trajectory:" + id, std::nullopt, batch->snapshot,
                       "deleted");
        } else if (error) {
          ReportResult("trajectory:" + id, ExceptionMessage(error),
                       batch->snapshot, "deleted");
        }
      }
      if (error) {
        const auto message = ExceptionMessage(error);
        if (batch->selected.project) {
          ReportResult("project", message, batch->snapshot, "saved");
        }
        if (batch->selected.variables) {
          ReportResult("variables", message, batch->snapshot, "saved");
        }
        for (const auto& id : batch->selected.trajectories) {
          ReportResult("trajectory:" + id, message, batch->snapshot, "saved");
        }
        inFlight = false;
        if (pending) {
          Schedule();
        } else {
          MaybeFinishFlush();
        }
        return;
      }
      if (HasFiles(batch->selected)) {
        if (!batch->serialized || !batch->result) {
          throw std::logic_error("persistence worker returned no save result");
        }
        const auto& result = *batch->result;
        PendingTrajectoryFiles created;
        for (const auto& id : batch->selected.trajectories) {
          const auto failure = result.trajectoryErrors.find(id);
          const bool succeeded = failure == result.trajectoryErrors.end();
          if (succeeded) {
            newTrajectories.erase(id);
            const auto create = batch->changes.create.find(id);
            if (create != batch->changes.create.end()) {
              created.create.emplace(*create);
            }
          }
        }
        if (!created.create.empty()) {
          const auto completed =
              coordinator.CompleteTrajectoryFiles(created, batch->token);
          if (const auto* failure = std::get_if<CoordinatorError>(&completed)) {
            throw std::runtime_error(failure->message);
          }
        }
        const auto recorded =
            coordinator.RecordSavedFiles(std::move(*batch->serialized),
                                         batch->selected, result, batch->token);
        if (const auto* failure = std::get_if<CoordinatorError>(&recorded)) {
          throw std::runtime_error(failure->message);
        }
        if (batch->selected.project) {
          ReportResult("project", result.projectError, batch->snapshot,
                       "saved");
        }
        if (batch->selected.variables) {
          ReportResult("variables", result.variablesError, batch->snapshot,
                       "saved");
        }
        for (const auto& id : batch->selected.trajectories) {
          const auto failure = result.trajectoryErrors.find(id);
          ReportResult("trajectory:" + id,
                       failure == result.trajectoryErrors.end()
                           ? std::nullopt
                           : std::optional<std::string>{failure->second},
                       batch->snapshot, "saved");
        }
        if (std::get<DocumentView>(recorded).snapshot != batch->snapshot) {
          pending = true;
        }
      }
      inFlight = false;
      if (pending) {
        Schedule();
      } else {
        MaybeFinishFlush();
      }
    } catch (...) {
      Fail(std::current_exception());
    }
  }

  // Capture the current project, file paths, snapshot, and pending file
  // changes. Select dirty files not suppressed by a previous failure, then
  // delete pending trajectories and serialize/save selected files on the
  // worker. New trajectory files wait until all pending deletions have
  // completed.
  void Start() {
    if (!accepting || (quiescing && !flushing) || !hasProjectFiles) {
      inFlight = false;
      pending = false;
      if (!hasProjectFiles && flushing) {
        FinishFlush(std::monostate{});
      } else {
        MaybeFinishFlush();
      }
      return;
    }
    if (std::exchange(forceNext, false)) {
      failedAt.clear();
    }
    const auto viewResult = coordinator.GetView();
    if (const auto* error = std::get_if<CoordinatorError>(&viewResult)) {
      throw std::runtime_error(error->message);
    }
    const auto& view = std::get<DocumentView>(viewResult);
    if (view.projectToken != token) {
      throw std::runtime_error("project changed before autosave");
    }
    const auto projectFilesResult = coordinator.GetProjectFiles();
    if (const auto* error =
            std::get_if<CoordinatorError>(&projectFilesResult)) {
      throw std::runtime_error(error->message);
    }
    const auto& projectFiles =
        std::get<std::optional<DocumentFiles>>(projectFilesResult);
    if (!projectFiles || !CompatibleDocumentFiles(files, *projectFiles)) {
      throw std::runtime_error("persistence file paths changed");
    }
    files = *projectFiles;
    const auto changesResult = coordinator.GetPendingTrajectoryFiles(token);
    if (const auto* error = std::get_if<CoordinatorError>(&changesResult)) {
      throw std::runtime_error(error->message);
    }
    auto batch = std::make_shared<Batch>();
    batch->token = token;
    batch->snapshot = view.snapshot;
    batch->files = files;
    const auto& changes = std::get<PendingTrajectoryFiles>(changesResult);
    batch->changes.create = changes.create;
    for (const auto& [id, path] : changes.remove) {
      if (ShouldAttempt("trajectory:" + id, view.snapshot)) {
        batch->changes.remove.emplace(id, path);
      }
    }
    batch->selected.project =
        view.dirty.project && ShouldAttempt("project", view.snapshot);
    batch->selected.variables =
        view.dirty.variables && ShouldAttempt("variables", view.snapshot);
    for (const auto& [id, dirty] : view.dirty.trajectories) {
      if (!dirty || !ShouldAttempt("trajectory:" + id, view.snapshot)) {
        continue;
      }
      const bool isNew =
          newTrajectories.contains(id) || changes.create.contains(id);
      if (isNew && !changes.remove.empty()) {
        continue;
      }
      batch->selected.trajectories.insert(id);
      if (isNew) {
        batch->selected.newTrajectories.insert(id);
      }
    }
    pending = false;
    if (!HasFiles(batch->selected) && batch->changes.remove.empty()) {
      inFlight = false;
      MaybeFinishFlush();
      return;
    }
    if (batch->selected.project) {
      Status("project", ServiceStatusState::running, "saving");
    }
    if (batch->selected.variables) {
      Status("variables", ServiceStatusState::running, "saving");
    }
    for (const auto& id : batch->selected.trajectories) {
      Status("trajectory:" + id, ServiceStatusState::running, "saving");
    }
    for (const auto& [id, path] : batch->changes.remove) {
      Status("trajectory:" + id, ServiceStatusState::running, "deleting");
    }
    auto state = shared_from_this();
    filesystemQueue.RunPhase(
        [batch] {
          for (const auto& [id, path] : batch->changes.remove) {
            try {
              DeleteTrajectoryFileIfPresent(path);
              batch->completed.remove.emplace(id, path);
            } catch (const std::exception& error) {
              batch->deletionErrors.emplace(id, error.what());
            }
          }
          if (HasFiles(batch->selected)) {
            batch->serialized = SerializeDocument(*batch->snapshot);
            batch->result = SaveSerializedSet(batch->files, *batch->serialized,
                                              batch->selected);
          }
        },
        [state, batch](std::exception_ptr error) {
          state->Complete(batch, std::move(error));
        });
  }

  // Coalesce requests behind one queued or running batch. Start captures the
  // snapshot only when the operation reaches the front of the filesystem FIFO.
  void Schedule() {
    if (!accepting || (quiescing && !flushing) || !pending || inFlight) {
      return;
    }
    inFlight = true;
    auto state = shared_from_this();
    try {
      filesystemQueue.Enqueue([state] {
        try {
          state->Start();
        } catch (...) {
          state->Fail(std::current_exception());
        }
      });
    } catch (...) {
      inFlight = false;
      throw;
    }
  }

  OperationResult<std::monostate> UseProjectFiles(
      DocumentFiles files, ProjectToken token,
      std::set<std::string> newTrajectories);

  DocumentCoordinator& coordinator;
  SequentialExecutor& executor;
  filesystem::FilesystemQueue& filesystemQueue;
  DocumentFiles files;
  ProjectToken token;
  std::set<std::string> newTrajectories;
  std::optional<std::uint64_t> documentSubscription;
  std::uint64_t projectFilesSubscription = 0;
  std::atomic_bool accepting{true};
  bool quiescing = false;
  bool flushing = false;
  std::function<void(OperationResult<std::monostate>)> flushCompletion;
  std::optional<CoordinatorError> flushError;
  bool hasProjectFiles = false;
  // pending coalesces requests; inFlight includes a batch waiting in the FIFO.
  bool pending = false;
  bool inFlight = false;
  // A retry or flush clears failure suppression when the next batch starts.
  bool forceNext = false;
  std::map<std::string, std::shared_ptr<const Document>> failedAt;
};

// Observe coordinator file paths; their removal clears pending requests, while
// new paths connect document notifications to autosave scheduling.
PersistenceService::PersistenceService(
    DocumentCoordinator& coordinator, SequentialExecutor& executor,
    filesystem::FilesystemQueue& filesystemQueue)
    : state_{std::make_shared<State>(coordinator, executor, filesystemQueue)} {
  state_->RequireExecutorContext();
  coordinator.AttachFilesystemQueue(filesystemQueue);
  std::weak_ptr<State> weakState = state_;
  state_->projectFilesSubscription = coordinator.SubscribeProjectFiles(
      [weakState](const ProjectFilesEvent& event) {
        if (const auto state = weakState.lock()) {
          if (!event.files) {
            state->hasProjectFiles = false;
            state->pending = false;
            state->failedAt.clear();
            return;
          }
          auto result =
              state->UseProjectFiles(*event.files, event.projectToken, {});
          if (const auto* error = std::get_if<CoordinatorError>(&result)) {
            throw std::runtime_error(error->message);
          }
        }
      });
}

PersistenceService::~PersistenceService() = default;

// Validate the token and compatible paths, install or update the document
// subscription, and schedule a save for the current snapshot.
OperationResult<std::monostate> PersistenceService::State::UseProjectFiles(
    DocumentFiles files, ProjectToken token,
    std::set<std::string> newTrajectories) {
  RequireExecutorContext();
  if (!accepting) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "persistence service is stopped"};
  }
  if (inFlight && (!hasProjectFiles || this->token != token)) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "save must finish before changing file paths"};
  }
  const auto current = coordinator.GetView();
  if (const auto* error = std::get_if<CoordinatorError>(&current))
    return *error;
  if (std::get<DocumentView>(current).projectToken != token) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "file paths belong to a stale project"};
  }
  const bool sameProject = hasProjectFiles && this->token == token;
  if (sameProject) {
    if (!CompatibleDocumentFiles(this->files, files)) {
      return CoordinatorError{CoordinatorErrorCode::operation_failed,
                              "existing file paths require a project reload"};
    }
    this->files = std::move(files);
    this->newTrajectories.insert(newTrajectories.begin(),
                                 newTrajectories.end());
    pending = true;
    Schedule();
    return std::monostate{};
  }
  if (documentSubscription) {
    auto unsubscribed = coordinator.Unsubscribe(*documentSubscription);
    if (const auto* error = std::get_if<CoordinatorError>(&unsubscribed)) {
      return *error;
    }
  }
  this->files = std::move(files);
  this->token = token;
  this->newTrajectories = std::move(newTrajectories);
  failedAt.clear();
  hasProjectFiles = true;
  std::weak_ptr<State> weakState = shared_from_this();
  const auto subscription =
      coordinator.Subscribe([weakState](const DocumentEvent&) {
        if (const auto state = weakState.lock()) {
          state->pending = true;
          state->Schedule();
        }
      });
  documentSubscription = subscription.id;
  pending = true;
  Schedule();
  return std::monostate{};
}

OperationResult<std::monostate> PersistenceService::UseProjectFiles(
    DocumentFiles files, ProjectToken token,
    std::set<std::string> newTrajectories) {
  state_->RequireExecutorContext();
  const auto current = state_->coordinator.GetProjectFiles();
  if (const auto* error = std::get_if<CoordinatorError>(&current)) {
    return *error;
  }
  const auto& projectFiles = std::get<std::optional<DocumentFiles>>(current);
  if (!projectFiles || projectFiles->project != files.project ||
      projectFiles->variables != files.variables ||
      projectFiles->trajectories != files.trajectories) {
    return CoordinatorError{
        CoordinatorErrorCode::operation_failed,
        "persistence file paths must match the coordinator's project files"};
  }
  return state_->UseProjectFiles(std::move(files), token,
                                 std::move(newTrajectories));
}

OperationResult<std::monostate> PersistenceService::Retry() {
  state_->RequireExecutorContext();
  if (!state_->accepting || state_->quiescing || !state_->hasProjectFiles) {
    return CoordinatorError{CoordinatorErrorCode::operation_failed,
                            "persistence service has no project file paths"};
  }
  state_->pending = true;
  state_->forceNext = true;
  state_->Schedule();
  return std::monostate{};
}

void PersistenceService::Quiesce() {
  state_->RequireExecutorContext();
  state_->quiescing = true;
  state_->pending = false;
  state_->forceNext = false;
}

// Register one flush completion and force the next batch to retry failures.
void PersistenceService::BeginFlush(
    std::function<void(OperationResult<std::monostate>)> completion) {
  state_->RequireExecutorContext();
  if (!completion || !state_->accepting || !state_->quiescing ||
      state_->flushCompletion) {
    throw std::logic_error("persistence flush requires a quiesced service");
  }
  state_->flushCompletion = std::move(completion);
  state_->flushing = true;
  state_->flushError.reset();
  state_->pending = true;
  state_->forceNext = true;
  try {
    state_->Schedule();
  } catch (...) {
    state_->flushCompletion = {};
    state_->flushing = false;
    throw;
  }
}

coro::task<OperationResult<std::monostate>> PersistenceService::FlushAsync() {
  using Result = OperationResult<std::monostate>;
  using Awaiter = choreo::async::CallbackAwaiter<Result>;
  auto outcome = co_await Awaiter{
      state_->executor, {}, [this](Awaiter::Completion completion) {
        BeginFlush([completion = std::move(completion)](Result result) mutable {
          completion(std::move(result));
        });
      }};
  if (const auto* failure =
          std::get_if<choreo::async::CallbackFailure>(&outcome)) {
    std::rethrow_exception(failure->Error());
  }
  if (std::holds_alternative<choreo::async::CallbackCancelled>(outcome)) {
    throw std::logic_error("critical persistence flush was cancelled");
  }
  co_return std::get<Result>(std::move(outcome));
}

OperationResult<std::monostate> PersistenceService::Shutdown() {
  state_->RequireExecutorContext();
  if (state_->inFlight || state_->flushCompletion) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "save must finish before persistence shutdown"};
  }
  if (!state_->accepting) {
    return std::monostate{};
  }
  if (state_->documentSubscription) {
    auto result =
        state_->coordinator.Unsubscribe(*state_->documentSubscription);
    if (const auto* error = std::get_if<CoordinatorError>(&result))
      return *error;
  }
  auto result = state_->coordinator.UnsubscribeProjectFiles(
      state_->projectFilesSubscription);
  if (const auto* error = std::get_if<CoordinatorError>(&result))
    return *error;
  state_->accepting = false;
  state_->hasProjectFiles = false;
  return std::monostate{};
}

}  // namespace choreo::document::persistence
