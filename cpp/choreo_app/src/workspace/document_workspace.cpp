// Copyright (c) Choreo contributors

#include "choreo/document/document_workspace.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <exception>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

#include "../coroutine_queue.hpp"
#include "choreo/util/atomic_file.hpp"

namespace choreo::document::workspace {
namespace {

// Mark a project transition active until the last owner releases this object.
class ProjectTransition {
 public:
  explicit ProjectTransition(filesystem::FilesystemQueue& queue)
      : queue_{queue} {
    queue_.BeginProjectTransition();
  }
  ~ProjectTransition() { queue_.EndProjectTransition(); }

 private:
  filesystem::FilesystemQueue& queue_;
};

WorkspaceError TransitionInProgress() {
  return {WorkspaceErrorCode::project_transition_in_progress,
          "a project transition is in progress"};
}

WorkspaceOperationResult<application::DocumentView> CurrentView(
    application::DocumentCoordinator& coordinator) {
  auto result = coordinator.GetView();
  if (const auto* error = std::get_if<application::CoordinatorError>(&result)) {
    return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          error->message};
  }
  return std::get<application::DocumentView>(std::move(result));
}

// Reject empty paths or paths without the required project extension.
void RequireProjectExtension(const std::filesystem::path& project) {
  if (project.empty() || project.extension() != ".chor") {
    throw std::invalid_argument("project file must use a .chor extension");
  }
}

// Reject empty paths or paths without the required variables extension.
void RequireVariablesExtension(const std::filesystem::path& variables) {
  if (variables.empty() || variables.extension() != ".chex") {
    throw std::invalid_argument("variables file must use a .chex extension");
  }
}

// Require nonempty trajectory IDs and .traj paths for every trajectory.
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

// Reject an existing file or symlink at a proposed creation path.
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

// Extract an exception message for workspace status and error results.
std::string ExceptionMessage(std::exception_ptr error) {
  try {
    std::rethrow_exception(error);
  } catch (const std::exception& exception) {
    return exception.what();
  } catch (...) {
    return "unknown trajectory change error";
  }
}

// Record transition failures and report them if the caller abandoned its wait.
struct WorkspaceTaskObserver {
  void Failed(std::string message) {
    error = std::move(message);
    if (abandoned) {
      Report();
    }
  }

  void Abandon() {
    abandoned = true;
    if (error) {
      Report();
    }
  }

  void Report() {
    std::cerr << "Abandoned workspace transition failed: " << *error << '\n';
    error.reset();
  }

  bool abandoned = false;
  std::optional<std::string> error;
};

struct WorkspaceTaskWaiter {
  std::shared_ptr<WorkspaceTaskObserver> observer;
  bool delivered = false;
  ~WorkspaceTaskWaiter() {
    if (!delivered) {
      observer->Abandon();
    }
  }
};

// Own an accepted transition task independently of the caller's wait and
// deliver its result or a converted exception through the completion callback.
template <typename Result>
class OwnedWorkspaceTask : public std::enable_shared_from_this<
                               OwnedWorkspaceTask<Result>> {
 public:
  using Awaiter = choreo::async::CallbackAwaiter<std::shared_ptr<Result>>;

  static void Start(application::SequentialExecutor& executor,
                    coro::task<Result> task,
                    typename Awaiter::Completion completion,
                    std::shared_ptr<WorkspaceTaskObserver> observer) {
    auto owner = std::shared_ptr<OwnedWorkspaceTask>(
        new OwnedWorkspaceTask(executor, std::move(task),
                               std::move(completion), std::move(observer)));
    std::weak_ptr<OwnedWorkspaceTask> weak = owner;
    owner->release_ = executor.Reserve([weak] {
      if (auto owner = weak.lock()) {
        owner->keepAlive_.reset();
      }
    });
    owner->keepAlive_ = owner;
    try {
      owner->scope_.Start(owner->Run());
      owner->scope_.Close();
    } catch (...) {
      owner->keepAlive_.reset();
      throw;
    }
  }

 private:
  OwnedWorkspaceTask(application::SequentialExecutor& executor,
                     coro::task<Result> task,
                     typename Awaiter::Completion completion,
                     std::shared_ptr<WorkspaceTaskObserver> observer)
      : executor_{executor},
        task_{std::move(task)},
        completion_{std::move(completion)},
        observer_{std::move(observer)},
        scope_{executor, [](std::exception_ptr error) {
                 std::cerr << "Workspace task failed: "
                           << ExceptionMessage(error) << '\n';
               }} {}

  coro::task<void> Run() {
    struct Release {
      OwnedWorkspaceTask& owner;
      ~Release() {
        owner.executor_.PostReserved(std::move(owner.release_));
      }
    } release{*this};
    try {
      auto result = co_await std::move(task_);
      task_ = {};
      Complete(std::move(result));
    } catch (...) {
      auto error = std::current_exception();
      task_ = {};
      Complete(WorkspaceError{WorkspaceErrorCode::invalid_operation,
                              ExceptionMessage(error)});
    }
  }

  void Complete(Result result) {
    if (const auto* error = std::get_if<WorkspaceError>(&result)) {
      observer_->Failed(error->message);
    }
    completion_(std::make_shared<Result>(std::move(result)));
  }

  application::SequentialExecutor& executor_;
  coro::task<Result> task_;
  typename Awaiter::Completion completion_;
  std::shared_ptr<WorkspaceTaskObserver> observer_;
  choreo::async::AsyncTaskScope scope_;
  std::unique_ptr<application::SequentialExecutor::ReservedTask> release_;
  std::shared_ptr<OwnedWorkspaceTask> keepAlive_;
};

// Start an owned transition, await its result, and mark an abandoned wait.
template <typename Result>
coro::task<Result> RunOwnedWorkspaceTask(
    application::SequentialExecutor& executor, coro::task<Result> task) {
  using Awaiter = typename OwnedWorkspaceTask<Result>::Awaiter;
  auto ownedTask = std::make_shared<coro::task<Result>>(std::move(task));
  WorkspaceTaskWaiter waiter{std::make_shared<WorkspaceTaskObserver>()};
  auto outcome = co_await Awaiter{
      executor, {},
      [&executor, ownedTask, observer = waiter.observer](
          typename Awaiter::Completion completion) {
        OwnedWorkspaceTask<Result>::Start(
            executor, std::move(*ownedTask), std::move(completion),
            std::move(observer));
      }};
  if (const auto* failure =
          std::get_if<choreo::async::CallbackFailure>(&outcome)) {
    std::rethrow_exception(failure->Error());
  }
  if (std::holds_alternative<choreo::async::CallbackCancelled>(outcome)) {
    throw std::logic_error("workspace operation wait was cancelled");
  }
  waiter.delivered = true;
  co_return std::move(*std::get<std::shared_ptr<Result>>(outcome));
}

void PrepareCreateProjectFiles(
    const persistence::DocumentFiles& files,
    const persistence::SerializedDocument& serialized);

}  // namespace

