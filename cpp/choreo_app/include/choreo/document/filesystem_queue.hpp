// Copyright (c) Choreo contributors

#pragma once

#include <exception>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>

#include "choreo/document/sequential_executor.hpp"

namespace choreo::document::application {
class ProjectToken;
}

namespace choreo::document::filesystem {

class LogicalFileActors;
struct LogicalFile;

class FilesystemQueueFull : public std::runtime_error {
 public:
  FilesystemQueueFull() : std::runtime_error("filesystem admission is full") {}
};

enum class OperationPurpose {
  general,
  initial_project_save,
  trajectory_change,
  history_transition,
  project_transition
};

// Admission and completions run on the executor context: the event-loop
// thread in the application runtime. Independent file work can overlap;
// queued workspace operations provide lifecycle and structural barriers.
class FilesystemQueue {
 public:
  using Work = std::function<void()>;
  using Completion = std::function<void(std::exception_ptr)>;
  using FileCompletion = std::function<void(std::function<void()>)>;

  explicit FilesystemQueue(application::SequentialExecutor& executor);
  ~FilesystemQueue();
  FilesystemQueue(const FilesystemQueue&) = delete;
  FilesystemQueue& operator=(const FilesystemQueue&) = delete;

  // Workspace operations start in admission order. Structural operations wait
  // for earlier work on affected trajectories; other purposes wait for all
  // earlier file work. The callback may run a phase or retain the operation.
  // Structural intents and independent file work share a 1024-work limit;
  // project transitions and internal barriers do not consume admission.
  void Enqueue(std::function<void()> start,
               OperationPurpose purpose = OperationPurpose::general,
               std::set<std::string> affectedTrajectories = {});
  // File work runs independently of structural intents that do not affect
  // its identity. Lifecycle barriers retain their position relative to files.
  // Each start must invoke its supplied completion exactly once.
  void EnqueueFileWork(LogicalFile file,
                       std::function<void(FileCompletion)> start);
  // Register one internal retry for the next available admission slot.
  void WhenAdmissionAvailable(std::function<void()> retry);
  // Start one worker phase from an operation's start or completion callback.
  // A completion may start another phase before the queue advances.
  void RunPhase(Work work, Completion completion);
  // Retain the owner and current operation across executor callbacks that do
  // not start a worker phase. Release it from the operation when finished.
  void RetainOperation(std::shared_ptr<void> owner);
  void ReleaseOperation(const std::shared_ptr<void>& owner);
  // Only the retained owner can resume its operation on the executor.
  void ContinueOperation(const std::shared_ptr<void>& owner,
                         std::function<void()> callback);
  // Deliver an operation result after its final phase and before the next
  // queued operation starts.
  void AfterOperation(std::function<void()> callback);
  bool Busy() const;
  bool HasWaitingNonTransitionWork() const;
  bool HasPendingWork() const noexcept;
  bool ProjectTransitionInProgress() const;
  void BeginProjectTransition();
  void EndProjectTransition();
  void AfterProjectTransition(std::function<void()> callback);
  bool PreservesTrajectorySet() const;
  bool FreezesChanges() const;
  bool InOperationCallback() const;
  OperationPurpose CurrentPurpose() const;
  LogicalFileActors& FileActors();
  void RetireProjectActors(application::ProjectToken token);

  // Shutdown rejects new operations; accepted work continues to completion.
  void Shutdown();
  // Join only after the queue is idle, off the executor context.
  void WaitForWorker();

 private:
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace choreo::document::filesystem
