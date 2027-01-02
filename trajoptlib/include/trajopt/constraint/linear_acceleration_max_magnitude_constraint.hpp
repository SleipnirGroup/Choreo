// Copyright (c) TrajoptLib contributors

#pragma once

#include <cassert>
#include <optional>

#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Linear acceleration max magnitude inequality constraint.
class TRAJOPT_DLLEXPORT LinearAccelerationMaxMagnitudeConstraint {
 public:
  /// Constructs a LinearAccelerationMaxMagnitudeConstraint.
  ///
  /// @param max_magnitude The maximum linear acceleration magnitude.
  /// @pre max_magnitude ≥ 0.
  explicit LinearAccelerationMaxMagnitudeConstraint(double max_magnitude)
      : m_max_magnitude{max_magnitude} {
    assert(max_magnitude >= 0.0);
  }

  /// Applies this constraint to the given problem.
  ///
  /// @param problem The optimization problem.
  /// @param pose The robot's pose.
  /// @param pose_guess The initial guess for the robot's pose.
  /// @param next_pose The robot's pose at the next sample, or std::nullopt if
  ///     the constraint is only being applied at one sample.
  /// @param linear_velocity The robot's linear velocity.
  /// @param angular_velocity The robot's angular velocity.
  /// @param linear_acceleration The robot's linear acceleration.
  /// @param angular_acceleration The robot's angular acceleration.
  void apply(
      slp::Problem<double>& problem,
      [[maybe_unused]] const slp::Pose2<double>& pose,
      [[maybe_unused]] const Eigen::Isometry2d& pose_guess,
      [[maybe_unused]] const std::optional<slp::Pose2<double>>& next_pose,
      [[maybe_unused]] const slp::RealVector<double>& linear_velocity,
      [[maybe_unused]] const slp::Real<double>& angular_velocity,
      const slp::RealVector<double>& linear_acceleration,
      [[maybe_unused]] const slp::Real<double>& angular_acceleration) {
    if (m_max_magnitude == 0.0) {
      problem.subject_to(linear_acceleration[0] == 0.0);
      problem.subject_to(linear_acceleration[1] == 0.0);
    } else {
      problem.subject_to(linear_acceleration.squared_norm() <=
                         m_max_magnitude * m_max_magnitude);
    }
  }

 private:
  double m_max_magnitude;
};

}  // namespace trajopt