struct WorkspaceService::State : std::enable_shared_from_this<State> {
  State(application::DocumentCoordinator& coordinator,
        application::SequentialExecutor& executor,
        filesystem::FilesystemQueue& filesystemQueue)
      : coordinator{coordinator},
        executor{executor},
        filesystemQueue{filesystemQueue},
        projectOpen{true} {}

  // Retain trajectory paths for undo/redo within the current project lifetime.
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

  // Publish a failed workspace status and return the associated error.
  WorkspaceOperationResult<application::DocumentView> ReportOperationFailure(
      application::ProjectToken token, const std::string& operationId,
      std::exception_ptr exception) {
    auto message = ExceptionMessage(exception);
    const auto published = coordinator.PublishStatus(
        {application::ServiceKind::workspace, operationId,
         application::ServiceStatusState::failed, std::nullopt, message},
        token);
    if (const auto* error =
            std::get_if<application::CoordinatorError>(&published)) {
      std::cerr << "Cannot publish workspace failure: " << error->message
                << '\n';
      return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                            error->message};
    }
    return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          std::move(message)};
  }

  static coro::task<WorkspaceOperationResult<application::DocumentView>>
  ReadProject(std::shared_ptr<State> state, ProjectSource source,
              application::ProjectToken token, std::uint64_t revision,
              bool replacing,
              filesystem::detail::CoroutineOperation& execution);
  static coro::task<WorkspaceOperationResult<application::DocumentView>>
  FirstSave(std::shared_ptr<State> state,
            std::shared_ptr<const Document> snapshot,
            persistence::DocumentFiles files, application::ProjectToken token,
            filesystem::detail::CoroutineOperation& execution);
  static coro::task<WorkspaceOperationResult<std::monostate>> CreateFiles(
      persistence::DocumentFiles files,
      persistence::SerializedDocument serialized,
      filesystem::detail::CoroutineOperation& execution);
  static coro::task<WorkspaceOperationResult<application::DocumentView>>
  WriteFirstSave(std::shared_ptr<State> state,
                 std::shared_ptr<const Document> snapshot,
                 persistence::DocumentFiles files,
                 application::ProjectToken token,
                 filesystem::detail::CoroutineOperation& execution);
  static coro::task<WorkspaceOperationResult<application::DocumentView>>
  CreateProject(std::shared_ptr<State> state, persistence::DocumentFiles files,
                persistence::SerializedDocument serialized,
                application::ProjectToken token,
                filesystem::detail::CoroutineOperation& execution);
  static coro::task<WorkspaceOperationResult<application::DocumentView>>
  ChangeTrajectory(std::shared_ptr<State> state, TrajectoryChange change,
                   persistence::DocumentFiles current,
                   persistence::DocumentFiles target, std::string id,
                   std::string serializedTrajectory,
                   std::shared_ptr<const Document> historyTarget,
                   application::ProjectToken token, std::uint64_t revision,
                   std::function<void(application::DocumentView)> committed,
                   filesystem::detail::CoroutineOperation& execution);
  static coro::task<void> ChangeTrajectoryWithStatus(
      std::shared_ptr<State> state, TrajectoryChange change,
      persistence::DocumentFiles current, persistence::DocumentFiles target,
      std::string id, std::string serializedTrajectory,
      std::shared_ptr<const Document> historyTarget,
      application::ProjectToken token, std::uint64_t revision,
      std::string operationId,
      std::function<void(WorkspaceOperationResult<application::DocumentView>)>
          completion,
      filesystem::detail::CoroutineOperation& execution);
  WorkspaceOperationResult<std::monostate> CloseProject(bool discardUnsaved);
  static coro::task<void> Defer(std::shared_ptr<State> state);
  static coro::task<WorkspaceOperationResult<application::DocumentView>>
  ReplaceWhenReady(std::shared_ptr<State> state,
                   persistence::DocumentFiles files,
                   application::ProjectToken token,
                   std::shared_ptr<ProjectTransition> transition);
  static coro::task<WorkspaceOperationResult<std::monostate>> CloseOwned(
      std::shared_ptr<State> state, bool discardUnsaved,
      application::ProjectToken token,
      std::shared_ptr<ProjectTransition> transition);
  static coro::task<WorkspaceOperationResult<bool>> HasWaitingWork(
      std::shared_ptr<State> state,
      std::shared_ptr<ProjectTransition> transition);
  static coro::task<WorkspaceOperationResult<bool>> CheckWaitingWork(
      std::shared_ptr<State> state,
      filesystem::detail::CoroutineOperation& execution);
  static coro::task<std::optional<WorkspaceOperationResult<std::monostate>>>
  CloseWhenReady(std::shared_ptr<State> state, bool discardUnsaved,
                 application::ProjectToken token,
                 std::shared_ptr<ProjectTransition> transition);
  static coro::task<std::optional<WorkspaceOperationResult<std::monostate>>>
  CloseAttempt(std::shared_ptr<State> state, bool discardUnsaved,
               application::ProjectToken token,
               filesystem::detail::CoroutineOperation& execution);

  application::DocumentCoordinator& coordinator;
  application::SequentialExecutor& executor;
  filesystem::FilesystemQueue& filesystemQueue;
  std::atomic_bool accepting{true};
  bool projectOpen;
  application::ProjectToken projectToken;
  std::optional<application::ProjectToken> knownPathsToken;
  std::map<std::string, std::filesystem::path> knownPaths;
  std::shared_future<void> drained;

  // Complete after an active project transition ends and earlier queued work
  // reaches a filesystem barrier.
  void Drain(std::shared_ptr<std::promise<void>> completion) {
    if (!filesystemQueue.ProjectTransitionInProgress()) {
      filesystemQueue.Enqueue([completion] { completion->set_value(); });
      return;
    }
    filesystemQueue.AfterProjectTransition(
        [state = shared_from_this(), completion = std::move(completion)] {
          try {
            state->filesystemQueue.Enqueue(
                [completion] { completion->set_value(); });
          } catch (...) {
            completion->set_exception(std::current_exception());
          }
        });
  }
};

// Resume the transition on a later executor turn.
coro::task<void> WorkspaceService::State::Defer(std::shared_ptr<State> state) {
  using Awaiter = choreo::async::CallbackAwaiter<std::monostate>;
  auto outcome = co_await Awaiter{
      state->executor, {}, [state](Awaiter::Completion completion) {
        state->executor.Post([completion = std::move(completion)] {
          completion(std::monostate{});
        });
      }};
  if (const auto* failure =
          std::get_if<choreo::async::CallbackFailure>(&outcome)) {
    std::rethrow_exception(failure->Error());
  }
  if (std::holds_alternative<choreo::async::CallbackCancelled>(outcome)) {
    throw std::logic_error("project transition wait was cancelled");
  }
}

