// Copyright (c) Choreo contributors

#pragma once

#include <algorithm>
#include <tuple>
#include <vector>

#include "choreo/document/store.hpp"

namespace choreo::document::codegen::detail {

inline std::vector<const wpilib::expression::VariableInfo*> OrderedVariables(
    const Document& document) {
  std::vector<const wpilib::expression::VariableInfo*> result;
  result.reserve(document.evaluation.variables.size());
  for (const auto& variable : document.evaluation.variables) {
    result.push_back(&variable);
  }
  std::sort(result.begin(), result.end(),
            [](const auto* left, const auto* right) {
              return std::tie(left->definition.namespace_path,
                              left->definition.name, left->definition.id) <
                     std::tie(right->definition.namespace_path,
                              right->definition.name, right->definition.id);
            });
  return result;
}

inline std::vector<const Trajectory*> OrderedTrajectories(
    const Document& document) {
  std::vector<const Trajectory*> result;
  result.reserve(document.trajectories.size());
  for (const auto& entry : document.trajectories) {
    result.push_back(&entry.second);
  }
  std::sort(result.begin(), result.end(),
            [](const auto* left, const auto* right) {
              return std::tie(left->name, left->uuid) <
                     std::tie(right->name, right->uuid);
            });
  return result;
}

}  // namespace choreo::document::codegen::detail
