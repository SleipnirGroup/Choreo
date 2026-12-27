// Copyright (c) Choreo contributors

#pragma once

#include <concepts>

#include <wpi/math/trajectory/DifferentialSample.hpp>
#include <wpi/math/trajectory/HolonomicSample.hpp>

namespace choreo {

/// A WPILib sample supported by Choreo trajectories.
template <typename T>
concept TrajectorySample = std::same_as<T, wpi::math::HolonomicSample> ||
                           std::same_as<T, wpi::math::DifferentialSample>;

}  // namespace choreo
