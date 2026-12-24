// Copyright (c) Choreo contributors

#include "choreo/document/document_workspace.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/util/atomic_file.hpp"

namespace choreo::document::workspace {
namespace {

void RequireProjectExtension(const std::filesystem::path& project) {
  if (project.empty() || project.extension() != ".chor") {
    throw std::invalid_argument("project file must use a .chor extension");
  }
}

void RequireVariablesExtension(const std::filesystem::path& variables) {
  if (variables.empty() || variables.extension() != ".chex") {
    throw std::invalid_argument("variables file must use a .chex extension");
  }
}

void RequireTrajectoryExtensions(const persistence::DocumentFiles& files) {
  for (const auto& [id, path] : files.trajectories) {
    if (id.empty()) {
      throw std::invalid_argument("trajectory UUID cannot be empty");
    }
    if (path.empty() || !persistence::HasTrajectoryExtension(path)) {
      throw std::invalid_argument("trajectory file must use a .traj extension");
    }
  }
}

void RequireNewFile(const std::filesystem::path& path) {
  std::error_code error;
  if (std::filesystem::symlink_status(path, error).type() ==
      std::filesystem::file_type::symlink) {
    throw std::invalid_argument("project path cannot be a symlink: " +
                                path.string());
  }
  if (std::filesystem::exists(path)) {
    throw std::invalid_argument("refusing to replace existing project file: " +
                                path.string());
  }
}

std::string ReadTrajectoryBytes(const std::filesystem::path& path) {
  const auto status = std::filesystem::symlink_status(path);
  if (!std::filesystem::is_regular_file(status)) {
    throw std::invalid_argument("trajectory is not a regular file: " +
                                path.string());
  }
  std::ifstream input{path, std::ios::binary};
  if (!input) {
    throw std::runtime_error("cannot read trajectory: " + path.string());
  }
  std::string contents{std::istreambuf_iterator<char>{input},
                       std::istreambuf_iterator<char>{}};
  if (input.bad()) {
    throw std::runtime_error("cannot read trajectory: " + path.string());
  }
  return contents;
}

using FileJournal = std::vector<std::pair<std::filesystem::path, std::string>>;

std::string RollbackTrajectoryFiles(const FileJournal& created,
                                    const FileJournal& deleted) {
  std::string errors;
  for (auto it = deleted.rbegin(); it != deleted.rend(); ++it) {
    try {
      choreo::util::WriteFileAtomically(it->first, it->second, false);
    } catch (const std::exception& error) {
      errors +=
          "\n  Cannot restore " + it->first.string() + ": " + error.what();
    }
  }
  for (auto it = created.rbegin(); it != created.rend(); ++it) {
    try {
      if (ReadTrajectoryBytes(it->first) != it->second) {
        throw std::runtime_error("file changed after creation");
      }
      if (!std::filesystem::remove(it->first)) {
        throw std::runtime_error("file was not removed");
      }
    } catch (const std::exception& error) {
      errors += "\n  Cannot remove " + it->first.string() + ": " + error.what();
    }
  }
  return errors;
}

std::string ExceptionMessage(std::exception_ptr error) {
  try {
    std::rethrow_exception(error);
  } catch (const std::exception& exception) {
    return exception.what();
  } catch (...) {
    return "unknown trajectory change error";
  }
}

}  // namespace

struct WorkspaceService::State : std::enable_shared_from_this<State> {
  State(application::DocumentCoordinator& coordinator,
        application::SequentialExecutor& executor,
        filesystem::FilesystemQueue& filesystemQueue)
      : coordinator{coordinator},
        executor{executor},
        filesystemQueue{filesystemQueue},
        projectOpen{true} {}

  void Enqueue(std::function<void()> work, filesystem::OperationPurpose purpose,
               std::function<bool()> prepare, ViewResult failure) {
    std::weak_ptr<State> weakState = shared_from_this();
    filesystemQueue.Enqueue(
        [weakState, work = std::move(work), prepare = std::move(prepare),
         failure = std::move(failure)]() mutable {
          const auto state = weakState.lock();
          if (!state) {
            return;
          }
          try {
            if (prepare && !prepare()) {
              return;
            }
            state->filesystemQueue.RunPhase(
                std::move(work), [failure](std::exception_ptr error) {
                  if (error) {
                    failure(WorkspaceError{WorkspaceErrorCode::io_error,
                                           ExceptionMessage(error)});
                  }
                });
          } catch (...) {
            failure(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                   ExceptionMessage(std::current_exception())});
          }
        },
        purpose);
  }

  void CompleteOnExecutor(const ViewResult& result,
                          std::function<void()> completion) {
    filesystemQueue.InvokeOnExecutor([&] {
      try {
        completion();
      } catch (...) {
        result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                              ExceptionMessage(std::current_exception())});
      }
    });
  }

  ViewResult DeferResult(ViewResult result) {
    std::weak_ptr<State> weakState = shared_from_this();
    return [weakState, result = std::move(result)](
               WorkspaceOperationResult<application::DocumentView> outcome) {
      if (const auto state = weakState.lock()) {
        state->filesystemQueue.AfterOperation(
            [result, outcome = std::move(outcome)]() mutable {
              result(std::move(outcome));
            });
      } else {
        result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                              "workspace service is stopped"});
      }
    };
  }

  void RememberFiles(application::ProjectToken token,
                     const persistence::DocumentFiles& files) {
    if (!knownPathsToken || *knownPathsToken != token) {
      knownPaths.clear();
      knownPathsToken = token;
    }
    for (const auto& [id, path] : files.trajectories) {
      knownPaths.insert_or_assign(id, path);
    }
  }

  application::DocumentCoordinator& coordinator;
  application::SequentialExecutor& executor;
  filesystem::FilesystemQueue& filesystemQueue;
  std::atomic_bool accepting{true};
  bool projectOpen;
  application::ProjectToken projectToken;
  std::optional<application::ProjectToken> knownPathsToken;
  std::map<std::string, std::filesystem::path> knownPaths;
  std::shared_future<void> drained;
};