// Check for queued non-transition work from a project-transition queue slot.
coro::task<WorkspaceOperationResult<bool>>
WorkspaceService::State::CheckWaitingWork(
    std::shared_ptr<State> state,
    filesystem::detail::CoroutineOperation& execution) {
  co_return state->filesystemQueue.HasWaitingNonTransitionWork();
}

// Enqueue the waiting-work check while retaining the project transition.
coro::task<WorkspaceOperationResult<bool>>
WorkspaceService::State::HasWaitingWork(
    std::shared_ptr<State> state,
    std::shared_ptr<ProjectTransition> transition) {
  using Result = WorkspaceOperationResult<bool>;
  co_return co_await filesystem::detail::CoroutineOperation::Submit<Result>(
      state->filesystemQueue, state->executor,
      filesystem::OperationPurpose::project_transition,
      [state, transition](auto& execution) {
        return CheckWaitingWork(state, execution);
      },
      [](std::exception_ptr error) -> Result {
        return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                              ExceptionMessage(error)};
      });
}

// Check the project token, return no result while non-transition work remains
// queued, and otherwise attempt close.
coro::task<std::optional<WorkspaceOperationResult<std::monostate>>>
WorkspaceService::State::CloseAttempt(
    std::shared_ptr<State> state, bool discardUnsaved,
    application::ProjectToken token,
    filesystem::detail::CoroutineOperation& execution) {
  if (state->projectToken != token) {
    co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                             "project changed before it could be closed"};
  }
  if (state->filesystemQueue.HasWaitingNonTransitionWork()) {
    co_return std::nullopt;
  }
  co_return state->CloseProject(discardUnsaved);
}

// Enqueue a close attempt while retaining the project transition.
coro::task<std::optional<WorkspaceOperationResult<std::monostate>>>
WorkspaceService::State::CloseWhenReady(
    std::shared_ptr<State> state, bool discardUnsaved,
    application::ProjectToken token,
    std::shared_ptr<ProjectTransition> transition) {
  using Result = std::optional<WorkspaceOperationResult<std::monostate>>;
  co_return co_await filesystem::detail::CoroutineOperation::Submit<Result>(
      state->filesystemQueue, state->executor,
      filesystem::OperationPurpose::project_transition,
      [state, discardUnsaved, token, transition](auto& execution) {
        return CloseAttempt(state, discardUnsaved, token, execution);
      },
      [](std::exception_ptr error) -> Result {
        return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                              ExceptionMessage(error)};
      });
}

// Discover or verify file mappings, read and deserialize on the worker, then
// revalidate replacement state and install the document, baselines, and paths.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::State::ReadProject(
    std::shared_ptr<State> state, ProjectSource source,
    application::ProjectToken token, std::uint64_t revision, bool replacing,
    filesystem::detail::CoroutineOperation& execution) {
  const auto current = state->coordinator.GetProjectToken();
  if (!std::holds_alternative<application::ProjectToken>(current) ||
      std::get<application::ProjectToken>(current) != token) {
    co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                             "project changed before files could be read"};
  }
  if (replacing) {
    const auto view = state->coordinator.GetView();
    const auto* currentView = std::get_if<application::DocumentView>(&view);
    if (!currentView || currentView->revision != revision) {
      co_return WorkspaceError{WorkspaceErrorCode::stale_revision,
                               "document changed before files could be read"};
    }
    if (currentView->dirty.project || currentView->dirty.variables ||
        std::any_of(currentView->dirty.trajectories.begin(),
                    currentView->dirty.trajectories.end(),
                    [](const auto& item) { return item.second; })) {
      co_return WorkspaceError{WorkspaceErrorCode::unsaved_changes,
                               "project has unsaved changes"};
    }
  }

  persistence::DocumentFiles files;
  persistence::SerializedDocument serialized;
  std::optional<DocumentContent> document;
  const auto error = co_await execution.OnWorker([&] {
    if (const auto* project = std::get_if<std::filesystem::path>(&source)) {
      files = persistence::DiscoverDocumentFiles(*project);
    } else {
      files = std::get<persistence::DocumentFiles>(std::move(source));
      const auto discovered = persistence::DiscoverDocumentFiles(files.project);
      for (const auto& [id, path] : discovered.trajectories) {
        const auto supplied = files.trajectories.find(id);
        std::error_code compareError;
        if (supplied == files.trajectories.end() ||
            !std::filesystem::equivalent(path, supplied->second,
                                         compareError) ||
            compareError) {
          throw std::invalid_argument(
              "project file map omits or conflicts with trajectory: " +
              path.string());
        }
      }
    }
    serialized = persistence::ReadDocumentFiles(files);
    document = persistence::DeserializeDocument(serialized);
  });
  if (error) {
    co_return WorkspaceError{WorkspaceErrorCode::io_error,
                             ExceptionMessage(error)};
  }
  if (replacing) {
    const auto view = state->coordinator.GetView();
    if (const auto* viewError =
            std::get_if<application::CoordinatorError>(&view)) {
      co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               viewError->message};
    }
    const auto& documentView = std::get<application::DocumentView>(view);
    if (token != documentView.projectToken) {
      co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                               "project changed while files were being read"};
    }
    if (documentView.revision != revision) {
      co_return WorkspaceError{WorkspaceErrorCode::stale_revision,
                               "document changed while files were being read"};
    }
  }
  const auto opened =
      replacing ? state->coordinator.ReplaceProject(
                      std::move(*document), std::move(serialized), token)
                : state->coordinator.OpenProject(std::move(*document),
                                                 std::move(serialized), token);
  if (const auto* documentView =
          std::get_if<application::DocumentView>(&opened)) {
    state->projectOpen = true;
    state->projectToken = documentView->projectToken;
    const auto setFilesResult =
        state->coordinator.SetProjectFiles(files, documentView->projectToken);
    if (const auto* setFilesError =
            std::get_if<application::CoordinatorError>(&setFilesResult)) {
      co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               setFilesError->message};
    }
    co_return *documentView;
  } else {
    const auto& openError = std::get<application::CoordinatorError>(opened);
    co_return WorkspaceError{
        openError.code == application::CoordinatorErrorCode::stale_project
            ? WorkspaceErrorCode::stale_project
            : WorkspaceErrorCode::invalid_operation,
        openError.message};
  }
}

// Run first save and publish its terminal workspace status.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::State::FirstSave(
    std::shared_ptr<State> state, std::shared_ptr<const Document> snapshot,
    persistence::DocumentFiles files, application::ProjectToken token,
    filesystem::detail::CoroutineOperation& execution) {
  WorkspaceOperationResult<application::DocumentView> outcome = WorkspaceError{
      WorkspaceErrorCode::invalid_operation, "first save did not complete"};
  try {
    outcome = co_await WriteFirstSave(state, std::move(snapshot),
                                      std::move(files), token, execution);
  } catch (...) {
    outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             ExceptionMessage(std::current_exception())};
  }
  try {
    const auto* error = std::get_if<WorkspaceError>(&outcome);
    const auto published = state->coordinator.PublishStatus(
        {application::ServiceKind::workspace, "first-save",
         error ? application::ServiceStatusState::failed
               : application::ServiceStatusState::succeeded,
         std::nullopt, error ? error->message : "project files created"},
        token);
    if (const auto* statusError =
            std::get_if<application::CoordinatorError>(&published)) {
      outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               statusError->message};
    }
  } catch (...) {
    outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             ExceptionMessage(std::current_exception())};
  }
  co_return outcome;
}

