// Copyright (c) TrajoptLib contributors

#pragma once

#include <cmath>
#include <optional>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Linear velocity direction constraint.
class TRAJOPT_DLLEXPORT LinearVelocityDirectionConstraint {
 public:
  /// Constructs a LinearVelocityDirectionConstraint.
  ///
  /// @param angle The angle in radians.
  explicit LinearVelocityDirectionConstraint(double angle)
      : m_direction{std::cos(angle), std::sin(angle)} {}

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
      [[maybe_unused]] slp::Problem<double>& problem,
      [[maybe_unused]] const slp::Pose2<double>& pose,
      [[maybe_unused]] const Eigen::Isometry2d& pose_guess,
      [[maybe_unused]] const std::optional<slp::Pose2<double>>& next_pose,
      const slp::RealVector<double>& linear_velocity,
      [[maybe_unused]] const slp::Real<double>& angular_velocity,
      [[maybe_unused]] const slp::RealVector<double>& linear_acceleration,
      [[maybe_unused]] const slp::Real<double>& angular_acceleration) {
    // <v_x, v_y> and <u_x, u_y> must be parallel
    //
    //   v × u = 0
    problem.subject_to(slp::cross(linear_velocity, m_direction) == 0);

    // <v_x, v_y> and <u_x, u_y> must point in the same direction
    //
    //   v ⋅ u ≥ 0
    problem.subject_to(linear_velocity.dot(m_direction) >= 0);
  }

 private:
  Eigen::Vector2d m_direction;
};

}  // namespace trajopt
