// Copyright (c) Choreo contributors

#pragma once

#include <span>

#include "choreo/document/project.hpp"
#include "choreo/document/trajectory.hpp"
#include "choreo/expression/evaluation/expression.hpp"

namespace choreo::document::codegen {

// The referenced snapshot and trajectory pointers must outlive the call.
struct EvaluatedDocument {
  const Project& project;
  std::span<const wpilib::expression::VariableInfo> variables;
  std::span<const Trajectory* const> trajectories;
};

}  // namespace choreo::document::codegen
