// Copyright (c) TrajoptLib contributors

#pragma once

#include <array>

#include <Eigen/Core>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// A rectangular bumper in the robot's frame.
struct TRAJOPT_DLLEXPORT Bumper {
  /// Distance in meters from center to front bumper edge.
  double front;

  /// Distance in meters from center to left bumper edge.
  double left;

  /// Distance in meters from center to right bumper edge.
  double right;

  /// Distance in meters from center to back bumper edge.
  double back;

  /// Returns the bumper's corners in counterclockwise order.
  ///
  /// @return The bumper's corners in counterclockwise order.
  std::array<Eigen::Vector2d, 4> corners() const {
    return {Eigen::Vector2d{+front, +left}, Eigen::Vector2d{-back, +left},
            Eigen::Vector2d{-back, -right}, Eigen::Vector2d{+front, -right}};
  }
};

}  // namespace trajopt
