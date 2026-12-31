// Copyright (c) TrajoptLib contributors

#pragma once

#include <cstddef>
#include <vector>

#include <Eigen/Geometry>

namespace trajopt {

/// The pose of each sample in an initial guess.
struct InitialGuess {
  /// The x positions in meters.
  std::vector<double> x;

  /// The y positions in meters.
  std::vector<double> y;

  /// The headings in radians, unwrapped so each one is within π of the previous
  /// one.
  std::vector<double> heading;

  /// Returns the pose at the given sample.
  ///
  /// @param index The sample index.
  /// @return The pose at the given sample.
  Eigen::Isometry2d pose(size_t index) const {
    return Eigen::Translation2d{x[index], y[index]} *
           Eigen::Rotation2Dd{heading[index]};
  }
};

}  // namespace trajopt
