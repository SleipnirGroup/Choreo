// Copyright (c) TrajoptLib contributors

#include "trajopt/util/cancellation.hpp"

#include <atomic>

#include <sleipnir/optimization/solver/control_flow.hpp>

namespace trajopt {

std::atomic<slp::ControlFlow>& get_cancellation_flag() {
  static std::atomic<slp::ControlFlow> flag{slp::ControlFlow::CONTINUE};
  return flag;
}

}  // namespace trajopt
