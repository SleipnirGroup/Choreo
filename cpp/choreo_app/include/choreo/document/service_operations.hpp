// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <variant>

#include <coro/task.hpp>

#include "choreo/document/document_coordinator.hpp"

namespace choreo::document::application {

class ServiceOperationCancelled : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct AcceptedServiceOperation {
  std::string id;
};

enum class ServiceOperationAdmissionErrorCode {
  stopped,
  overloaded,
  invalid_operation,
  status_error
};

struct ServiceOperationAdmissionError {
  ServiceOperationAdmissionErrorCode code;
  std::string message;
};

using ServiceOperationAdmission =
    std::variant<AcceptedServiceOperation, ServiceOperationAdmissionError>;

// All methods run on the coordinator's executor. Accepted tasks belong to
// this service, not to the caller; Close and Join must precede destruction.
// Work receives its ID before execution and may publish progress through the
// coordinator using that ID and the captured project token. The "operation:"
// status ID prefix is reserved for this service.
class ServiceOperations {
 public:
  using ErrorHandler = std::function<void(std::exception_ptr)>;
  using Work = std::function<coro::task<void>(std::string operationId)>;

  ServiceOperations(DocumentCoordinator& coordinator,
                    SequentialExecutor& executor, ErrorHandler errorHandler,
                    std::size_t maxActive = 64);
  ~ServiceOperations();

  ServiceOperations(const ServiceOperations&) = delete;
  ServiceOperations& operator=(const ServiceOperations&) = delete;

  ServiceOperationAdmission Start(ServiceKind service, ProjectToken token,
                                  Work work);
  void Close();
  coro::task<void> Join();

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace choreo::document::application
