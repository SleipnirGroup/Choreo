// Copyright (c) Choreo contributors

#pragma once

#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <variant>

#include <coro/task.hpp>

#include "choreo/document/document_coordinator.hpp"
#include "choreo/document/document_persistence.hpp"
#include "choreo/document/document_store.hpp"
#include "choreo/document/filesystem_queue.hpp"

namespace choreo::document::workspace {

enum class WorkspaceErrorCode {
  invalid_operation,
  stale_revision,
  stale_project,
  unsaved_changes,
  io_error,
  project_transition_in_progress,
  workspace_stopped
};

struct WorkspaceError {
  WorkspaceErrorCode code;
  std::string message;
};

template <typename T>
using WorkspaceOperationResult = std::variant<T, WorkspaceError>;

// Methods run on the injected sequential executor unless stated otherwise.
// Accepted filesystem work can continue after its caller stops waiting.
class WorkspaceService {
 public:
  WorkspaceService(application::DocumentCoordinator& coordinator,
                   application::SequentialExecutor& executor,
                   filesystem::FilesystemQueue& filesystemQueue);
  ~WorkspaceService();

  WorkspaceService(const WorkspaceService&) = delete;
  WorkspaceService& operator=(const WorkspaceService&) = delete;

  // Open a closed workspace, validating the supplied map against discovered
  // adjacent trajectories before reading the files.
  coro::task<WorkspaceOperationResult<application::DocumentView>> OpenProject(
      persistence::DocumentFiles files);
  // Discover the variables file and adjacent trajectory files on the worker.
  coro::task<WorkspaceOperationResult<application::DocumentView>> OpenProject(
      std::filesystem::path project);
  // Drain accepted work, reject unsaved changes, and open the replacement.
  coro::task<WorkspaceOperationResult<application::DocumentView>>
  ReplaceProject(persistence::DocumentFiles files);
  // Replace the current project from the supplied files.
  coro::task<WorkspaceOperationResult<application::DocumentView>> ReloadProject(
      persistence::DocumentFiles files);
  // Drain accepted work and close; reject unsaved changes unless discarded.
  coro::task<WorkspaceOperationResult<std::monostate>> CloseProject(
      bool discardUnsaved = false);
  // Open a new unsaved project after the previous project is closed.
  WorkspaceOperationResult<application::DocumentView> CreateInMemoryProject(
      DocumentContent document);
  // Create files and set their paths for a captured snapshot without replacing
  // files; newer in-memory edits remain in the document.
  coro::task<WorkspaceOperationResult<application::DocumentView>>
  SaveInMemoryProject(persistence::DocumentFiles files);
  // Create the supplied project files exclusively and open the new project.
  coro::task<WorkspaceOperationResult<application::DocumentView>> CreateProject(
      persistence::DocumentFiles files,
      persistence::SerializedDocument serialized);
  // Add a trajectory whose JSON UUID matches id and contains no generated
  // data. Structural changes return after the in-memory commit. Disk outcomes
  // are reported through workspace status events; edits remain frozen until
  // the initial file attempt finishes.
  coro::task<WorkspaceOperationResult<std::monostate>> CreateTrajectory(
      persistence::DocumentFiles files, std::string id,
      std::string serializedTrajectory);
  // Remove the trajectory from the document and attempt its file deletion.
  coro::task<WorkspaceOperationResult<std::monostate>> DeleteTrajectory(
      persistence::DocumentFiles files, std::string id);
  // Structural undo and redo have the same completion contract.
  coro::task<WorkspaceOperationResult<application::DocumentView>> Undo();
  coro::task<WorkspaceOperationResult<application::DocumentView>> Redo();
  // Reject new workspace operations and enqueue a drain of accepted work.
  WorkspaceOperationResult<std::monostate> Shutdown();
  // Wait for that drain off the executor context, before destroying it.
  void WaitForWorkers();

 private:
  struct State;
  void RequireExecutorContext() const;
  using ProjectSource =
      std::variant<persistence::DocumentFiles, std::filesystem::path>;
  coro::task<WorkspaceOperationResult<application::DocumentView>>
  OpenProjectSource(ProjectSource source);
  enum class TrajectoryChange { create, remove, undo, redo };
  coro::task<WorkspaceOperationResult<application::DocumentView>> ChangeHistory(
      bool redo);
  coro::task<WorkspaceOperationResult<application::DocumentView>>
  RunTrajectoryChange(TrajectoryChange change,
                      persistence::DocumentFiles current,
                      persistence::DocumentFiles target, std::string id,
                      std::string serializedTrajectory,
                      std::shared_ptr<const Document> historyTarget,
                      application::ProjectToken token, std::uint64_t revision);
  std::shared_ptr<State> state_;
};

// Prepare a serialized document, replace saved baselines, and reload the store.
void Reload(session::DocumentStore& session,
            persistence::DocumentPersistence& state,
            const persistence::SerializedDocument& serialized);
// Read the supplied files and reload the store and saved baselines.
void ReloadFiles(session::DocumentStore& session,
                 persistence::DocumentPersistence& state,
                 const persistence::DocumentFiles& files);

// Validate and exclusively create all project files; remove files already
// created if a later creation fails, reporting any cleanup failures.
void CreateProjectFiles(const persistence::DocumentFiles& files,
                        const persistence::SerializedDocument& serialized);
// Validate and exclusively create a trajectory without generated data.
void CreateTrajectoryFile(const persistence::DocumentFiles& files,
                          const std::string& id,
                          const std::string& serializedTrajectory);
// Permanently delete the mapped regular file; missing files and symlinks fail.
void DeleteTrajectoryFile(const persistence::DocumentFiles& files,
                          const std::string& id);

}  // namespace choreo::document::workspace