// Create the project files on the worker and return any creation error.
coro::task<WorkspaceOperationResult<std::monostate>>
WorkspaceService::State::CreateFiles(
    persistence::DocumentFiles files,
    persistence::SerializedDocument serialized,
    filesystem::detail::CoroutineOperation& execution) {
  const auto error = co_await execution.OnWorker(
      [&] { CreateProjectFiles(files, serialized); });
  if (error) {
    co_return WorkspaceError{WorkspaceErrorCode::io_error,
                             ExceptionMessage(error)};
  }
  co_return std::monostate{};
}

// Serialize the captured in-memory snapshot, create its files, record their
// saved baselines, and set their paths for the still-current project.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::State::WriteFirstSave(
    std::shared_ptr<State> state, std::shared_ptr<const Document> snapshot,
    persistence::DocumentFiles files, application::ProjectToken token,
    filesystem::detail::CoroutineOperation& execution) {
  const auto current = state->coordinator.GetProjectToken();
  const auto projectFiles = state->coordinator.GetProjectFiles();
  if (!std::holds_alternative<application::ProjectToken>(current) ||
      std::get<application::ProjectToken>(current) != token ||
      !std::holds_alternative<std::optional<persistence::DocumentFiles>>(
          projectFiles) ||
      std::get<std::optional<persistence::DocumentFiles>>(projectFiles)) {
    co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                             "project changed before first save"};
  }
  persistence::SerializedDocument serialized;
  const auto error = co_await execution.OnWorker([&] {
    serialized = persistence::SerializeDocument(*snapshot);
  });
  if (error) {
    co_return WorkspaceError{WorkspaceErrorCode::io_error,
                             ExceptionMessage(error)};
  }
  const auto created = co_await CreateFiles(files, serialized, execution);
  if (const auto* createError = std::get_if<WorkspaceError>(&created)) {
    co_return *createError;
  }
  persistence::SaveSet saved;
  saved.project = true;
  saved.variables = true;
  for (const auto& [id, content] : serialized.trajectories) {
    saved.trajectories.insert(id);
  }
  auto recorded = state->coordinator.RecordSavedFiles(std::move(serialized),
                                                      saved, {}, token);
  if (const auto* saveError =
          std::get_if<application::CoordinatorError>(&recorded)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             saveError->message};
  }
  const auto setFilesResult = state->coordinator.SetProjectFiles(files, token);
  if (const auto* setFilesError =
          std::get_if<application::CoordinatorError>(&setFilesResult)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             setFilesError->message};
  }
  co_return std::get<application::DocumentView>(std::move(recorded));
}

// Deserialize and create files on the worker, then open the project and set
// its file paths.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::State::CreateProject(
    std::shared_ptr<State> state, persistence::DocumentFiles files,
    persistence::SerializedDocument serialized, application::ProjectToken token,
    filesystem::detail::CoroutineOperation& execution) {
  const auto current = state->coordinator.GetProjectToken();
  const auto view = state->coordinator.GetView();
  const auto* error = std::get_if<application::CoordinatorError>(&view);
  if (!std::holds_alternative<application::ProjectToken>(current) ||
      std::get<application::ProjectToken>(current) != token || !error ||
      error->code != application::CoordinatorErrorCode::project_closed) {
    co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                             "project changed before files could be created"};
  }
  std::optional<DocumentContent> document;
  const auto workError = co_await execution.OnWorker([&] {
    document = persistence::DeserializeDocument(serialized);
  });
  if (workError) {
    co_return WorkspaceError{WorkspaceErrorCode::io_error,
                             ExceptionMessage(workError)};
  }
  const auto created = co_await CreateFiles(files, serialized, execution);
  if (const auto* createError = std::get_if<WorkspaceError>(&created)) {
    co_return *createError;
  }
  const auto opened = state->coordinator.OpenProject(
      std::move(*document), std::move(serialized), token);
  if (const auto* documentView =
          std::get_if<application::DocumentView>(&opened)) {
    state->projectOpen = true;
    state->projectToken = documentView->projectToken;
    const auto setFilesResult =
        state->coordinator.SetProjectFiles(files, documentView->projectToken);
    if (const auto* setFilesError =
            std::get_if<application::CoordinatorError>(&setFilesResult)) {
      co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               setFilesError->message};
    }
    co_return *documentView;
  } else {
    const auto& openError = std::get<application::CoordinatorError>(opened);
    co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                             openError.message};
  }
}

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

// Stop accepting work. Off the executor, wait for an existing drain or enqueue
// one when file work remains; on the executor, report outstanding work.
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
          state->Drain(completion);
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

// Check executor affinity and refresh the cached project token and open state.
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

coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::OpenProject(persistence::DocumentFiles files) {
  return OpenProjectSource(std::move(files));
}

coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::OpenProject(std::filesystem::path project) {
  return OpenProjectSource(std::move(project));
}

// Start an open transition for either an explicit file map or project path.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::OpenProjectSource(ProjectSource source) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    co_return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                             "workspace service is stopped"};
  }
  auto state = state_;
  if (state->filesystemQueue.ProjectTransitionInProgress()) {
    co_return TransitionInProgress();
  }
  auto transition = std::make_shared<ProjectTransition>(state->filesystemQueue);
  if (state_->projectOpen) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "a project is already open"};
  }
  const auto view = state_->coordinator.GetView();
  if (const auto* error = std::get_if<application::CoordinatorError>(&view)) {
    if (error->code == application::CoordinatorErrorCode::project_closed) {
      using Result = WorkspaceOperationResult<application::DocumentView>;
      auto result =
          co_await filesystem::detail::CoroutineOperation::Submit<Result>(
              state->filesystemQueue, state->executor,
              filesystem::OperationPurpose::project_transition,
              [state, source = std::move(source), token = state->projectToken,
               transition](auto& execution) mutable {
                return State::ReadProject(state, std::move(source), token, 0,
                                          false, execution);
              },
              [](std::exception_ptr failure) -> Result {
                return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                                      ExceptionMessage(failure)};
              });
      transition.reset();
      if (std::holds_alternative<application::DocumentView>(result)) {
        co_return CurrentView(state->coordinator);
      }
      co_return result;
    }
  }
  co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                           "cannot open project in the current state"};
}

coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::ReplaceProject(persistence::DocumentFiles files) {
  RequireExecutorContext();
  auto state = state_;
  if (!state->accepting.load()) {
    co_return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                             "workspace service is stopped"};
  }
  if (state->filesystemQueue.ProjectTransitionInProgress()) {
    co_return TransitionInProgress();
  }
  auto transition = std::make_shared<ProjectTransition>(state->filesystemQueue);
  if (!state->projectOpen) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "no project is open to replace"};
  }
  const auto token = state->projectToken;
  co_return co_await RunOwnedWorkspaceTask(
      state->executor, State::ReplaceWhenReady(state, std::move(files), token,
                                               std::move(transition)));
}

// Drain prior and follow-up work, reject unsaved changes, and read the
// replacement while retaining the project transition.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::State::ReplaceWhenReady(
    std::shared_ptr<State> state, persistence::DocumentFiles files,
    application::ProjectToken token,
    std::shared_ptr<ProjectTransition> transition) {
  co_await State::Defer(state);
  for (;;) {
    const auto waiting = co_await State::HasWaitingWork(state, transition);
    if (const auto* error = std::get_if<WorkspaceError>(&waiting)) {
      co_return *error;
    }
    if (!std::get<bool>(waiting)) {
      break;
    }
  }
  if (!state->projectOpen || state->projectToken != token) {
    co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                             "project changed before replacement"};
  }
  const auto view = state->coordinator.GetView();
  const auto* documentView = std::get_if<application::DocumentView>(&view);
  if (!documentView) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "cannot replace project in the current state"};
  }
  const auto currentFiles = state->coordinator.GetProjectFiles();
  const auto* projectFiles =
      std::get_if<std::optional<persistence::DocumentFiles>>(&currentFiles);
  if (!projectFiles) {
    const auto& error = std::get<application::CoordinatorError>(currentFiles);
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error.message};
  }
  if (!*projectFiles || documentView->dirty.project ||
      documentView->dirty.variables ||
      std::any_of(documentView->dirty.trajectories.begin(),
                  documentView->dirty.trajectories.end(),
                  [](const auto& item) { return item.second; })) {
    co_return WorkspaceError{WorkspaceErrorCode::unsaved_changes,
                             "project has unsaved changes"};
  }
  using Result = WorkspaceOperationResult<application::DocumentView>;
  auto result = co_await filesystem::detail::CoroutineOperation::Submit<Result>(
      state->filesystemQueue, state->executor,
      filesystem::OperationPurpose::project_transition,
      [state, files = std::move(files), token = documentView->projectToken,
       revision = documentView->revision, transition](auto& execution) mutable {
        return State::ReadProject(state, std::move(files), token, revision,
                                  true, execution);
      },
      [](std::exception_ptr error) -> Result {
        return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                              ExceptionMessage(error)};
      });
  transition.reset();
  if (std::holds_alternative<application::DocumentView>(result)) {
    co_return CurrentView(state->coordinator);
  }
  co_return result;
}

coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::ReloadProject(persistence::DocumentFiles files) {
  return ReplaceProject(std::move(files));
}

// Reject unsaved projects or projects without file paths unless discarding,
// then close and update the workspace's project token.
WorkspaceOperationResult<std::monostate> WorkspaceService::State::CloseProject(
    bool discardUnsaved) {
  if (!projectOpen) {
    return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "no project is open"};
  }
  const auto current = coordinator.GetView();
  const auto* view = std::get_if<application::DocumentView>(&current);
  if (!view) {
    return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "cannot close project in the current state"};
  }
  const auto files = coordinator.GetProjectFiles();
  const auto* projectFiles =
      std::get_if<std::optional<persistence::DocumentFiles>>(&files);
  if (!projectFiles) {
    const auto& error = std::get<application::CoordinatorError>(files);
    return WorkspaceError{WorkspaceErrorCode::invalid_operation, error.message};
  }
  if (!discardUnsaved &&
      (!*projectFiles || view->dirty.project || view->dirty.variables ||
       std::any_of(view->dirty.trajectories.begin(),
                   view->dirty.trajectories.end(),
                   [](const auto& item) { return item.second; }))) {
    return WorkspaceError{WorkspaceErrorCode::unsaved_changes,
                          "project has unsaved changes"};
  }
  const auto closed = coordinator.CloseProject(projectToken);
  if (const auto* token = std::get_if<application::ProjectToken>(&closed)) {
    projectOpen = false;
    projectToken = *token;
    return std::monostate{};
  } else {
    const auto& error = std::get<application::CoordinatorError>(closed);
    return WorkspaceError{
        error.code == application::CoordinatorErrorCode::stale_project
            ? WorkspaceErrorCode::stale_project
            : WorkspaceErrorCode::invalid_operation,
        error.message};
  }
}

coro::task<WorkspaceOperationResult<std::monostate>>
WorkspaceService::CloseProject(bool discardUnsaved) {
  RequireExecutorContext();
  auto state = state_;
  if (!state->accepting.load()) {
    co_return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                             "workspace service is stopped"};
  }
  if (state->filesystemQueue.ProjectTransitionInProgress()) {
    co_return TransitionInProgress();
  }
  auto transition = std::make_shared<ProjectTransition>(state->filesystemQueue);
  const auto token = state->projectToken;
  co_return co_await RunOwnedWorkspaceTask(
      state->executor,
      State::CloseOwned(state, discardUnsaved, token, std::move(transition)));
}

// Retry close barriers until queued non-transition work has drained or the
// project token changes.
coro::task<WorkspaceOperationResult<std::monostate>>
WorkspaceService::State::CloseOwned(
    std::shared_ptr<State> state, bool discardUnsaved,
    application::ProjectToken token,
    std::shared_ptr<ProjectTransition> transition) {
  co_await State::Defer(state);
  for (;;) {
    if (state->projectToken != token) {
      transition.reset();
      co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                               "project changed before it could be closed"};
    }
    auto result = co_await State::CloseWhenReady(state, discardUnsaved, token,
                                                 transition);
    if (result) {
      transition.reset();
      co_return std::move(*result);
    }
  }
}

WorkspaceOperationResult<application::DocumentView>
WorkspaceService::CreateInMemoryProject(DocumentContent document) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                          "workspace service is stopped"};
  }
  if (state_->filesystemQueue.ProjectTransitionInProgress()) {
    return TransitionInProgress();
  }
  if (state_->projectOpen) {
    return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                          "a project is already open"};
  }
  auto opened = state_->coordinator.OpenInMemoryProject(std::move(document),
                                                        state_->projectToken);
  if (const auto* view = std::get_if<application::DocumentView>(&opened)) {
    state_->projectOpen = true;
    state_->projectToken = view->projectToken;
    return *view;
  } else {
    const auto& error = std::get<application::CoordinatorError>(opened);
    return WorkspaceError{
        error.code == application::CoordinatorErrorCode::stale_project
            ? WorkspaceErrorCode::stale_project
            : WorkspaceErrorCode::invalid_operation,
        error.message};
  }
}

coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::SaveInMemoryProject(persistence::DocumentFiles files) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    co_return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                             "workspace service is stopped"};
  }
  if (state_->filesystemQueue.ProjectTransitionInProgress()) {
    co_return TransitionInProgress();
  }
  if (!state_->projectOpen) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "no project is open"};
  }
  const auto currentFiles = state_->coordinator.GetProjectFiles();
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&currentFiles)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  if (std::get<std::optional<persistence::DocumentFiles>>(currentFiles)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "project already has file paths"};
  }
  const auto current = state_->coordinator.GetView();
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&current)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  const auto& view = std::get<application::DocumentView>(current);
  if (view.projectToken != state_->projectToken) {
    co_return WorkspaceError{WorkspaceErrorCode::stale_project,
                             "project changed before it could be saved"};
  }
  const auto token = view.projectToken;
  const auto status = state_->coordinator.PublishStatus(
      {application::ServiceKind::workspace, "first-save",
       application::ServiceStatusState::running, std::nullopt,
       "creating project files"},
      token);
  if (const auto* error = std::get_if<application::CoordinatorError>(&status)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  auto state = state_;
  using Result = WorkspaceOperationResult<application::DocumentView>;
  try {
    co_return co_await filesystem::detail::CoroutineOperation::Submit<Result>(
        state->filesystemQueue, state->executor,
        filesystem::OperationPurpose::initial_project_save,
        [state, snapshot = view.snapshot, files = std::move(files),
         token](auto& execution) mutable {
          return State::FirstSave(state, std::move(snapshot), std::move(files),
                                  token, execution);
        },
        [state, token](std::exception_ptr error) -> Result {
          return state->ReportOperationFailure(token, "first-save", error);
        });
  } catch (...) {
    co_return state->ReportOperationFailure(token, "first-save",
                                            std::current_exception());
  }
}

coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::CreateProject(persistence::DocumentFiles files,
                                persistence::SerializedDocument serialized) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    co_return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                             "workspace service is stopped"};
  }
  auto state = state_;
  if (state->filesystemQueue.ProjectTransitionInProgress()) {
    co_return TransitionInProgress();
  }
  auto transition = std::make_shared<ProjectTransition>(state->filesystemQueue);
  if (state_->projectOpen) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "a project is already open"};
  }

  const auto token = state_->projectToken;
  using Result = WorkspaceOperationResult<application::DocumentView>;
  auto result = co_await filesystem::detail::CoroutineOperation::Submit<Result>(
      state->filesystemQueue, state->executor,
      filesystem::OperationPurpose::project_transition,
      [state, files = std::move(files), serialized = std::move(serialized),
       token, transition](auto& execution) mutable {
        return State::CreateProject(state, std::move(files),
                                    std::move(serialized), token, execution);
      },
      [](std::exception_ptr error) -> Result {
        return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                              ExceptionMessage(error)};
      });
  transition.reset();
  if (std::holds_alternative<application::DocumentView>(result)) {
    co_return CurrentView(state->coordinator);
  }
  co_return result;
}

coro::task<WorkspaceOperationResult<std::monostate>>
WorkspaceService::CreateTrajectory(persistence::DocumentFiles files,
                                   std::string id,
                                   std::string serializedTrajectory) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    co_return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                             "workspace service is stopped"};
  }
  if (state_->filesystemQueue.ProjectTransitionInProgress()) {
    co_return TransitionInProgress();
  }
  if (!state_->projectOpen) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "no project is open"};
  }
  const auto currentFiles = state_->coordinator.GetProjectFiles();
  const auto* projectFiles =
      std::get_if<std::optional<persistence::DocumentFiles>>(&currentFiles);
  if (!projectFiles || !*projectFiles ||
      !persistence::CompatibleDocumentFiles(**projectFiles, files) ||
      (*projectFiles)->trajectories.contains(id) ||
      !files.trajectories.contains(id) ||
      files.trajectories.size() != (*projectFiles)->trajectories.size() + 1) {
    co_return WorkspaceError{
        WorkspaceErrorCode::invalid_operation,
        "trajectory creation requires the current project files"};
  }
  for (const auto& [existingId, path] : (*projectFiles)->trajectories) {
    if (!files.trajectories.contains(existingId)) {
      co_return WorkspaceError{
          WorkspaceErrorCode::invalid_operation,
          "trajectory creation requires the current project files"};
    }
  }
  const auto view =
      std::get<application::DocumentView>(state_->coordinator.GetView());
  if (view.snapshot->trajectories.find(id)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "trajectory already exists in the document"};
  }
  auto outcome = co_await RunTrajectoryChange(
      TrajectoryChange::create, **projectFiles, std::move(files), std::move(id),
      std::move(serializedTrajectory), {}, view.projectToken, view.revision);
  if (const auto* error = std::get_if<WorkspaceError>(&outcome)) {
    co_return *error;
  }
  co_return std::monostate{};
}

coro::task<WorkspaceOperationResult<std::monostate>>
WorkspaceService::DeleteTrajectory(persistence::DocumentFiles files,
                                   std::string id) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    co_return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                             "workspace service is stopped"};
  }
  if (state_->filesystemQueue.ProjectTransitionInProgress()) {
    co_return TransitionInProgress();
  }
  if (!state_->projectOpen) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "no project is open"};
  }
  const auto currentFiles = state_->coordinator.GetProjectFiles();
  const auto* projectFiles =
      std::get_if<std::optional<persistence::DocumentFiles>>(&currentFiles);
  if (!projectFiles || !*projectFiles ||
      (*projectFiles)->project != files.project ||
      (*projectFiles)->variables != files.variables ||
      (*projectFiles)->trajectories != files.trajectories ||
      !files.trajectories.contains(id)) {
    co_return WorkspaceError{
        WorkspaceErrorCode::invalid_operation,
        "trajectory deletion requires the current project files"};
  }
  const auto view =
      std::get<application::DocumentView>(state_->coordinator.GetView());
  if (!view.snapshot->trajectories.find(id)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "trajectory is not in the document"};
  }
  auto target = files;
  target.trajectories.erase(id);
  auto outcome = co_await RunTrajectoryChange(
      TrajectoryChange::remove, std::move(files), std::move(target),
      std::move(id), {}, {}, view.projectToken, view.revision);
  if (const auto* error = std::get_if<WorkspaceError>(&outcome)) {
    co_return *error;
  }
  co_return std::monostate{};
}

coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::Undo() {
  return ChangeHistory(false);
}

coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::Redo() {
  return ChangeHistory(true);
}

