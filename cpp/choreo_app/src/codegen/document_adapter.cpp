// Copyright (c) Choreo contributors

#include "document_adapter.hpp"

#include <stdexcept>
#include <vector>

namespace choreo::document::codegen::detail {

std::vector<const Trajectory*> CodegenTrajectories(const Document& document) {
  if (!document.evaluation.variablesValid || !document.evaluation.configValid) {
    throw std::invalid_argument(
        "variable code generation requires valid variables and config");
  }
  std::vector<const Trajectory*> trajectories;
  trajectories.reserve(document.trajectories.size());
  for (const auto& entry : document.trajectories) {
    trajectories.push_back(&entry.second);
  }
  return trajectories;
}

}  // namespace choreo::document::codegen::detail
