// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <variant>

#include "choreo/document/document_coordinator.hpp"
#include "choreo/document/document_persistence.hpp"
#include "choreo/document/document_store.hpp"
#include "choreo/document/filesystem_queue.hpp"

namespace choreo::document::workspace {

struct PreparedProjectReload {
  const session::DocumentStore* owner;
  std::uint64_t revision;
  persistence::SerializedDocument serialized;
  persistence::DocumentFiles files;
};

enum class WorkspaceErrorCode {
  invalid_operation,
  stale_revision,
  stale_project,
  unsaved_changes,
  io_error,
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
  using ViewResult =
      std::function<void(WorkspaceOperationResult<application::DocumentView>)>;
  using CompletionResult =
      std::function<void(WorkspaceOperationResult<std::monostate>)>;

  WorkspaceService(application::DocumentCoordinator& coordinator,
                   application::SequentialExecutor& executor,
                   filesystem::FilesystemQueue& filesystemQueue);
  ~WorkspaceService();

  WorkspaceService(const WorkspaceService&) = delete;
  WorkspaceService& operator=(const WorkspaceService&) = delete;

  void OpenProject(const persistence::DocumentFiles& files, ViewResult result);
  // Discover the variables file and adjacent trajectory files on the worker.
  void OpenProject(const std::filesystem::path& project, ViewResult result);
  void ReplaceProject(const persistence::DocumentFiles& files,
                      ViewResult result);
  void ReloadProject(const persistence::DocumentFiles& files,
                     ViewResult result);
  void CloseProject(CompletionResult result, bool discardUnsaved = false);
  // Open a new unsaved project after the previous project is closed.
  void CreateInMemoryProject(DocumentContent document, ViewResult result);
  // Create and bind files for an unbound project without replacing files.
  void SaveInMemoryProject(const persistence::DocumentFiles& files,
                           ViewResult result);
  void CreateProject(const persistence::DocumentFiles& files,
                     const persistence::SerializedDocument& serialized,
                     ViewResult result);
  void CreateTrajectory(const persistence::DocumentFiles& files,
                        const std::string& id,
                        const std::string& serializedTrajectory,
                        CompletionResult result);
  void DeleteTrajectory(const persistence::DocumentFiles& files,
                        const std::string& id, CompletionResult result);
  void Undo(ViewResult result);
  void Redo(ViewResult result);
  WorkspaceOperationResult<std::monostate> Shutdown();
  // Call off the executor context after Shutdown, before destroying the
  // executor.
  void WaitForWorkers();

 private:
  struct State;
  void RequireExecutorContext() const;
  using ProjectSource =
      std::variant<persistence::DocumentFiles, std::filesystem::path>;
  void OpenProjectSource(ProjectSource source, ViewResult result);
  void StartReadOperation(ProjectSource source, application::ProjectToken token,
                          std::uint64_t revision, bool replacing,
                          ViewResult result);
  enum class TrajectoryChange { create, remove, undo, redo };
  void ChangeHistory(bool redo, ViewResult result);
  void RunTrajectoryChange(TrajectoryChange change,
                           persistence::DocumentFiles current,
                           persistence::DocumentFiles target, std::string id,
                           std::string serializedTrajectory,
                           std::shared_ptr<const Document> historyTarget,
                           application::ProjectToken token,
                           std::uint64_t revision, ViewResult result);

  std::shared_ptr<State> state_;
};

void Reload(session::DocumentStore& session,
            persistence::DocumentPersistence& state,
            const persistence::SerializedDocument& serialized);
void ReloadFiles(session::DocumentStore& session,
                 persistence::DocumentPersistence& state,
                 const persistence::DocumentFiles& files);

PreparedProjectReload PrepareProjectReload(
    const session::DocumentStore& session,
    const persistence::DocumentFiles& files);
void ApplyProjectReload(session::DocumentStore& session,
                        persistence::DocumentPersistence& state,
                        const PreparedProjectReload& prepared);

void CreateProjectFiles(const persistence::DocumentFiles& files,
                        const persistence::SerializedDocument& serialized);
void CreateTrajectoryFile(const persistence::DocumentFiles& files,
                          const std::string& id,
                          const std::string& serializedTrajectory);
void DeleteTrajectoryFile(const persistence::DocumentFiles& files,
                          const std::string& id);

}  // namespace choreo::document::workspace
