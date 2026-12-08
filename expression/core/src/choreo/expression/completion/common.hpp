// Copyright (c) Choreo contributors

#pragma once

#include <algorithm>

#include <choreo/expression/completion/completion.hpp>

namespace choreo::expression::completion::detail {

/// Remove zero exponents so equivalent dimension maps compare equally.
///
/// @param dimension Dimension map to normalize in place.
inline void normalize(Dimension& dimension) {
  std::erase_if(dimension, [](const auto& entry) { return entry.second == 0; });
}

/// @param function Function whose parameter metadata is inspected.
/// @return Whether every parameter has a name.
inline bool has_parameter_names(const Function& function) {
  return function.parameter_names.size() == function.parameter_types.size();
}

}  // namespace choreo::expression::completion::detail
