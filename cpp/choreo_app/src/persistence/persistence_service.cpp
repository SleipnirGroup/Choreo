// Copyright (c) Choreo contributors

#include "choreo/document/persistence_service.hpp"

#include <atomic>
#include <exception>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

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

}  // namespace

struct PersistenceService::State : std::enable_shared_from_this<State> {
  State(DocumentCoordinator& coordinator, SequentialExecutor& executor,
        filesystem::FilesystemQueue& filesystemQueue)
      : coordinator{coordinator},
        executor{executor},
        filesystemQueue{filesystemQueue} {}

  OperationResult<std::monostate> Bind(DocumentFiles files, ProjectToken token,
                                       std::set<std::string> newTrajectories);

  void FinishFlush(OperationResult<std::monostate> result) {
    if (!flushCompletion)
      return;
    auto completion = std::move(flushCompletion);
    flushCompletion = {};
    flushing = false;
    completion(std::move(result));
  }

  void RequireExecutorContext() const {
    if (!executor.IsCurrent()) {
      throw std::logic_error(
          "persistence service requires its executor context");
    }
  }

  void Status(const std::string& id, ServiceStatusState state,
              const std::string& message) {
    auto result = coordinator.PublishStatus(
        {ServiceKind::persistence, id, state, std::nullopt, message}, token);
    if (const auto* error = std::get_if<CoordinatorError>(&result)) {
      throw std::runtime_error(error->message);
    }
  }

  void Report(const SaveSet& set, ServiceStatusState state,
              const std::string& message) {
    if (set.project)
      Status("project", state, message);
    if (set.variables)
      Status("variables", state, message);
    for (const auto& id : set.trajectories) {
      Status("trajectory:" + id, state, message);
    }
  }

  void FailSave(std::exception_ptr error) {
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
    FinishFlush(
        CoordinatorError{CoordinatorErrorCode::operation_failed, message});
  }

  void Complete(SaveCompletion completion) {
    inFlight = false;
    if (!accepting || !bound) {
      FinishFlush(std::monostate{});
      return;
    }
    const auto view = coordinator.GetView();
    const auto* current = std::get_if<DocumentView>(&view);
    if (!current || current->projectToken != token) {
      bound = false;
      pending = false;
      FinishFlush(std::monostate{});
      return;
    }
    const auto& set = completion.request.saveSet;
    const bool newerSnapshot = current->snapshot != completion.request.snapshot;
    if (completion.error || !completion.serialized || !completion.result) {
      const auto message = completion.error
                               ? ExceptionMessage(completion.error)
                               : "persistence worker returned no result";
      Report(set, ServiceStatusState::failed, message);
      pending = newerSnapshot;
      if (pending) {
        Schedule();
      } else {
        FinishFlush(
            CoordinatorError{CoordinatorErrorCode::operation_failed, message});
      }
      return;
    }
    const auto& result = *completion.result;
    auto recorded = coordinator.RecordSavedFiles(
        std::move(*completion.serialized), set, result, token);
    if (const auto* error = std::get_if<CoordinatorError>(&recorded)) {
      Report(set, ServiceStatusState::failed, error->message);
      pending = false;
      FinishFlush(*error);
      return;
    }
    if (set.project) {
      Status("project",
             result.projectError ? ServiceStatusState::failed
                                 : ServiceStatusState::succeeded,
             result.projectError.value_or("saved"));
    }
    if (set.variables) {
      Status("variables",
             result.variablesError ? ServiceStatusState::failed
                                   : ServiceStatusState::succeeded,
             result.variablesError.value_or("saved"));
    }
    for (const auto& id : set.trajectories) {
      const auto failure = result.trajectoryErrors.find(id);
      const bool succeeded = failure == result.trajectoryErrors.end();
      Status("trajectory:" + id,
             succeeded ? ServiceStatusState::succeeded
                       : ServiceStatusState::failed,
             succeeded ? "saved" : failure->second);
      if (succeeded) {
        newTrajectories.erase(id);
      }
    }
    if (result.Success()) {
      pending = true;
      Schedule();
    } else {
      pending = newerSnapshot;
      if (pending) {
        Schedule();
      } else {
        FinishFlush(
            CoordinatorError{CoordinatorErrorCode::operation_failed,
                             "one or more document files could not be saved"});
      }
    }
  }

  void Schedule() {
    if (!accepting || (quiescing && !flushing) || !pending || inFlight) {
      return;
    }
    if (!bound) {
      pending = false;
      FinishFlush(std::monostate{});
      return;
    }
    inFlight = true;
    std::weak_ptr<State> weakState = shared_from_this();
    try {
      filesystemQueue.Enqueue([weakState] {
        const auto state = weakState.lock();
        if (!state)
          return;
        try {
          state->StartSave();
        } catch (...) {
          state->FailSave(std::current_exception());
        }
      });
    } catch (...) {
      inFlight = false;
      throw;
    }
  }