WorkspaceService::WorkspaceService(
    application::DocumentCoordinator& coordinator,
    application::SequentialExecutor& executor,
    filesystem::FilesystemQueue& filesystemQueue)
    : state_{std::make_shared<State>(coordinator, executor, filesystemQueue)} {
  if (!executor.IsCurrent()) {
    throw std::logic_error(
        "workspace service must be created on its sequential executor");
  }
  coordinator.AttachFilesystemQueue(filesystemQueue);
  const auto view = coordinator.GetView();
  if (const auto* documentView =
          std::get_if<application::DocumentView>(&view)) {
    state_->projectToken = documentView->projectToken;
  } else {
    const auto& error = std::get<application::CoordinatorError>(view);
    if (error.code != application::CoordinatorErrorCode::project_closed) {
      throw std::logic_error(error.message);
    }
    const auto token = coordinator.GetProjectToken();
    if (const auto* tokenError =
            std::get_if<application::CoordinatorError>(&token)) {
      throw std::logic_error(tokenError->message);
    }
    state_->projectToken = std::get<application::ProjectToken>(token);
    state_->projectOpen = false;
  }
}

WorkspaceService::~WorkspaceService() {
  state_->accepting.store(false);
  if (state_->executor.IsCurrent()) {
    if (state_->filesystemQueue.HasPendingWork()) {
      std::cerr
          << "Workspace destroyed on its executor context during file work\n";
    }
    return;
  }
  try {
    if (state_->drained.valid()) {
      state_->drained.get();
    } else if (state_->filesystemQueue.HasPendingWork()) {
      auto completion = std::make_shared<std::promise<void>>();
      auto drained = completion->get_future();
      auto state = state_;
      state_->executor.Post([state, completion] {
        try {
          state->filesystemQueue.Enqueue(
              [completion] { completion->set_value(); });
        } catch (...) {
          completion->set_exception(std::current_exception());
        }
      });
      drained.get();
    }
  } catch (const std::exception& error) {
    std::cerr << "Cannot drain workspace work during destruction: "
              << error.what() << '\n';
  } catch (...) {
    std::cerr << "Cannot drain workspace work during destruction\n";
  }
}

void WorkspaceService::RequireExecutorContext() const {
  if (!state_->executor.IsCurrent()) {
    throw std::logic_error(
        "workspace service must be used on its sequential executor");
  }
  if (!state_->accepting.load()) {
    return;
  }
  const auto token = state_->coordinator.GetProjectToken();
  if (const auto* error = std::get_if<application::CoordinatorError>(&token)) {
    throw std::logic_error(error->message);
  }
  const auto files = state_->coordinator.GetProjectFiles();
  if (const auto* error = std::get_if<application::CoordinatorError>(&files)) {
    if (error->code != application::CoordinatorErrorCode::project_closed) {
      throw std::logic_error(error->message);
    }
    state_->projectOpen = false;
  } else {
    state_->projectOpen = true;
  }
  state_->projectToken = std::get<application::ProjectToken>(token);
}

void WorkspaceService::StartReadOperation(ProjectSource source,
                                          application::ProjectToken token,
                                          std::uint64_t revision,
                                          bool replacing, ViewResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }

  std::weak_ptr<State> weakState = state_;
  result = state_->DeferResult(std::move(result));
  state_->Enqueue(
      [weakState, source = std::move(source), token, revision, replacing,
       result]() mutable {
        try {
          persistence::DocumentFiles files;
          if (const auto* project =
                  std::get_if<std::filesystem::path>(&source)) {
            files = persistence::DiscoverDocumentFiles(*project);
          } else {
            files = std::get<persistence::DocumentFiles>(std::move(source));
            const auto discovered =
                persistence::DiscoverDocumentFiles(files.project);
            for (const auto& [id, path] : discovered.trajectories) {
              const auto supplied = files.trajectories.find(id);
              std::error_code error;
              if (supplied == files.trajectories.end() ||
                  !std::filesystem::equivalent(path, supplied->second, error) ||
                  error) {
                throw std::invalid_argument(
                    "project file map omits or conflicts with trajectory: " +
                    path.string());
              }
            }
          }
          auto serialized = persistence::ReadDocumentFiles(files);
          auto document = persistence::DeserializeDocument(serialized);
          const auto state = weakState.lock();
          if (!state) {
            return;
          }
          state->executor.Post([weakState, serialized = std::move(serialized),
                                document = std::move(document), files, token,
                                revision, replacing,
                                result = std::move(result)]() mutable {
            const auto state = weakState.lock();
            if (!state) {
              result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                                    "workspace service is stopped"});
              return;
            }
            state->CompleteOnExecutor(result, [&] {
              if (replacing) {
                const auto view = state->coordinator.GetView();
                if (const auto* error =
                        std::get_if<application::CoordinatorError>(&view)) {
                  result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                        error->message});
                  return;
                }
                const auto& documentView =
                    std::get<application::DocumentView>(view);
                if (token != documentView.projectToken) {
                  result(WorkspaceError{
                      WorkspaceErrorCode::stale_project,
                      "project changed while files were being read"});
                  return;
                }
                if (documentView.revision != revision) {
                  result(WorkspaceError{
                      WorkspaceErrorCode::stale_revision,
                      "document changed while files were being read"});
                  return;
                }
              }
              const auto opened =
                  replacing
                      ? state->coordinator.ReplaceProject(
                            std::move(document), std::move(serialized), token)
                      : state->coordinator.OpenProject(
                            std::move(document), std::move(serialized), token);
              if (const auto* documentResult =
                      std::get_if<application::DocumentView>(&opened)) {
                state->projectOpen = true;
                state->projectToken = documentResult->projectToken;
                const auto bound = state->coordinator.SetProjectFiles(
                    files, documentResult->projectToken);
                if (const auto* error =
                        std::get_if<application::CoordinatorError>(&bound)) {
                  result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                        error->message});
                  return;
                }
                result(*documentResult);
              } else {
                const auto& error =
                    std::get<application::CoordinatorError>(opened);
                result(WorkspaceError{
                    error.code ==
                            application::CoordinatorErrorCode::stale_project
                        ? WorkspaceErrorCode::stale_project
                        : WorkspaceErrorCode::invalid_operation,
                    error.message});
              }
            });
          });
        } catch (const std::exception& error) {
          const auto state = weakState.lock();
          if (!state) {
            return;
          }
          state->executor.Post([weakState, result = std::move(result),
                                message = std::string{error.what()}]() mutable {
            if (const auto state = weakState.lock()) {
              state->filesystemQueue.InvokeOnExecutor([&] {
                result(WorkspaceError{WorkspaceErrorCode::io_error, message});
              });
            }
          });
        }
      },
      filesystem::OperationPurpose::general,
      [weakState, token, revision, replacing, result] {
        const auto state = weakState.lock();
        if (!state)
          return false;
        const auto current = state->coordinator.GetProjectToken();
        if (!std::holds_alternative<application::ProjectToken>(current) ||
            std::get<application::ProjectToken>(current) != token) {
          result(WorkspaceError{WorkspaceErrorCode::stale_project,
                                "project changed before files could be read"});
          return false;
        }
        if (replacing) {
          const auto view = state->coordinator.GetView();
          const auto* currentView =
              std::get_if<application::DocumentView>(&view);
          if (!currentView || currentView->revision != revision) {
            result(
                WorkspaceError{WorkspaceErrorCode::stale_revision,
                               "document changed before files could be read"});
            return false;
          }
        }
        return true;
      },
      result);
}

