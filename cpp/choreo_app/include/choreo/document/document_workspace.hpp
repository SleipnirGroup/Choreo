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

class WorkspaceService {
 public:
  WorkspaceService(application::DocumentCoordinator& coordinator,
                   application::SequentialExecutor& executor,
                   filesystem::FilesystemQueue& filesystemQueue);
  ~WorkspaceService();

  WorkspaceService(const WorkspaceService&) = delete;
  WorkspaceService& operator=(const WorkspaceService&) = delete;

  coro::task<WorkspaceOperationResult<application::DocumentView>> OpenProject(
      persistence::DocumentFiles files);
  // Discover the variables file and adjacent trajectory files on the worker.
  coro::task<WorkspaceOperationResult<application::DocumentView>> OpenProject(
      std::filesystem::path project);
  coro::task<WorkspaceOperationResult<application::DocumentView>>
  ReplaceProject(persistence::DocumentFiles files);
  coro::task<WorkspaceOperationResult<application::DocumentView>> ReloadProject(
      persistence::DocumentFiles files);
  coro::task<WorkspaceOperationResult<std::monostate>> CloseProject(
      bool discardUnsaved = false);
  // Open a new unsaved project after the previous project is closed.
  WorkspaceOperationResult<application::DocumentView> CreateInMemoryProject(
      DocumentContent document);
  // Create and bind files for an unbound project without replacing files.
  coro::task<WorkspaceOperationResult<application::DocumentView>>
  SaveInMemoryProject(persistence::DocumentFiles files);
  coro::task<WorkspaceOperationResult<application::DocumentView>> CreateProject(
      persistence::DocumentFiles files,
      persistence::SerializedDocument serialized);
  // Structural changes return after the in-memory commit. Disk outcomes are
  // reported through workspace status events; edits remain frozen until the
  // initial file attempt finishes.
  coro::task<WorkspaceOperationResult<std::monostate>> CreateTrajectory(
      persistence::DocumentFiles files, std::string id,
      std::string serializedTrajectory);
  coro::task<WorkspaceOperationResult<std::monostate>> DeleteTrajectory(
      persistence::DocumentFiles files, std::string id);
  // Structural undo and redo have the same completion contract.
  coro::task<WorkspaceOperationResult<application::DocumentView>> Undo();
  coro::task<WorkspaceOperationResult<application::DocumentView>> Redo();
  WorkspaceOperationResult<std::monostate> Shutdown();
  // Call off the executor context after Shutdown, before destroying the
  // executor.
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

void Reload(session::DocumentStore& session,
            persistence::DocumentPersistence& state,
            const persistence::SerializedDocument& serialized);
void ReloadFiles(session::DocumentStore& session,
                 persistence::DocumentPersistence& state,
                 const persistence::DocumentFiles& files);

void CreateProjectFiles(const persistence::DocumentFiles& files,
                        const persistence::SerializedDocument& serialized);
void CreateTrajectoryFile(const persistence::DocumentFiles& files,
                          const std::string& id,
                          const std::string& serializedTrajectory);
void DeleteTrajectoryFile(const persistence::DocumentFiles& files,
                          const std::string& id);

}  // namespace choreo::document::workspace