  void StartSave() {
    if (!accepting || (quiescing && !flushing)) {
      inFlight = false;
      return;
    }
    const auto result = coordinator.GetView();
    const auto* view = std::get_if<DocumentView>(&result);
    if (!view || view->projectToken != token) {
      bound = false;
      pending = false;
      inFlight = false;
      FinishFlush(std::monostate{});
      return;
    }
    const auto bindingResult = coordinator.GetProjectFiles();
    const auto* binding =
        std::get_if<std::optional<DocumentFiles>>(&bindingResult);
    if (!binding || !*binding) {
      bound = false;
      pending = false;
      inFlight = false;
      FinishFlush(std::monostate{});
      return;
    }
    if (!CompatibleDocumentFiles(files, **binding)) {
      throw std::logic_error("coordinator changed existing persistence paths");
    }
    files = **binding;
    SaveSet set;
    set.project = view->dirty.project;
    set.variables = view->dirty.variables;
    for (const auto& [id, dirty] : view->dirty.trajectories) {
      if (dirty) {
        set.trajectories.insert(id);
        if (newTrajectories.contains(id)) {
          set.newTrajectories.insert(id);
        }
      }
    }
    if (!set.trajectories.empty()) {
      set.project = true;
      set.variables = true;
    }
    if (!set.project && !set.variables && set.trajectories.empty()) {
      pending = false;
      inFlight = false;
      FinishFlush(std::monostate{});
      return;
    }
    DocumentFiles currentFiles{files.project, {}, files.variables};
    for (const auto& [id, trajectory] : view->snapshot->trajectories) {
      const auto path = files.trajectories.find(id);
      if (path == files.trajectories.end()) {
        Report(set, ServiceStatusState::queued,
               "waiting for trajectory file bindings");
        inFlight = false;
        FinishFlush(
            CoordinatorError{CoordinatorErrorCode::operation_failed,
                             "trajectory file bindings are incomplete"});
        return;
      }
      currentFiles.trajectories.emplace(id, path->second);
    }
    pending = false;
    Report(set, ServiceStatusState::running, "saving");
    try {
      auto completion = std::make_shared<SaveCompletion>(
          SaveCompletion{{view->snapshot, std::move(currentFiles), set},
                         std::nullopt,
                         std::nullopt,
                         {}});
      auto state = shared_from_this();
      filesystemQueue.RunPhase(
          [completion] {
            completion->serialized =
                SerializeDocument(*completion->request.snapshot);
            completion->result = SaveRelatedSet(completion->request.files,
                                                *completion->serialized,
                                                completion->request.saveSet);
          },
          [state, completion](std::exception_ptr error) mutable {
            try {
              completion->error = error;
              state->Complete(std::move(*completion));
            } catch (...) {
              state->FailSave(std::current_exception());
            }
          });
    } catch (const std::exception& error) {
      inFlight = false;
      Report(set, ServiceStatusState::failed, error.what());
      FinishFlush(CoordinatorError{CoordinatorErrorCode::operation_failed,
                                   error.what()});
    }
  }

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
  bool bound = false;
  bool pending = false;
  bool inFlight = false;
};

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
            state->bound = false;
            state->pending = false;
            return;
          }
          auto result = state->Bind(*event.files, event.projectToken, {});
          if (const auto* error = std::get_if<CoordinatorError>(&result)) {
            throw std::runtime_error(error->message);
          }
        }
      });
}

PersistenceService::~PersistenceService() = default;

OperationResult<std::monostate> PersistenceService::State::Bind(
    DocumentFiles files, ProjectToken token,
    std::set<std::string> newTrajectories) {
  RequireExecutorContext();
  if (!accepting) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "persistence service is stopped"};
  }
  if (inFlight && (!bound || this->token != token)) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "save must finish before changing file bindings"};
  }
  const auto current = coordinator.GetView();
  if (const auto* error = std::get_if<CoordinatorError>(&current))
    return *error;
  if (std::get<DocumentView>(current).projectToken != token) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "file bindings belong to a stale project"};
  }
  const bool sameProject = bound && this->token == token;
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
  bound = true;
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

OperationResult<std::monostate> PersistenceService::Bind(
    DocumentFiles files, ProjectToken token,
    std::set<std::string> newTrajectories) {
  state_->RequireExecutorContext();
  const auto current = state_->coordinator.GetProjectFiles();
  if (const auto* error = std::get_if<CoordinatorError>(&current)) {
    return *error;
  }
  const auto& binding = std::get<std::optional<DocumentFiles>>(current);
  if (!binding || binding->project != files.project ||
      binding->variables != files.variables ||
      binding->trajectories != files.trajectories) {
    return CoordinatorError{
        CoordinatorErrorCode::operation_failed,
        "persistence bindings must match the coordinator's project files"};
  }
  return state_->Bind(std::move(files), token, std::move(newTrajectories));
}

OperationResult<std::monostate> PersistenceService::Retry() {
  state_->RequireExecutorContext();
  if (!state_->accepting || state_->quiescing || !state_->bound) {
    return CoordinatorError{CoordinatorErrorCode::operation_failed,
                            "persistence service is not bound to a project"};
  }
  state_->pending = true;
  state_->Schedule();
  return std::monostate{};
}

void PersistenceService::Quiesce() {
  state_->RequireExecutorContext();
  state_->quiescing = true;
  state_->pending = false;
}

void PersistenceService::Flush(
    std::function<void(OperationResult<std::monostate>)> completion) {
  state_->RequireExecutorContext();
  if (!completion || !state_->accepting || !state_->quiescing ||
      state_->flushCompletion) {
    throw std::logic_error("persistence flush requires a quiesced service");
  }
  state_->flushCompletion = std::move(completion);
  state_->flushing = true;
  state_->pending = true;
  state_->Schedule();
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
  state_->bound = false;
  return std::monostate{};
}

}  // namespace choreo::document::persistence