void WorkspaceService::OpenProject(const persistence::DocumentFiles& files,
                                   ViewResult result) {
  OpenProjectSource(files, std::move(result));
}

void WorkspaceService::OpenProject(const std::filesystem::path& project,
                                   ViewResult result) {
  OpenProjectSource(project, std::move(result));
}

void WorkspaceService::OpenProjectSource(ProjectSource source,
                                         ViewResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  if (state_->projectOpen) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "a project is already open"});
    return;
  }
  const auto view = state_->coordinator.GetView();
  if (const auto* error = std::get_if<application::CoordinatorError>(&view)) {
    if (error->code == application::CoordinatorErrorCode::project_closed) {
      StartReadOperation(std::move(source), state_->projectToken, 0, false,
                         std::move(result));
      return;
    }
  }
  result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                        "cannot open project in the current state"});
}

void WorkspaceService::ReplaceProject(const persistence::DocumentFiles& files,
                                      ViewResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  if (!state_->projectOpen) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "no project is open to replace"});
    return;
  }
  const auto view = state_->coordinator.GetView();
  const auto* documentView = std::get_if<application::DocumentView>(&view);
  if (!documentView) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "cannot replace project in the current state"});
    return;
  }
  const auto currentFiles = state_->coordinator.GetProjectFiles();
  const auto* binding =
      std::get_if<std::optional<persistence::DocumentFiles>>(&currentFiles);
  if (!binding) {
    const auto& error = std::get<application::CoordinatorError>(currentFiles);
    result(
        WorkspaceError{WorkspaceErrorCode::invalid_operation, error.message});
    return;
  }
  if (!*binding || documentView->dirty.project ||
      documentView->dirty.variables ||
      std::any_of(documentView->dirty.trajectories.begin(),
                  documentView->dirty.trajectories.end(),
                  [](const auto& item) { return item.second; })) {
    result(WorkspaceError{WorkspaceErrorCode::unsaved_changes,
                          "project has unsaved changes"});
    return;
  }
  StartReadOperation(files, documentView->projectToken, documentView->revision,
                     true, std::move(result));
}

void WorkspaceService::ReloadProject(const persistence::DocumentFiles& files,
                                     ViewResult result) {
  ReplaceProject(files, std::move(result));
}

void WorkspaceService::CloseProject(CompletionResult result,
                                    bool discardUnsaved) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  if (!state_->projectOpen) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "no project is open"});
    return;
  }
  const auto current = state_->coordinator.GetView();
  const auto* view = std::get_if<application::DocumentView>(&current);
  if (!view) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "cannot close project in the current state"});
    return;
  }
  const auto files = state_->coordinator.GetProjectFiles();
  const auto* binding =
      std::get_if<std::optional<persistence::DocumentFiles>>(&files);
  if (!binding) {
    const auto& error = std::get<application::CoordinatorError>(files);
    result(
        WorkspaceError{WorkspaceErrorCode::invalid_operation, error.message});
    return;
  }
  if (!discardUnsaved &&
      (!*binding || view->dirty.project || view->dirty.variables ||
       std::any_of(view->dirty.trajectories.begin(),
                   view->dirty.trajectories.end(),
                   [](const auto& item) { return item.second; }))) {
    result(WorkspaceError{WorkspaceErrorCode::unsaved_changes,
                          "project has unsaved changes"});
    return;
  }
  const auto closed = state_->coordinator.CloseProject(state_->projectToken);
  if (const auto* token = std::get_if<application::ProjectToken>(&closed)) {
    state_->projectOpen = false;
    state_->projectToken = *token;
    result(std::monostate{});
  } else {
    const auto& error = std::get<application::CoordinatorError>(closed);
    result(WorkspaceError{
        error.code == application::CoordinatorErrorCode::stale_project
            ? WorkspaceErrorCode::stale_project
            : WorkspaceErrorCode::invalid_operation,
        error.message});
  }
}

void WorkspaceService::CreateInMemoryProject(DocumentContent document,
                                             ViewResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  if (state_->projectOpen) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "a project is already open"});
    return;
  }
  auto opened = state_->coordinator.OpenInMemoryProject(std::move(document),
                                                        state_->projectToken);
  if (const auto* view = std::get_if<application::DocumentView>(&opened)) {
    state_->projectOpen = true;
    state_->projectToken = view->projectToken;
    result(*view);
  } else {
    const auto& error = std::get<application::CoordinatorError>(opened);
    result(WorkspaceError{
        error.code == application::CoordinatorErrorCode::stale_project
            ? WorkspaceErrorCode::stale_project
            : WorkspaceErrorCode::invalid_operation,
        error.message});
  }
}

