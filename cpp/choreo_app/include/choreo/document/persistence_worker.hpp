// Copyright (c) Choreo contributors

#pragma once

#include <exception>
#include <functional>
#include <memory>
#include <optional>

#include "choreo/document/document_persistence.hpp"

namespace choreo::document::persistence {

struct SaveRequest {
  std::shared_ptr<const Document> snapshot;
  DocumentFiles files;
  SaveSet saveSet;
};

struct SaveCompletion {
  SaveRequest request;
  std::optional<SerializedDocument> serialized;
  std::optional<SaveResult> result;
  std::exception_ptr error;
};

// A single FIFO writer. Completion runs on the writer thread and must post
// application-state updates to the executor context. Stop drains accepted work.
class PersistenceWorker {
 public:
  using Completion = std::function<void(SaveCompletion)>;

  PersistenceWorker();
  ~PersistenceWorker();
  PersistenceWorker(const PersistenceWorker&) = delete;
  PersistenceWorker& operator=(const PersistenceWorker&) = delete;

  void Submit(SaveRequest request, Completion completion);
  // Stop and destruction must not run on the worker or the application loop.
  void Stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace choreo::document::persistence
