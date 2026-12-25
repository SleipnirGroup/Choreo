// Copyright (c) Choreo contributors

#pragma once

#include <exception>
#include <functional>
#include <memory>

#include "choreo/document/sequential_executor.hpp"

namespace choreo::document::filesystem {

enum class OperationPurpose {
  general,               // Ordinary file work, including autosaves.
  initial_project_save,  // First save of an in-memory project.
  trajectory_change,     // Creation or deletion of a trajectory.
  history_transition,    // Undo or redo involving trajectory files.
  project_transition     // Open, create, replace, reload, or close.
};

// Operations and completions run on the executor context. Blocking phases
// run on one worker; an operation retains its place across all phases.
// Except for HasPendingWork() and WaitForWorker(), methods require that
// context.
class FilesystemQueue {
 public:
  using Work = std::function<void()>;
  using Completion = std::function<void(std::exception_ptr)>;

  explicit FilesystemQueue(application::SequentialExecutor& executor);
  ~FilesystemQueue();
  FilesystemQueue(const FilesystemQueue&) = delete;
  FilesystemQueue& operator=(const FilesystemQueue&) = delete;

  // Enqueue and, if idle, start an operation. Reject empty work or shutdown.
  // Operations start in admission order and finish before the next starts.
  void Enqueue(std::function<void()> start,
               OperationPurpose purpose = OperationPurpose::general);
  // Start one worker phase from an operation's start or completion callback.
  // The completion receives any worker exception on the executor and may start
  // another phase before the queue advances.
  void RunPhase(Work work, Completion completion);
  // Retain the owner and current operation until ReleaseOperation is called
  // from an operation callback that has not started another worker phase.
  void RetainOperation(std::shared_ptr<void> owner);
  void ReleaseOperation(const std::shared_ptr<void>& owner);
  // Deliver an operation result after its final phase and before the next
  // queued operation starts.
  void AfterOperation(std::function<void()> callback);
  // Include active work, waiting work, and an active project transition.
  bool Busy() const;
  // Inspect waiting operations only, excluding project-transition operations.
  bool HasWaitingNonTransitionWork() const;
  // Return the atomic busy snapshot; callable from outside the executor.
  bool HasPendingWork() const noexcept;
  // Read or change the project-transition flag. Beginning an existing
  // transition or ending an inactive one throws.
  bool ProjectTransitionInProgress() const;
  void BeginProjectTransition();
  void EndProjectTransition();
  // Run immediately when no transition is active; otherwise run when it ends.
  void AfterProjectTransition(std::function<void()> callback);
  // Report whether a transition or any active/queued non-general operation
  // prevents changes to the trajectory set.
  bool PreservesTrajectorySet() const;
  // Report whether a transition or active/queued trajectory, history, or
  // project transition freezes document changes.
  bool FreezesChanges() const;
  // Identify whether an operation callback is running and its purpose;
  // CurrentPurpose returns general outside a callback.
  bool InOperationCallback() const;
  OperationPurpose CurrentPurpose() const;
  // Shutdown rejects new operations; accepted work continues to completion.
  void Shutdown();
  // Join only after the queue is idle, off the executor context.
  void WaitForWorker();

 private:
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace choreo::document::filesystem