void WorkspaceService::SaveInMemoryProject(
    const persistence::DocumentFiles& files, ViewResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  if (!state_->projectOpen) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "no project is open"});
    return;
  }
  const auto currentFiles = state_->coordinator.GetProjectFiles();
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&currentFiles)) {
    result(
        WorkspaceError{WorkspaceErrorCode::invalid_operation, error->message});
    return;
  }
  if (std::get<std::optional<persistence::DocumentFiles>>(currentFiles)) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "project already has file bindings"});
    return;
  }
  const auto current = state_->coordinator.GetView();
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&current)) {
    result(
        WorkspaceError{WorkspaceErrorCode::invalid_operation, error->message});
    return;
  }
  const auto& view = std::get<application::DocumentView>(current);
  if (view.projectToken != state_->projectToken) {
    result(WorkspaceError{WorkspaceErrorCode::stale_project,
                          "project changed before it could be saved"});
    return;
  }
  const auto token = view.projectToken;
  std::weak_ptr<State> weakState = state_;
  const auto status = state_->coordinator.PublishStatus(
      {application::ServiceKind::workspace, "first-save",
       application::ServiceStatusState::running, std::nullopt,
       "creating project files"},
      token);
  if (const auto* error = std::get_if<application::CoordinatorError>(&status)) {
    result(
        WorkspaceError{WorkspaceErrorCode::invalid_operation, error->message});
    return;
  }
  ViewResult reportResult =
      [weakState, token, result = std::move(result)](
          WorkspaceOperationResult<application::DocumentView> outcome) mutable {
        try {
          if (const auto state = weakState.lock()) {
            const auto* error = std::get_if<WorkspaceError>(&outcome);
            const auto published = state->coordinator.PublishStatus(
                {application::ServiceKind::workspace, "first-save",
                 error ? application::ServiceStatusState::failed
                       : application::ServiceStatusState::succeeded,
                 std::nullopt,
                 error ? error->message : "project files created"},
                token);
            if (const auto* statusError =
                    std::get_if<application::CoordinatorError>(&published)) {
              outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                       statusError->message};
            }
          }
        } catch (...) {
          outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                   ExceptionMessage(std::current_exception())};
        }
        result(std::move(outcome));
      };
  reportResult = state_->DeferResult(std::move(reportResult));
  state_->Enqueue(
      [weakState, snapshot = view.snapshot, files, token,
       result = reportResult]() mutable {
        try {
          auto serialized = persistence::SerializeDocument(*snapshot);
          CreateProjectFiles(files, serialized);
          const auto state = weakState.lock();
          if (!state) {
            return;
          }
          state->executor.Post([weakState, files, token,
                                serialized = std::move(serialized),
                                result = std::move(result)]() mutable {
            const auto state = weakState.lock();
            if (!state) {
              result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                                    "workspace service is stopped"});
              return;
            }
            state->CompleteOnExecutor(result, [&] {
              persistence::SaveSet saved;
              saved.project = true;
              saved.variables = true;
              for (const auto& [id, content] : serialized.trajectories) {
                saved.trajectories.insert(id);
              }
              auto recorded = state->coordinator.RecordSavedFiles(
                  std::move(serialized), saved, {}, token);
              if (const auto* error =
                      std::get_if<application::CoordinatorError>(&recorded)) {
                result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                      error->message});
                return;
              }
              const auto bound =
                  state->coordinator.SetProjectFiles(files, token);
              if (const auto* error =
                      std::get_if<application::CoordinatorError>(&bound)) {
                result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                      error->message});
                return;
              }
              result(std::get<application::DocumentView>(std::move(recorded)));
            });
          });
        } catch (const std::exception& error) {
          const auto state = weakState.lock();
          if (!state) {
            return;
          }
          state->executor.Post([weakState, result = std::move(result),
                                message = std::string{error.what()}]() mutable {
            if (const auto state = weakState.lock()) {
              state->filesystemQueue.InvokeOnExecutor([&] {
                result(WorkspaceError{WorkspaceErrorCode::io_error, message});
              });
            }
          });
        }
      },
      filesystem::OperationPurpose::initial_project_save,
      [weakState, token, reportResult] {
        const auto state = weakState.lock();
        if (!state)
          return false;
        const auto current = state->coordinator.GetProjectToken();
        const auto files = state->coordinator.GetProjectFiles();
        if (!std::holds_alternative<application::ProjectToken>(current) ||
            std::get<application::ProjectToken>(current) != token ||
            !std::holds_alternative<std::optional<persistence::DocumentFiles>>(
                files) ||
            std::get<std::optional<persistence::DocumentFiles>>(files)) {
          reportResult(WorkspaceError{WorkspaceErrorCode::stale_project,
                                      "project changed before first save"});
          return false;
        }
        return true;
      },
      reportResult);
}

