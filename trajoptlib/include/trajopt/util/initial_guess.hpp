// Copyright (c) TrajoptLib contributors

#pragma once

#include <vector>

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
};

}  // namespace trajopt
