// Copyright (c) TrajoptLib contributors

#pragma once

#include <sleipnir/autodiff/real.hpp>

#include "trajopt/geometry/translation2.hpp"

namespace trajopt::detail {

/// Returns the squared distance from a point to a line segment.
///
/// https://www.desmos.com/calculator/cqmc1tjtsv
///
/// @param line_start The start of the line segment.
/// @param line_end The end of the line segment.
/// @param point The point.
/// @return The squared distance from the point to the line segment.
template <typename T, typename U>
slp::Real<double> line_point_squared_distance(const Translation2<T>& line_start,
                                              const Translation2<T>& line_end,
                                              const Translation2<U>& point) {
  auto lerp = [](const auto& a, const auto& b, const auto& t) {
    return a + (b - a) * t;
  };

  auto line = line_end - line_start;
  auto start_to_point = point - line_start;

  // Interpolation parameter of the closest point on the line segment
  auto t = slp::clamp(start_to_point.dot(line) / line.squared_norm(), 0.0, 1.0);

  auto closest_point = lerp(line_start, line_end, t);
  return (closest_point - point).squared_norm();
}

}  // namespace trajopt::detail