void WorkspaceService::CreateProject(
    const persistence::DocumentFiles& files,
    const persistence::SerializedDocument& serialized, ViewResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  if (state_->projectOpen) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "a project is already open"});
    return;
  }

  const auto token = state_->projectToken;
  std::weak_ptr<State> weakState = state_;
  result = state_->DeferResult(std::move(result));
  state_->Enqueue(
      [weakState, files, serialized, token, result]() mutable {
        try {
          auto document = persistence::DeserializeDocument(serialized);
          CreateProjectFiles(files, serialized);
          const auto state = weakState.lock();
          if (!state) {
            return;
          }
          state->executor.Post([weakState, document = std::move(document),
                                serialized = std::move(serialized), files,
                                token, result = std::move(result)]() mutable {
            const auto state = weakState.lock();
            if (!state) {
              result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                                    "workspace service is stopped"});
              return;
            }
            state->CompleteOnExecutor(result, [&] {
              const auto opened = state->coordinator.OpenProject(
                  std::move(document), std::move(serialized), token);
              if (const auto* documentView =
                      std::get_if<application::DocumentView>(&opened)) {
                state->projectOpen = true;
                state->projectToken = documentView->projectToken;
                const auto bound = state->coordinator.SetProjectFiles(
                    files, documentView->projectToken);
                if (const auto* error =
                        std::get_if<application::CoordinatorError>(&bound)) {
                  result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                        error->message});
                  return;
                }
                result(*documentView);
              } else {
                const auto& error =
                    std::get<application::CoordinatorError>(opened);
                result(WorkspaceError{WorkspaceErrorCode::stale_project,
                                      error.message});
              }
            });
          });
        } catch (const std::exception& error) {
          const auto state = weakState.lock();
          if (!state) {
            return;
          }
          state->executor.Post([weakState, result = std::move(result),
                                message = std::string{error.what()}]() mutable {
            if (const auto state = weakState.lock()) {
              state->filesystemQueue.InvokeOnExecutor([&] {
                result(WorkspaceError{WorkspaceErrorCode::io_error, message});
              });
            }
          });
        }
      },
      filesystem::OperationPurpose::general,
      [weakState, token, result] {
        const auto state = weakState.lock();
        if (!state)
          return false;
        const auto current = state->coordinator.GetProjectToken();
        const auto view = state->coordinator.GetView();
        const auto* error = std::get_if<application::CoordinatorError>(&view);
        if (!std::holds_alternative<application::ProjectToken>(current) ||
            std::get<application::ProjectToken>(current) != token || !error ||
            error->code != application::CoordinatorErrorCode::project_closed) {
          result(
              WorkspaceError{WorkspaceErrorCode::stale_project,
                             "project changed before files could be created"});
          return false;
        }
        return true;
      },
      result);
}

void WorkspaceService::CreateTrajectory(const persistence::DocumentFiles& files,
                                        const std::string& id,
                                        const std::string& serializedTrajectory,
                                        CompletionResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  if (!state_->projectOpen) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "no project is open"});
    return;
  }
  const auto currentFiles = state_->coordinator.GetProjectFiles();
  const auto* binding =
      std::get_if<std::optional<persistence::DocumentFiles>>(&currentFiles);
  if (!binding || !*binding ||
      !persistence::CompatibleDocumentFiles(**binding, files) ||
      (*binding)->trajectories.contains(id) ||
      !files.trajectories.contains(id) ||
      files.trajectories.size() != (*binding)->trajectories.size() + 1) {
    result(WorkspaceError{
        WorkspaceErrorCode::invalid_operation,
        "trajectory creation requires the current project files"});
    return;
  }
  for (const auto& [existingId, path] : (*binding)->trajectories) {
    if (!files.trajectories.contains(existingId)) {
      result(WorkspaceError{
          WorkspaceErrorCode::invalid_operation,
          "trajectory creation requires the current project files"});
      return;
    }
  }
  const auto view =
      std::get<application::DocumentView>(state_->coordinator.GetView());
  if (view.snapshot->trajectories.find(id)) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "trajectory already exists in the document"});
    return;
  }
  RunTrajectoryChange(
      TrajectoryChange::create, **binding, files, id, serializedTrajectory, {},
      view.projectToken, view.revision,
      [result = std::move(result)](auto outcome) mutable {
        if (const auto* error = std::get_if<WorkspaceError>(&outcome)) {
          result(*error);
        } else {
          result(std::monostate{});
        }
      });
}

void WorkspaceService::DeleteTrajectory(const persistence::DocumentFiles& files,
                                        const std::string& id,
                                        CompletionResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  if (!state_->projectOpen) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "no project is open"});
    return;
  }
  const auto currentFiles = state_->coordinator.GetProjectFiles();
  const auto* binding =
      std::get_if<std::optional<persistence::DocumentFiles>>(&currentFiles);
  if (!binding || !*binding || (*binding)->project != files.project ||
      (*binding)->variables != files.variables ||
      (*binding)->trajectories != files.trajectories ||
      !files.trajectories.contains(id)) {
    result(WorkspaceError{
        WorkspaceErrorCode::invalid_operation,
        "trajectory deletion requires the current project files"});
    return;
  }
  const auto view =
      std::get<application::DocumentView>(state_->coordinator.GetView());
  if (!view.snapshot->trajectories.find(id)) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "trajectory is not in the document"});
    return;
  }
  auto target = files;
  target.trajectories.erase(id);
  RunTrajectoryChange(
      TrajectoryChange::remove, files, std::move(target), id, {}, {},
      view.projectToken, view.revision,
      [result = std::move(result)](auto outcome) mutable {
        if (const auto* error = std::get_if<WorkspaceError>(&outcome)) {
          result(*error);
        } else {
          result(std::monostate{});
        }
      });
}

void WorkspaceService::Undo(ViewResult result) {
  ChangeHistory(false, std::move(result));
}

void WorkspaceService::Redo(ViewResult result) {
  ChangeHistory(true, std::move(result));
}

