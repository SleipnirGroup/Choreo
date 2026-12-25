// Copyright (c) Choreo contributors

#include "choreo/document/persistence_service.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "../logical_file_actors.hpp"
#include "file_save.hpp"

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
  struct SaveSnapshot {
    std::shared_ptr<const Document> snapshot;
    DocumentFiles files;
    SaveSet selected;
    std::once_flag once;
    std::optional<SerializedDocument> serialized;
    std::exception_ptr error;
    std::atomic_bool settled{false};

    void Prepare() {
      std::call_once(once, [&] {
        try {
          serialized = SerializeDocument(*snapshot);
          detail::ValidateSerializedSet(files, *serialized, selected);
        } catch (...) {
          error = std::current_exception();
        }
        settled.store(true);
      });
      if (error) {
        std::rethrow_exception(error);
      }
    }
  };

  struct FileSave {
    std::shared_ptr<SaveSnapshot> source;
    filesystem::LogicalFile file;
    SaveSet selected;
    std::string statusId;
    std::shared_ptr<std::atomic_bool> needsCreate;
    std::optional<std::filesystem::path> pendingCreate;
    std::atomic_bool prepared{false};
  };

  struct FileDelete {
    ProjectToken token;
    std::string id;
    std::filesystem::path path;
    std::shared_ptr<const Document> snapshot;
    bool retry = false;
  };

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

  void FailCompletion(std::exception_ptr error) {
    const auto message = ExceptionMessage(error);
    pending = false;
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

  void FinishIndependentSave(const std::shared_ptr<FileSave>& save,
                             filesystem::FileOperationResult outcome,
                             std::exception_ptr error) {
    --activeSaves;
    try {
      if (outcome != filesystem::FileOperationResult::superseded) {
        if (error && pending) {
          failedDuringBacklog.insert_or_assign(save->statusId,
                                               save->source->snapshot);
        } else if (!error) {
          const auto failed = failedDuringBacklog.find(save->statusId);
          if (failed != failedDuringBacklog.end() &&
              failed->second == save->source->snapshot) {
            failedDuringBacklog.erase(failed);
          }
        }
        if (!error && save->needsCreate) {
          if (save->pendingCreate) {
            PendingTrajectoryFiles completed;
            completed.create.emplace(save->file.trajectory,
                                     *save->pendingCreate);
            const auto result = coordinator.CompleteTrajectoryFiles(
                completed, save->file.project);
            if (const auto* failure = std::get_if<CoordinatorError>(&result)) {
              throw std::runtime_error(failure->message);
            }
          }
          newTrajectories.erase(save->file.trajectory);
          const auto creation = pendingCreates.find(save->file.trajectory);
          if (creation != pendingCreates.end() &&
              creation->second == save->needsCreate) {
            pendingCreates.erase(creation);
          }
        }
        SerializedDocument serialized;
        if (save->prepared.load() && save->source->serialized) {
          serialized = *save->source->serialized;
        } else if (save->file.kind == filesystem::LogicalFileKind::trajectory) {
          serialized.trajectories.emplace(save->file.trajectory, std::string{});
        }
        SaveResult result;
        const auto message = error ? ExceptionMessage(error) : std::string{};
        if (error) {
          if (save->selected.project) {
            result.projectError = message;
          } else if (save->selected.variables) {
            result.variablesError = message;
          } else {
            result.trajectoryErrors.emplace(save->file.trajectory, message);
          }
        }
        const auto recorded = coordinator.RecordSavedFiles(
            std::move(serialized), save->selected, result, save->file.project);
        if (const auto* failure = std::get_if<CoordinatorError>(&recorded)) {
          throw std::runtime_error(failure->message);
        }
        if (std::get<DocumentView>(recorded).snapshot !=
            save->source->snapshot) {
          pending = true;
        }
        Status(
            save->statusId,
            error ? ServiceStatusState::failed : ServiceStatusState::succeeded,
            error ? message : "saved");
      }
      const auto latest = latestRequested.find(save->statusId);
      if (latest != latestRequested.end() && latest->second == save) {
        latestRequested.erase(latest);
      }
      if (pending) {
        Schedule();
      } else {
        MaybeFinishFlush();
      }
    } catch (...) {
      const auto latest = latestRequested.find(save->statusId);
      if (latest != latestRequested.end() && latest->second == save) {
        latestRequested.erase(latest);
      }
      FailCompletion(std::current_exception());
    }
  }

  void MaybeFinishFlush() {
    if (!flushing || activeSaves != 0 || pending) {
      return;
    }
    if (flushError) {
      FinishFlush(std::exchange(flushError, {}).value());
      return;
    }
    const auto pendingFiles = coordinator.GetPendingTrajectoryFiles(token);
    if (const auto* error = std::get_if<CoordinatorError>(&pendingFiles)) {
      FinishFlush(*error);
      return;
    }
    const auto& changes = std::get<PendingTrajectoryFiles>(pendingFiles);
    if (!changes.create.empty() || !changes.remove.empty()) {
      FinishFlush(CoordinatorError{
          CoordinatorErrorCode::operation_failed,
          "one or more trajectory file changes could not be saved"});
      return;
    }
    const auto current = coordinator.GetView();
    if (const auto* error = std::get_if<CoordinatorError>(&current)) {
      FinishFlush(*error);
      return;
    }
    const auto& view = std::get<DocumentView>(current);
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

  void EnqueueDelete(const std::string& id, const std::filesystem::path& path,
                     const std::shared_ptr<const Document>& snapshot,
                     bool force) {
    const auto statusId = "trajectory:" + id;
    const auto failed = failedDuringBacklog.find(statusId);
    if (!force && failed != failedDuringBacklog.end() &&
        failed->second == snapshot) {
      return;
    }
    const auto existing = pendingDeletes.find(id);
    if (existing != pendingDeletes.end()) {
      if (existing->second->path != path) {
        throw std::logic_error("pending deletion changed its path");
      }
      existing->second->retry |=
          force || existing->second->snapshot != snapshot;
      return;
    }
    auto deletion =
        std::make_shared<FileDelete>(FileDelete{token, id, path, snapshot});
    pendingDeletes.emplace(id, deletion);
    ++activeSaves;
    auto state = shared_from_this();
    try {
      filesystemQueue.EnqueueFileWork(
          {deletion->token, filesystem::LogicalFileKind::trajectory,
           deletion->id},
          [state,
           deletion](filesystem::FilesystemQueue::FileCompletion finish) {
            const auto complete = [state, deletion](
                                      filesystem::FileOperationResult outcome,
                                      std::exception_ptr error,
                                      bool cancelled) {
              --state->activeSaves;
              state->pendingDeletes.erase(deletion->id);
              try {
                if (outcome == filesystem::FileOperationResult::superseded) {
                  throw std::logic_error("trajectory deletion was superseded");
                }
                if (!error && !cancelled) {
                  PendingTrajectoryFiles completed;
                  completed.remove.emplace(deletion->id, deletion->path);
                  const auto result =
                      state->coordinator.CompleteTrajectoryFiles(
                          completed, deletion->token);
                  if (const auto* failure =
                          std::get_if<CoordinatorError>(&result)) {
                    throw std::runtime_error(failure->message);
                  }
                }
                if (!cancelled) {
                  const auto statusId = "trajectory:" + deletion->id;
                  if (error && state->pending) {
                    state->failedDuringBacklog.insert_or_assign(
                        statusId, deletion->snapshot);
                  } else if (!error) {
                    const auto failed =
                        state->failedDuringBacklog.find(statusId);
                    if (failed != state->failedDuringBacklog.end() &&
                        failed->second == deletion->snapshot) {
                      state->failedDuringBacklog.erase(failed);
                    }
                  }
                  const auto message =
                      error ? ExceptionMessage(error) : std::string{"deleted"};
                  state->Status("trajectory:" + deletion->id,
                                error ? ServiceStatusState::failed
                                      : ServiceStatusState::succeeded,
                                message);
                }
                state->pending |= !error || deletion->retry;
                if (state->pending) {
                  state->Schedule();
                } else {
                  state->MaybeFinishFlush();
                }
              } catch (...) {
                state->FailCompletion(std::current_exception());
              }
            };
            try {
              const auto pending =
                  state->coordinator.GetPendingTrajectoryFiles(deletion->token);
              if (const auto* failure =
                      std::get_if<CoordinatorError>(&pending)) {
                throw std::runtime_error(failure->message);
              }
              const auto& removals =
                  std::get<PendingTrajectoryFiles>(pending).remove;
              const auto current = removals.find(deletion->id);
              if (current == removals.end() ||
                  current->second != deletion->path) {
                finish([&] {
                  complete(filesystem::FileOperationResult::completed, {},
                           true);
                });
                return;
              }
              state->Status("trajectory:" + deletion->id,
                            ServiceStatusState::running, "deleting");
              state->filesystemQueue.FileActors().Submit(
                  {deletion->token, filesystem::LogicalFileKind::trajectory,
                   deletion->id},
                  false,
                  [deletion] { DeleteTrajectoryFileIfPresent(deletion->path); },
                  [finish, complete](filesystem::FileOperationResult outcome,
                                     std::exception_ptr error) {
                    finish([&] { complete(outcome, error, false); });
                  });
            } catch (...) {
              const auto error = std::current_exception();
              finish([&] {
                complete(filesystem::FileOperationResult::completed, error,
                         false);
              });
            }
          });
    } catch (const filesystem::FilesystemQueueFull&) {
      --activeSaves;
      pendingDeletes.erase(id);
      Status("trajectory:" + id, ServiceStatusState::failed,
             "filesystem admission is full; retrying");
      throw;
    } catch (...) {
      --activeSaves;
      pendingDeletes.erase(id);
      throw;
    }
  }

  void EnqueueIndependentSave(
      const std::shared_ptr<SaveSnapshot>& source, filesystem::LogicalFile file,
      SaveSet selected, std::string statusId, bool force,
      std::optional<std::filesystem::path> pendingCreate = {}) {
    const auto failed = failedDuringBacklog.find(statusId);
    if (!force && failed != failedDuringBacklog.end() &&
        failed->second == source->snapshot) {
      return;
    }
    const auto latest = latestRequested.find(statusId);
    if (!force && latest != latestRequested.end() &&
        latest->second->source->snapshot == source->snapshot) {
      return;
    }
    auto save = std::make_shared<FileSave>();
    save->source = source;
    save->file = std::move(file);
    save->selected = std::move(selected);
    save->statusId = std::move(statusId);
    save->pendingCreate = std::move(pendingCreate);
    if (save->selected.newTrajectories.contains(save->file.trajectory)) {
      auto& creation = pendingCreates[save->file.trajectory];
      if (!creation) {
        creation = std::make_shared<std::atomic_bool>(true);
      }
      save->needsCreate = creation;
    }
    latestRequested.insert_or_assign(save->statusId, save);
    ++activeSaves;
    auto state = shared_from_this();
    try {
      filesystemQueue.EnqueueFileWork(
          save->file,
          [state, save](filesystem::FilesystemQueue::FileCompletion finish) {
            try {
              if (save->needsCreate) {
                const auto pending =
                    state->coordinator.GetPendingTrajectoryFiles(
                        save->file.project);
                if (const auto* failure =
                        std::get_if<CoordinatorError>(&pending)) {
                  throw std::runtime_error(failure->message);
                }
                if (!state->newTrajectories.contains(save->file.trajectory) &&
                    !std::get<PendingTrajectoryFiles>(pending).create.contains(
                        save->file.trajectory)) {
                  save->needsCreate->store(false);
                }
              }
              state->Status(save->statusId, ServiceStatusState::running,
                            "saving");
              state->filesystemQueue.FileActors().Submit(
                  save->file, true,
                  [save] {
                    try {
                      save->source->Prepare();
                      save->prepared.store(true);
                      const auto& serialized = *save->source->serialized;
                      switch (save->file.kind) {
                        case filesystem::LogicalFileKind::project:
                          detail::SaveFile(save->source->files.project,
                                           serialized.project,
                                           detail::FileSaveMode::replace);
                          break;
                        case filesystem::LogicalFileKind::variables:
                          detail::SaveFile(
                              save->source->files.variables,
                              serialized.variables,
                              detail::FileSaveMode::require_existing);
                          break;
                        case filesystem::LogicalFileKind::trajectory:
                          detail::SaveFile(
                              save->source->files.trajectories.at(
                                  save->file.trajectory),
                              serialized.trajectories.at(save->file.trajectory),
                              save->needsCreate && save->needsCreate->load()
                                  ? detail::FileSaveMode::exclusive_create
                                  : detail::FileSaveMode::replace);
                          if (save->needsCreate) {
                            save->needsCreate->store(false);
                          }
                          break;
                      }
                    } catch (...) {
                      save->prepared.store(save->source->settled.load());
                      throw;
                    }
                  },
                  [state, save, finish](filesystem::FileOperationResult outcome,
                                        std::exception_ptr error) {
                    finish([&] {
                      state->FinishIndependentSave(save, outcome, error);
                    });
                  });
            } catch (...) {
              auto error = std::current_exception();
              finish([&] {
                state->FinishIndependentSave(
                    save, filesystem::FileOperationResult::completed, error);
              });
            }
          });
    } catch (const filesystem::FilesystemQueueFull&) {
      --activeSaves;
      const auto current = latestRequested.find(save->statusId);
      if (current != latestRequested.end() && current->second == save) {
        latestRequested.erase(current);
      }
      Status(save->statusId, ServiceStatusState::failed,
             "filesystem admission is full; retrying");
      throw;
    } catch (...) {
      --activeSaves;
      const auto current = latestRequested.find(save->statusId);
      if (current != latestRequested.end() && current->second == save) {
        latestRequested.erase(current);
      }
      throw;
    }
  }

  bool Schedule() {
    if (!accepting || (quiescing && !flushing) || !pending) {
      return true;
    }
    if (scheduling) {
      return true;
    }
    scheduling = true;
    struct SchedulingGuard {
      bool& value;
      ~SchedulingGuard() { value = false; }
    } guard{scheduling};
    try {
      while (pending && accepting && (!quiescing || flushing)) {
        pending = false;
        const bool force = std::exchange(forceNext, false);
        if (!bound) {
          FinishFlush(std::monostate{});
          return true;
        }
        const auto viewResult = coordinator.GetView();
        if (const auto* error = std::get_if<CoordinatorError>(&viewResult)) {
          throw std::runtime_error(error->message);
        }
        const auto* view = std::get_if<DocumentView>(&viewResult);
        if (view->projectToken != token) {
          bound = false;
          FinishFlush(std::monostate{});
          return true;
        }
        const auto bindingResult = coordinator.GetProjectFiles();
        if (const auto* error = std::get_if<CoordinatorError>(&bindingResult)) {
          throw std::runtime_error(error->message);
        }
        const auto* binding =
            std::get_if<std::optional<DocumentFiles>>(&bindingResult);
        if (!*binding) {
          bound = false;
          FinishFlush(std::monostate{});
          return true;
        }
        if (!CompatibleDocumentFiles(files, **binding)) {
          throw std::logic_error(
              "coordinator changed existing persistence paths");
        }
        files = **binding;
        const auto pendingResult = coordinator.GetPendingTrajectoryFiles(token);
        if (const auto* error = std::get_if<CoordinatorError>(&pendingResult)) {
          throw std::runtime_error(error->message);
        }
        const auto& fileChanges =
            std::get<PendingTrajectoryFiles>(pendingResult);
        for (const auto& [id, path] : fileChanges.remove) {
          EnqueueDelete(id, path, view->snapshot, force);
        }
        auto source = std::make_shared<SaveSnapshot>();
        source->snapshot = view->snapshot;
        source->files = files;
        source->selected.project = view->dirty.project;
        source->selected.variables = view->dirty.variables;
        for (const auto& [id, dirty] : view->dirty.trajectories) {
          if (dirty) {
            source->selected.trajectories.insert(id);
            if (newTrajectories.contains(id) ||
                fileChanges.create.contains(id)) {
              source->selected.newTrajectories.insert(id);
            }
          }
        }
        if (source->selected.project) {
          SaveSet selected;
          selected.project = true;
          EnqueueIndependentSave(
              source, {token, filesystem::LogicalFileKind::project, {}},
              std::move(selected), "project", force);
        }
        if (source->selected.variables) {
          SaveSet selected;
          selected.variables = true;
          EnqueueIndependentSave(
              source, {token, filesystem::LogicalFileKind::variables, {}},
              std::move(selected), "variables", force);
        }
        for (const auto& id : source->selected.trajectories) {
          if (!fileChanges.remove.empty() &&
              source->selected.newTrajectories.contains(id)) {
            continue;
          }
          SaveSet selected;
          selected.trajectories.insert(id);
          std::optional<std::filesystem::path> pendingCreate;
          if (source->selected.newTrajectories.contains(id)) {
            selected.newTrajectories.insert(id);
            const auto create = fileChanges.create.find(id);
            if (create != fileChanges.create.end()) {
              pendingCreate = create->second;
            }
          }
          EnqueueIndependentSave(
              source, {token, filesystem::LogicalFileKind::trajectory, id},
              std::move(selected), "trajectory:" + id, force,
              std::move(pendingCreate));
        }
        MaybeFinishFlush();
      }
    } catch (const filesystem::FilesystemQueueFull&) {
      pending = true;
      if (!waitingForAdmission) {
        auto state = shared_from_this();
        filesystemQueue.WhenAdmissionAvailable([state] {
          state->waitingForAdmission = false;
          try {
            state->Schedule();
          } catch (...) {
            state->FailCompletion(std::current_exception());
          }
        });
        waitingForAdmission = true;
      }
      return false;
    }
    return true;
  }

  DocumentCoordinator& coordinator;
  SequentialExecutor& executor;
  filesystem::FilesystemQueue& filesystemQueue;
  DocumentFiles files;
  ProjectToken token;
  std::set<std::string> newTrajectories;
  std::map<std::string, std::shared_ptr<std::atomic_bool>> pendingCreates;
  std::map<std::string, std::shared_ptr<FileDelete>> pendingDeletes;
  std::optional<std::uint64_t> documentSubscription;
  std::uint64_t projectFilesSubscription = 0;
  std::atomic_bool accepting{true};
  bool quiescing = false;
  bool flushing = false;
  std::function<void(OperationResult<std::monostate>)> flushCompletion;
  std::optional<CoordinatorError> flushError;
  bool bound = false;
  bool pending = false;
  bool scheduling = false;
  bool waitingForAdmission = false;
  bool forceNext = false;
  std::size_t activeSaves = 0;
  std::map<std::string, std::shared_ptr<FileSave>> latestRequested;
  std::map<std::string, std::shared_ptr<const Document>> failedDuringBacklog;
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
            state->failedDuringBacklog.clear();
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
  if (activeSaves != 0 && (!bound || this->token != token)) {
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
  failedDuringBacklog.clear();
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
  state_->forceNext = true;
  state_->failedDuringBacklog.clear();
  if (!state_->Schedule()) {
    return CoordinatorError{CoordinatorErrorCode::operation_failed,
                            "filesystem admission is full; retrying"};
  }
  return std::monostate{};
}

void PersistenceService::Quiesce() {
  state_->RequireExecutorContext();
  state_->quiescing = true;
  state_->pending = false;
  state_->forceNext = false;
}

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
  state_->failedDuringBacklog.clear();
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
  if (state_->activeSaves != 0 || state_->flushCompletion) {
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