// Preview history and reconstruct trajectory file paths. Apply changes that
// do not alter file mappings directly; queue structural changes otherwise.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::ChangeHistory(bool redo) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    co_return WorkspaceError{WorkspaceErrorCode::workspace_stopped,
                             "workspace service is stopped"};
  }
  if (state_->filesystemQueue.ProjectTransitionInProgress()) {
    co_return TransitionInProgress();
  }
  const auto current = state_->coordinator.GetView();
  const auto* view = std::get_if<application::DocumentView>(&current);
  if (!view) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             "no project is open"};
  }
  const auto preview = state_->coordinator.PreviewHistory(redo);
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&preview)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  const auto target = std::get<std::shared_ptr<const Document>>(preview);
  const auto filesResult = state_->coordinator.GetProjectFiles();
  const auto* projectFiles =
      std::get_if<std::optional<persistence::DocumentFiles>>(&filesResult);
  if (!target || !projectFiles || !*projectFiles) {
    const auto applied =
        redo ? state_->coordinator.Redo() : state_->coordinator.Undo();
    if (const auto* error =
            std::get_if<application::CoordinatorError>(&applied)) {
      co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               error->message};
    } else {
      co_return std::get<application::DocumentView>(applied);
    }
  }
  auto targetFiles = **projectFiles;
  state_->RememberFiles(view->projectToken, **projectFiles);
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
      co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               "trajectory name cannot be used as a file name"};
    }
    targetFiles.trajectories.emplace(
        id, targetFiles.project.parent_path() / (trajectory.name + ".traj"));
  }
  if (targetFiles.trajectories == (*projectFiles)->trajectories) {
    const auto applied =
        redo ? state_->coordinator.Redo() : state_->coordinator.Undo();
    if (const auto* error =
            std::get_if<application::CoordinatorError>(&applied)) {
      co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               error->message};
    } else {
      co_return std::get<application::DocumentView>(applied);
    }
  }
  co_return co_await RunTrajectoryChange(
      redo ? TrajectoryChange::redo : TrajectoryChange::undo, **projectFiles,
      std::move(targetFiles), {}, {}, target, view->projectToken,
      view->revision);
}

// Publish a running status and enqueue a structural change. Deliver its
// in-memory commit once; later disk outcomes are published through status.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::RunTrajectoryChange(
    TrajectoryChange change, persistence::DocumentFiles current,
    persistence::DocumentFiles target, std::string id,
    std::string serializedTrajectory,
    std::shared_ptr<const Document> historyTarget,
    application::ProjectToken token, std::uint64_t revision) {
  const bool history =
      change == TrajectoryChange::undo || change == TrajectoryChange::redo;
  const auto pending = state_->coordinator.GetPendingTrajectoryFiles(token);
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&pending)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  const auto operationId =
      history ? std::string{"history"} : std::string{"trajectory:"} + id;
  const auto started = state_->coordinator.PublishStatus(
      {application::ServiceKind::workspace, operationId,
       application::ServiceStatusState::running, std::nullopt,
       "updating trajectory files"},
      token);
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&started)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  auto state = state_;
  using Result = WorkspaceOperationResult<application::DocumentView>;
  using Awaiter = choreo::async::CallbackAwaiter<std::shared_ptr<Result>>;
  Result outcome;
  try {
    state->RememberFiles(token, current);
    auto delivered = co_await Awaiter{
        state->executor,
        {},
        [state, change, current = std::move(current),
         target = std::move(target), id = std::move(id),
         serialized = std::move(serializedTrajectory),
         historyTarget = std::move(historyTarget), token, revision, operationId,
         history](Awaiter::Completion completion) mutable {
          auto replied = std::make_shared<bool>(false);
          auto respond = [completion, replied](Result result) {
            if (!*replied) {
              auto value = std::make_shared<Result>(std::move(result));
              *replied = true;
              completion(std::move(value));
            }
          };
          filesystem::detail::CoroutineOperation::Enqueue(
              state->filesystemQueue, state->executor,
              history ? filesystem::OperationPurpose::history_transition
                      : filesystem::OperationPurpose::trajectory_change,
              [state, change, current = std::move(current),
               target = std::move(target), id = std::move(id),
               serialized = std::move(serialized),
               historyTarget = std::move(historyTarget), token, revision,
               operationId, respond](auto& execution) mutable {
                return State::ChangeTrajectoryWithStatus(
                    state, change, std::move(current), std::move(target),
                    std::move(id), std::move(serialized),
                    std::move(historyTarget), token, revision, operationId,
                    respond, execution);
              },
              [state, token, operationId, respond](std::exception_ptr error) {
                respond(
                    state->ReportOperationFailure(token, operationId, error));
              });
        }};
    if (const auto* failure =
            std::get_if<choreo::async::CallbackFailure>(&delivered)) {
      std::rethrow_exception(failure->Error());
    }
    if (std::holds_alternative<choreo::async::CallbackCancelled>(delivered)) {
      throw std::logic_error("workspace change wait was cancelled");
    }
    outcome = std::move(*std::get<std::shared_ptr<Result>>(delivered));
  } catch (...) {
    co_return state->ReportOperationFailure(token, operationId,
                                            std::current_exception());
  }
  if (std::holds_alternative<application::DocumentView>(outcome)) {
    const auto view = state->coordinator.GetView();
    if (const auto* error = std::get_if<application::CoordinatorError>(&view)) {
      co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               error->message};
    }
    co_return std::get<application::DocumentView>(view);
  }
  co_return outcome;
}

// Run the structural change, deliver its commit or error, and publish its
// terminal status after the initial filesystem attempt.
coro::task<void> WorkspaceService::State::ChangeTrajectoryWithStatus(
    std::shared_ptr<State> state, TrajectoryChange change,
    persistence::DocumentFiles current, persistence::DocumentFiles target,
    std::string id, std::string serializedTrajectory,
    std::shared_ptr<const Document> historyTarget,
    application::ProjectToken token, std::uint64_t revision,
    std::string operationId,
    std::function<void(WorkspaceOperationResult<application::DocumentView>)>
        completion,
    filesystem::detail::CoroutineOperation& execution) {
  WorkspaceOperationResult<application::DocumentView> outcome =
      WorkspaceError{WorkspaceErrorCode::invalid_operation,
                     "trajectory change did not complete"};
  try {
    outcome = co_await ChangeTrajectory(
        state, change, std::move(current), std::move(target), std::move(id),
        std::move(serializedTrajectory), std::move(historyTarget), token,
        revision,
        [completion](application::DocumentView view) {
          completion(std::move(view));
        },
        execution);
  } catch (...) {
    outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             ExceptionMessage(std::current_exception())};
  }
  try {
    const auto* error = std::get_if<WorkspaceError>(&outcome);
    const auto published = state->coordinator.PublishStatus(
        {application::ServiceKind::workspace, operationId,
         error ? application::ServiceStatusState::failed
               : application::ServiceStatusState::succeeded,
         std::nullopt, error ? error->message : "trajectory files updated"},
        token);
    if (const auto* statusError =
            std::get_if<application::CoordinatorError>(&published)) {
      std::cerr << "Cannot publish workspace status: " << statusError->message
                << '\n';
      outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                               statusError->message};
    }
  } catch (const std::exception& error) {
    std::cerr << "Cannot publish workspace status: " << error.what() << '\n';
    outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             ExceptionMessage(std::current_exception())};
  } catch (...) {
    std::cerr << "Cannot publish workspace status\n";
    outcome = WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             ExceptionMessage(std::current_exception())};
  }
  completion(std::move(outcome));
  co_return;
}