void WorkspaceService::ChangeHistory(bool redo, ViewResult result) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    result(WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"});
    return;
  }
  const auto current = state_->coordinator.GetView();
  const auto* view = std::get_if<application::DocumentView>(&current);
  if (!view) {
    result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "no project is open"});
    return;
  }
  const auto preview = state_->coordinator.PreviewHistory(redo);
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&preview)) {
    result(
        WorkspaceError{WorkspaceErrorCode::invalid_operation, error->message});
    return;
  }
  const auto target = std::get<std::shared_ptr<const Document>>(preview);
  const auto filesResult = state_->coordinator.GetProjectFiles();
  const auto* binding =
      std::get_if<std::optional<persistence::DocumentFiles>>(&filesResult);
  if (!target || !binding || !*binding) {
    const auto applied =
        redo ? state_->coordinator.Redo() : state_->coordinator.Undo();
    if (const auto* error =
            std::get_if<application::CoordinatorError>(&applied)) {
      result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                            error->message});
    } else {
      result(std::get<application::DocumentView>(applied));
    }
    return;
  }
  auto targetFiles = **binding;
  state_->RememberFiles(view->projectToken, **binding);
  for (auto it = targetFiles.trajectories.begin();
       it != targetFiles.trajectories.end();) {
    if (!target->trajectories.find(it->first)) {
      it = targetFiles.trajectories.erase(it);
    } else {
      ++it;
    }
  }
  for (const auto& [id, trajectory] : target->trajectories) {
    if (targetFiles.trajectories.contains(id)) {
      continue;
    }
    const auto known = state_->knownPaths.find(id);
    if (known != state_->knownPaths.end()) {
      targetFiles.trajectories.emplace(id, known->second);
      continue;
    }
    const std::filesystem::path name{trajectory.name};
    if (trajectory.name.empty() || name.has_parent_path() ||
        name.filename() != name || trajectory.name == "." ||
        trajectory.name == ".." ||
        trajectory.name.find_first_of("\\/:*?\"<>|") != std::string::npos) {
      result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                            "trajectory name cannot be used as a file name"});
      return;
    }
    targetFiles.trajectories.emplace(
        id, targetFiles.project.parent_path() / (trajectory.name + ".traj"));
  }
  if (targetFiles.trajectories == (*binding)->trajectories) {
    const auto applied =
        redo ? state_->coordinator.Redo() : state_->coordinator.Undo();
    if (const auto* error =
            std::get_if<application::CoordinatorError>(&applied)) {
      result(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                            error->message});
    } else {
      result(std::get<application::DocumentView>(applied));
    }
    return;
  }
  RunTrajectoryChange(redo ? TrajectoryChange::redo : TrajectoryChange::undo,
                      **binding, std::move(targetFiles), {}, {}, target,
                      view->projectToken, view->revision, std::move(result));
}

