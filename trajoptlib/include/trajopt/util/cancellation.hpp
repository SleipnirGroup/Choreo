// Copyright (c) TrajoptLib contributors

#pragma once

#include <atomic>

#include <sleipnir/optimization/solver/control_flow.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

TRAJOPT_DLLEXPORT std::atomic<slp::ControlFlow>& get_cancellation_flag();

}  // namespace trajopt