// Validate file paths and prepare additions on the worker, commit the document
// and history first, then attempt pending deletions followed by creations.
// Record successful file changes and retain failures for later retry.
coro::task<WorkspaceOperationResult<application::DocumentView>>
WorkspaceService::State::ChangeTrajectory(
    std::shared_ptr<State> state, TrajectoryChange change,
    persistence::DocumentFiles current, persistence::DocumentFiles target,
    std::string id, std::string serializedTrajectory,
    std::shared_ptr<const Document> historyTarget,
    application::ProjectToken token, std::uint64_t revision,
    std::function<void(application::DocumentView)> committed,
    filesystem::detail::CoroutineOperation& execution) {
  const auto currentToken = state->coordinator.GetProjectToken();
  const auto projectFilesResult = state->coordinator.GetProjectFiles();
  const auto* projectFiles =
      std::get_if<std::optional<persistence::DocumentFiles>>(
          &projectFilesResult);
  if (!std::holds_alternative<application::ProjectToken>(currentToken) ||
      std::get<application::ProjectToken>(currentToken) != token ||
      !projectFiles || !*projectFiles ||
      (*projectFiles)->project != current.project ||
      (*projectFiles)->variables != current.variables ||
      (*projectFiles)->trajectories != current.trajectories) {
    co_return WorkspaceError{
        WorkspaceErrorCode::stale_project,
        "project file paths changed before trajectory work"};
  }
  if ((change == TrajectoryChange::undo || change == TrajectoryChange::redo) &&
      state->coordinator.WorkspaceRevision() != revision) {
    co_return WorkspaceError{WorkspaceErrorCode::stale_revision,
                             "document changed before history work"};
  }

  std::optional<Trajectory> newTrajectory;
  std::map<std::string, std::string> additions;
  const auto preparationError = co_await execution.OnWorker([&] {
    RequireTrajectoryExtensions(target);
    persistence::ValidateDocumentFiles(target);
    if (change == TrajectoryChange::create) {
      newTrajectory = wpi::util::json::parse_or_throw(serializedTrajectory)
                          .get<Trajectory>();
      if (newTrajectory->uuid != id || newTrajectory->config ||
          newTrajectory->snapshot || newTrajectory->output) {
        throw std::invalid_argument("invalid new trajectory content");
      }
    }
    for (const auto& [trajectoryId, path] : target.trajectories) {
      if (current.trajectories.contains(trajectoryId)) {
        continue;
      }
      if (historyTarget) {
        auto trajectory = historyTarget->trajectories.at(trajectoryId);
        trajectory.config.reset();
        trajectory.snapshot.reset();
        trajectory.output.reset();
        additions.emplace(trajectoryId,
                          wpi::util::json{trajectory}.to_string());
      } else {
        additions.emplace(trajectoryId, serializedTrajectory);
      }
    }
  });
  if (preparationError) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             ExceptionMessage(preparationError)};
  }

  application::OperationResult<application::DocumentView> applied =
      application::CoordinatorError{
          application::CoordinatorErrorCode::operation_failed,
          "workspace change could not be applied"};
  if (change == TrajectoryChange::undo || change == TrajectoryChange::redo) {
    applied = state->coordinator.CompleteWorkspaceHistory(
        change == TrajectoryChange::redo, target, revision, token);
  } else {
    const auto view =
        std::get<application::DocumentView>(state->coordinator.GetView());
    auto document = static_cast<DocumentContent>(*view.snapshot);
    if (change == TrajectoryChange::create) {
      document.trajectories = document.trajectories.set(id, *newTrajectory);
    } else {
      document.trajectories = document.trajectories.erase(id);
    }
    applied = state->coordinator.CompleteWorkspaceEdit(
        std::move(document), target, view.revision, token);
  }
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&applied)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  committed(std::get<application::DocumentView>(applied));
  state->RememberFiles(token, target);
  auto pendingResult = state->coordinator.GetPendingTrajectoryFiles(token);
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&pendingResult)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  const auto& pending =
      std::get<application::PendingTrajectoryFiles>(pendingResult);
  application::PendingTrajectoryFiles remaining;
  for (const auto& [trajectoryId, content] : additions) {
    if (const auto it = pending.create.find(trajectoryId);
        it != pending.create.end()) {
      remaining.create.emplace(*it);
    }
  }
  if (!remaining.create.empty()) {
    remaining.remove = pending.remove;
  } else {
    for (const auto& [trajectoryId, path] : current.trajectories) {
      if (!target.trajectories.contains(trajectoryId)) {
        if (const auto it = pending.remove.find(trajectoryId);
            it != pending.remove.end()) {
          remaining.remove.emplace(*it);
        }
      }
    }
  }
  application::PendingTrajectoryFiles completed;
  std::string failures;
  const auto fileError = co_await execution.OnWorker([&] {
    for (const auto& [trajectoryId, path] : remaining.remove) {
      try {
        persistence::DeleteTrajectoryFileIfPresent(path);
        completed.remove.emplace(trajectoryId, path);
      } catch (const std::exception& error) {
        failures += "\n" + path.string() + ": " + error.what();
      }
    }
    if (!failures.empty()) {
      return;
    }
    for (const auto& [trajectoryId, path] : remaining.create) {
      try {
        RequireNewFile(path);
        if (!path.parent_path().empty()) {
          std::filesystem::create_directories(path.parent_path());
        }
        choreo::util::WriteFileAtomically(path, additions.at(trajectoryId),
                                          false);
        completed.create.emplace(trajectoryId, path);
      } catch (const std::exception& error) {
        failures += "\n" + path.string() + ": " + error.what();
      }
    }
  });
  const auto recorded =
      state->coordinator.CompleteTrajectoryFiles(completed, token);
  if (const auto* error =
          std::get_if<application::CoordinatorError>(&recorded)) {
    co_return WorkspaceError{WorkspaceErrorCode::invalid_operation,
                             error->message};
  }
  if (fileError || !failures.empty()) {
    co_return WorkspaceError{
        WorkspaceErrorCode::io_error,
        fileError ? ExceptionMessage(fileError) + failures : failures};
  }
  co_return std::get<application::DocumentView>(std::move(applied));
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
    state_->Drain(completion);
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
  persistence::ValidateDocumentFiles(files);
  Reload(session, state, persistence::ReadDocumentFiles(files));
}

namespace {

// Validate extensions, paths, trajectory UUIDs, and new-file targets, then
// create the parent directories needed for project files.
void PrepareCreateProjectFiles(
    const persistence::DocumentFiles& files,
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
}

}  // namespace

void CreateProjectFiles(const persistence::DocumentFiles& files,
                        const persistence::SerializedDocument& serialized) {
  PrepareCreateProjectFiles(files, serialized);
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