void WorkspaceService::RunTrajectoryChange(
    TrajectoryChange change, persistence::DocumentFiles current,
    persistence::DocumentFiles target, std::string id,
    std::string serializedTrajectory,
    std::shared_ptr<const Document> historyTarget,
    application::ProjectToken token, std::uint64_t revision,
    ViewResult result) {
  const bool history =
      change == TrajectoryChange::undo || change == TrajectoryChange::redo;
  const auto operationId =
      history ? std::string{"history"} : std::string{"trajectory:"} + id;
  const auto started = state_->coordinator.PublishStatus(
      {application::ServiceKind::workspace, operationId,
       application::ServiceStatusState::running, std::nullopt,
       "updating trajectory files"},
      token);
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&started)) {
    result(
        WorkspaceError{WorkspaceErrorCode::invalid_operation, error->message});
    return;
  }
  state_->RememberFiles(token, current);
  struct WorkResult {
    FileJournal created;
    FileJournal deleted;
    std::optional<Trajectory> newTrajectory;
    std::string rollbackErrors;
  };
  auto workResult = std::make_shared<WorkResult>();
  auto state = state_;
  auto finish = state_->DeferResult(
      [state, result = std::move(result), token, operationId](
          WorkspaceOperationResult<application::DocumentView> outcome) mutable {
        try {
          const auto* error = std::get_if<WorkspaceError>(&outcome);
          const auto published = state->coordinator.PublishStatus(
              {application::ServiceKind::workspace, operationId,
               error ? application::ServiceStatusState::failed
                     : application::ServiceStatusState::succeeded,
               std::nullopt,
               error ? error->message : "trajectory files updated"},
              token);
          if (const auto* statusError =
                  std::get_if<application::CoordinatorError>(&published)) {
            outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                     statusError->message};
          } else if (std::holds_alternative<application::DocumentView>(
                         outcome)) {
            const auto view = state->coordinator.GetView();
            if (const auto* viewError =
                    std::get_if<application::CoordinatorError>(&view)) {
              outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                       viewError->message};
            } else {
              outcome = std::get<application::DocumentView>(view);
            }
          }
        } catch (...) {
          outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                   ExceptionMessage(std::current_exception())};
        }
        result(std::move(outcome));
      });
  state->filesystemQueue.Enqueue(
      [state, change, current = std::move(current), target = std::move(target),
       id = std::move(id),
       serializedTrajectory = std::move(serializedTrajectory),
       historyTarget = std::move(historyTarget), token, revision, workResult,
       finish = std::move(finish)]() mutable {
        try {
          const auto currentToken = state->coordinator.GetProjectToken();
          const auto bindingResult = state->coordinator.GetProjectFiles();
          const auto* binding =
              std::get_if<std::optional<persistence::DocumentFiles>>(
                  &bindingResult);
          if (!std::holds_alternative<application::ProjectToken>(
                  currentToken) ||
              std::get<application::ProjectToken>(currentToken) != token ||
              !binding || !*binding || (*binding)->project != current.project ||
              (*binding)->variables != current.variables ||
              (*binding)->trajectories != current.trajectories) {
            finish(WorkspaceError{
                WorkspaceErrorCode::stale_project,
                "project bindings changed before trajectory work"});
            return;
          }
          if ((change == TrajectoryChange::undo ||
               change == TrajectoryChange::redo) &&
              state->coordinator.WorkspaceRevision() != revision) {
            finish(WorkspaceError{WorkspaceErrorCode::stale_revision,
                                  "document changed before history work"});
            return;
          }
          state->filesystemQueue.RunPhase(
              [change, current, target, serializedTrajectory, historyTarget,
               workResult] {
                persistence::ValidateDocumentFiles(target);
                std::map<std::string, std::string> additions;
                std::map<std::string, std::string> removals;
                if (change == TrajectoryChange::create) {
                  workResult->newTrajectory =
                      wpi::util::json::parse_or_throw(serializedTrajectory)
                          .get<Trajectory>();
                }
                std::optional<persistence::SerializedDocument> historyFiles;
                if (historyTarget) {
                  historyFiles = persistence::SerializeDocument(*historyTarget);
                }
                for (const auto& [trajectoryId, path] : target.trajectories) {
                  if (current.trajectories.contains(trajectoryId)) {
                    continue;
                  }
                  RequireNewFile(path);
                  if (historyFiles) {
                    auto trajectory =
                        wpi::util::json::parse_or_throw(
                            historyFiles->trajectories.at(trajectoryId))
                            .get<Trajectory>();
                    trajectory.config.reset();
                    trajectory.snapshot.reset();
                    trajectory.output.reset();
                    additions.emplace(trajectoryId,
                                      wpi::util::json{trajectory}.to_string());
                  } else {
                    additions.emplace(trajectoryId, serializedTrajectory);
                  }
                }
                for (const auto& [trajectoryId, path] : current.trajectories) {
                  if (!target.trajectories.contains(trajectoryId)) {
                    removals.emplace(trajectoryId, ReadTrajectoryBytes(path));
                  }
                }
                workResult->created.reserve(additions.size());
                workResult->deleted.reserve(removals.size());
                for (const auto& [trajectoryId, content] : additions) {
                  workResult->created.emplace_back(
                      target.trajectories.at(trajectoryId), content);
                  try {
                    CreateTrajectoryFile(target, trajectoryId, content);
                  } catch (...) {
                    workResult->created.pop_back();
                    throw;
                  }
                }
                for (const auto& [trajectoryId, content] : removals) {
                  workResult->deleted.emplace_back(
                      current.trajectories.at(trajectoryId), content);
                  try {
                    DeleteTrajectoryFile(current, trajectoryId);
                  } catch (...) {
                    workResult->deleted.pop_back();
                    throw;
                  }
                }
              },
              [state, change, target, id, token, revision, workResult,
               finish](std::exception_ptr error) mutable {
                std::optional<application::DocumentView> appliedView;
                std::optional<std::uint64_t> beforeRevision;
                std::string message;
                if (!error) {
                  try {
                    beforeRevision = state->coordinator.WorkspaceRevision();
                    application::OperationResult<application::DocumentView>
                        applied = application::CoordinatorError{
                            application::CoordinatorErrorCode::operation_failed,
                            "workspace change could not be applied"};
                    if (change == TrajectoryChange::undo ||
                        change == TrajectoryChange::redo) {
                      applied = state->coordinator.CompleteWorkspaceHistory(
                          change == TrajectoryChange::redo, target, revision,
                          token);
                    } else {
                      const auto view = std::get<application::DocumentView>(
                          state->coordinator.GetView());
                      auto document =
                          static_cast<DocumentContent>(*view.snapshot);
                      if (change == TrajectoryChange::create) {
                        document.trajectories = document.trajectories.set(
                            id, *workResult->newTrajectory);
                      } else {
                        document.trajectories = document.trajectories.erase(id);
                      }
                      applied = state->coordinator.CompleteWorkspaceEdit(
                          std::move(document), target, view.revision, token);
                    }
                    if (const auto* applyError =
                            std::get_if<application::CoordinatorError>(
                                &applied)) {
                      throw std::runtime_error(applyError->message);
                    }
                    state->RememberFiles(token, target);
                    appliedView =
                        std::get<application::DocumentView>(std::move(applied));
                  } catch (const std::exception& exception) {
                    message = exception.what();
                  } catch (...) {
                    message = "unknown trajectory completion error";
                  }
                } else {
                  message = ExceptionMessage(error);
                }
                if (appliedView) {
                  finish(std::move(*appliedView));
                  return;
                }
                if (beforeRevision &&
                    state->coordinator.WorkspaceRevision() != *beforeRevision) {
                  message +=
                      "\nDocument changes were applied; files were not rolled "
                      "back.";
                  finish(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                        message});
                  return;
                }
                try {
                  state->filesystemQueue.RunPhase(
                      [workResult] {
                        workResult->rollbackErrors = RollbackTrajectoryFiles(
                            workResult->created, workResult->deleted);
                      },
                      [workResult, message,
                       finish](std::exception_ptr rollbackError) mutable {
                        if (rollbackError) {
                          message += "\nRollback failed: " +
                                     ExceptionMessage(rollbackError);
                        } else if (!workResult->rollbackErrors.empty()) {
                          message +=
                              "\nRollback failed:" + workResult->rollbackErrors;
                        }
                        finish(WorkspaceError{WorkspaceErrorCode::io_error,
                                              message});
                      });
                } catch (...) {
                  message += "\nCould not schedule rollback: " +
                             ExceptionMessage(std::current_exception());
                  finish(WorkspaceError{WorkspaceErrorCode::io_error, message});
                }
              });
        } catch (...) {
          finish(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                ExceptionMessage(std::current_exception())});
        }
      },
      history ? filesystem::OperationPurpose::history_transition
              : filesystem::OperationPurpose::trajectory_change);
}

WorkspaceOperationResult<std::monostate> WorkspaceService::Shutdown() {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is already stopped"};
  }
  try {
    auto completion = std::make_shared<std::promise<void>>();
    auto drained = completion->get_future().share();
    state_->filesystemQueue.Enqueue([completion] { completion->set_value(); });
    state_->drained = std::move(drained);
    state_->accepting.store(false);
  } catch (const std::exception& error) {
    return WorkspaceError{WorkspaceErrorCode::invalid_operation, error.what()};
  }
  return std::monostate{};
}

void WorkspaceService::WaitForWorkers() {
  if (state_->executor.IsCurrent() || state_->accepting.load()) {
    throw std::logic_error(
        "workspace workers must be joined off the executor context after "
        "shutdown");
  }
  state_->drained.get();
}

void Reload(session::DocumentStore& session,
            persistence::DocumentPersistence& state,
            const persistence::SerializedDocument& serialized) {
  auto prepared =
      session.PrepareReload(persistence::DeserializeDocument(serialized));
  state.ResetSaved(serialized);
  session.Reload(std::move(prepared));
}

void ReloadFiles(session::DocumentStore& session,
                 persistence::DocumentPersistence& state,
                 const persistence::DocumentFiles& files) {
  auto prepared = PrepareProjectReload(session, files);
  ApplyProjectReload(session, state, prepared);
}

