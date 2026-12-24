// Copyright (c) Choreo contributors

#pragma once

#include <exception>
#include <functional>
#include <memory>

namespace choreo::document::application {
class SequentialExecutor;
}

namespace choreo::document::filesystem {

enum class OperationPurpose {
  general,
  initial_project_save,
  trajectory_change,
  history_transition
};

// Operations and their completions run sequentially on the executor context:
// the event-loop thread in the application runtime.
// The worker does not start the next operation until its completion returns.
class FilesystemQueue {
 public:
  using Work = std::function<void()>;
  using Completion = std::function<void(std::exception_ptr)>;

  explicit FilesystemQueue(application::SequentialExecutor& executor);
  ~FilesystemQueue();
  FilesystemQueue(const FilesystemQueue&) = delete;
  FilesystemQueue& operator=(const FilesystemQueue&) = delete;

  // The start callback runs on the executor context once earlier operations
  // have finished. It may call RunPhase; otherwise the operation is complete.
  void Enqueue(std::function<void()> start,
               OperationPurpose purpose = OperationPurpose::general);
  // Start one worker phase from an operation's start or completion callback.
  // A completion may start another phase before the queue advances.
  void RunPhase(Work work, Completion completion);
  // Run an already-posted callback in the executor context before its phase
  // completes.
  void InvokeOnExecutor(std::function<void()> callback);
  // Deliver an operation result after its final phase and before the next
  // queued operation starts.
  void AfterOperation(std::function<void()> callback);
  bool Busy() const;
  bool HasPendingWork() const noexcept;
  bool PreservesTrajectorySet() const;
  bool FreezesChanges() const;
  bool InOperationCallback() const;
  OperationPurpose CurrentPurpose() const;
  void SetFinishedCallback(std::function<void()> callback);

  // Shutdown rejects new operations; accepted work continues to completion.
  void Shutdown();
  // Join only after the queue is idle, off the executor context.
  void WaitForWorker();

 private:
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace choreo::document::filesystem
