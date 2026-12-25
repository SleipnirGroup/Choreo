// Copyright (c) Choreo contributors

#include "choreo/document/service_operations.hpp"

#include <atomic>
#include <cstdint>
#include <limits>
#include <utility>

#include "choreo/async/task_scope.hpp"

namespace choreo::document::application {
namespace {

std::atomic<std::uint64_t> nextOperationId{0};

std::string ErrorMessage(std::exception_ptr error) {
  try {
    std::rethrow_exception(error);
  } catch (const std::exception& exception) {
    return exception.what();
  } catch (...) {
    return "service operation failed with an unknown exception";
  }
}

}  // namespace

struct ServiceOperations::State {
  State(DocumentCoordinator& coordinator, SequentialExecutor& executor,
        ErrorHandler handler, std::size_t limit)
      : coordinator{coordinator},
        executor{executor},
        scope{executor, std::move(handler)},
        limit{limit} {
    if (limit == 0) {
      throw std::invalid_argument("service operation limit must be positive");
    }
  }

  void RequireContext() const {
    if (!executor.IsCurrent()) {
      throw std::logic_error("service operations require the executor context");
    }
  }

  void Publish(ServiceKind service, const std::string& id, ProjectToken token,
               ServiceStatusState status, std::string message) {
    const auto result = coordinator.PublishStatus(
        {service, id, status, std::nullopt, std::move(message)}, token);
    if (const auto* error = std::get_if<CoordinatorError>(&result)) {
      throw std::runtime_error(error->message);
    }
  }

  coro::task<void> Run(ServiceKind service, std::string id, ProjectToken token,
                       Work work) {
    struct ActiveGuard {
      State& state;
      ~ActiveGuard() { --state.active; }
    } guard{*this};
    ServiceStatusState terminal = ServiceStatusState::succeeded;
    std::string message = "operation completed";
    try {
      auto task = work(id);
      if (!task.handle()) {
        throw std::invalid_argument("service operation returned an empty task");
      }
      co_await std::move(task);
    } catch (const ServiceOperationCancelled& error) {
      terminal = ServiceStatusState::cancelled;
      message = error.what();
    } catch (...) {
      terminal = ServiceStatusState::failed;
      message = ErrorMessage(std::current_exception());
    }
    Publish(service, id, token, terminal, std::move(message));
  }

  DocumentCoordinator& coordinator;
  SequentialExecutor& executor;
  choreo::async::AsyncTaskScope scope;
  std::size_t limit;
  std::size_t active = 0;
  bool closed = false;
};

ServiceOperations::ServiceOperations(DocumentCoordinator& coordinator,
                                     SequentialExecutor& executor,
                                     ErrorHandler errorHandler,
                                     std::size_t maxActive)
    : state_{std::make_unique<State>(coordinator, executor,
                                     std::move(errorHandler), maxActive)} {}

ServiceOperations::~ServiceOperations() = default;

ServiceOperationAdmission ServiceOperations::Start(ServiceKind service,
                                                   ProjectToken token,
                                                   Work work) {
  state_->RequireContext();
  if (state_->closed) {
    return ServiceOperationAdmissionError{
        ServiceOperationAdmissionErrorCode::stopped, "service is stopped"};
  }
  if (state_->active >= state_->limit) {
    return ServiceOperationAdmissionError{
        ServiceOperationAdmissionErrorCode::overloaded,
        "too many service operations"};
  }
  if (!work) {
    return ServiceOperationAdmissionError{
        ServiceOperationAdmissionErrorCode::invalid_operation,
        "operation is empty"};
  }
  auto next = nextOperationId.load(std::memory_order_relaxed);
  do {
    if (next == std::numeric_limits<std::uint64_t>::max()) {
      return ServiceOperationAdmissionError{
          ServiceOperationAdmissionErrorCode::invalid_operation,
          "operation IDs are exhausted"};
    }
  } while (!nextOperationId.compare_exchange_weak(next, next + 1,
                                                  std::memory_order_relaxed));
  const auto id = "operation:" + std::to_string(next + 1);
  try {
    state_->Publish(service, id, token, ServiceStatusState::running,
                    "operation started");
  } catch (...) {
    return ServiceOperationAdmissionError{
        ServiceOperationAdmissionErrorCode::status_error,
        ErrorMessage(std::current_exception())};
  }
  ++state_->active;
  try {
    state_->scope.Start(state_->Run(service, id, token, std::move(work)));
  } catch (...) {
    --state_->active;
    auto error = std::current_exception();
    state_->Publish(service, id, token, ServiceStatusState::failed,
                    ErrorMessage(error));
    return ServiceOperationAdmissionError{
        ServiceOperationAdmissionErrorCode::invalid_operation,
        ErrorMessage(error)};
  }
  return AcceptedServiceOperation{id};
}

void ServiceOperations::Close() {
  state_->RequireContext();
  state_->closed = true;
  state_->scope.Close();
}

coro::task<void> ServiceOperations::Join() {
  state_->RequireContext();
  co_await state_->scope.Join();
}

}  // namespace choreo::document::application