PreparedProjectReload PrepareProjectReload(
    const session::DocumentStore& session,
    const persistence::DocumentFiles& files) {
  persistence::ValidateDocumentFiles(files);
  return {&session, session.Revision(), persistence::ReadDocumentFiles(files),
          files};
}

void ApplyProjectReload(session::DocumentStore& session,
                        persistence::DocumentPersistence& state,
                        const PreparedProjectReload& prepared) {
  if (prepared.owner != &session) {
    throw std::invalid_argument("prepared reload belongs to another session");
  }
  if (session.Revision() != prepared.revision) {
    throw std::invalid_argument(
        "document changed while project reload prepared");
  }

  auto document = persistence::DeserializeDocument(prepared.serialized);
  auto reload = session.PrepareReload(document);
  state.ResetSaved(prepared.serialized);
  session.Reload(std::move(reload));
}

void CreateProjectFiles(const persistence::DocumentFiles& files,
                        const persistence::SerializedDocument& serialized) {
  RequireProjectExtension(files.project);
  RequireVariablesExtension(files.variables);
  RequireTrajectoryExtensions(files);
  persistence::ValidateDocumentFiles(files);

  const auto project =
      wpi::util::json::parse_or_throw(serialized.project).get<Project>();
  if (!files.project.parent_path().empty() &&
      !std::filesystem::exists(files.project.parent_path())) {
    std::filesystem::create_directories(files.project.parent_path());
  }
  const auto resolvedVariables =
      persistence::ResolveVariablesFile(files.project, project.variablesFile);
  if (std::filesystem::weakly_canonical(files.variables) !=
      std::filesystem::weakly_canonical(resolvedVariables)) {
    throw std::invalid_argument("variables path does not match project");
  }
  if (serialized.trajectories.size() != files.trajectories.size()) {
    throw std::invalid_argument(
        "trajectory paths do not match document trajectories");
  }
  for (const auto& [id, content] : serialized.trajectories) {
    if (!files.trajectories.contains(id)) {
      throw std::invalid_argument("missing trajectory path: " + id);
    }
    auto trajectory =
        wpi::util::json::parse_or_throw(content).get<Trajectory>();
    if (id != trajectory.uuid) {
      throw std::invalid_argument("trajectory key does not match UUID");
    }
  }

  RequireNewFile(files.project);
  RequireNewFile(files.variables);
  for (const auto& [id, path] : files.trajectories) {
    (void)id;
    RequireNewFile(path);
  }

  if (!files.variables.parent_path().empty()) {
    std::filesystem::create_directories(files.variables.parent_path());
  }
  for (const auto& [id, path] : files.trajectories) {
    (void)id;
    if (!path.parent_path().empty()) {
      std::filesystem::create_directories(path.parent_path());
    }
  }

  std::vector<std::filesystem::path> created;
  try {
    choreo::util::WriteFileAtomically(files.project, serialized.project, false);
    created.push_back(files.project);
    choreo::util::WriteFileAtomically(files.variables, serialized.variables,
                                      false);
    created.push_back(files.variables);
    for (const auto& [id, content] : serialized.trajectories) {
      const auto& path = files.trajectories.at(id);
      choreo::util::WriteFileAtomically(path, content, false);
      created.push_back(path);
    }
  } catch (...) {
    const auto original = std::current_exception();
    std::string cleanupErrors;
    for (auto it = created.rbegin(); it != created.rend(); ++it) {
      std::error_code error;
      std::filesystem::remove(*it, error);
      if (error) {
        cleanupErrors += "\n  " + it->string() + ": " + error.message();
      }
    }
    if (!cleanupErrors.empty()) {
      try {
        std::rethrow_exception(original);
      } catch (const std::exception& error) {
        throw std::runtime_error(
            std::string{error.what()} +
            "\nFailed to remove partially created files:" + cleanupErrors);
      } catch (...) {
        throw std::runtime_error(
            "project creation failed with an unknown error"
            "\nFailed to remove partially created files:" +
            cleanupErrors);
      }
    }
    std::rethrow_exception(original);
  }
}

void CreateTrajectoryFile(const persistence::DocumentFiles& files,
                          const std::string& id,
                          const std::string& serializedTrajectory) {
  RequireTrajectoryExtensions(files);
  persistence::ValidateDocumentFiles(files);
  if (!files.trajectories.contains(id)) {
    throw std::invalid_argument("missing trajectory path: " + id);
  }
  auto trajectory =
      wpi::util::json::parse_or_throw(serializedTrajectory).get<Trajectory>();
  if (id != trajectory.uuid) {
    throw std::invalid_argument("trajectory key does not match UUID");
  }
  if (trajectory.config || trajectory.snapshot || trajectory.output) {
    throw std::invalid_argument(
        "new trajectories cannot contain generated data");
  }

  const auto& path = files.trajectories.at(id);
  RequireNewFile(path);
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path());
  }
  choreo::util::WriteFileAtomically(path, serializedTrajectory, false);
}

void DeleteTrajectoryFile(const persistence::DocumentFiles& files,
                          const std::string& id) {
  RequireTrajectoryExtensions(files);
  persistence::ValidateDocumentFiles(files);
  if (!files.trajectories.contains(id)) {
    throw std::invalid_argument("missing trajectory path: " + id);
  }

  const auto& path = files.trajectories.at(id);
  std::error_code error;
  const auto status = std::filesystem::symlink_status(path, error);
  if (error) {
    throw std::system_error(error, "cannot inspect trajectory file");
  }
  if (status.type() == std::filesystem::file_type::not_found ||
      status.type() == std::filesystem::file_type::symlink ||
      !std::filesystem::is_regular_file(status)) {
    throw std::invalid_argument(
        "trajectory path is missing or not a regular file");
  }
  std::error_code removeError;
  const bool removed = std::filesystem::remove(path, removeError);
  if (removeError) {
    throw std::system_error(removeError,
                            "cannot permanently delete trajectory file");
  }
  if (!removed) {
    throw std::runtime_error(
        "trajectory file disappeared before permanent deletion");
  }
}

}  // namespace choreo::document::workspace
