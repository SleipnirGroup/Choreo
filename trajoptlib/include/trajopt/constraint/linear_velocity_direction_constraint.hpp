// Copyright (c) TrajoptLib contributors

#pragma once

#include <cmath>

#include <Eigen/Core>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Linear velocity direction equality constraint.
class TRAJOPT_DLLEXPORT LinearVelocityDirectionConstraint {
 public:
  /// Constructs a LinearVelocityDirectionConstraint.
  ///
  /// @param angle The angle in radians.
  explicit LinearVelocityDirectionConstraint(double angle) : m_angle{angle} {}

  /// Applies this constraint to the given problem.
  ///
  /// @param problem The optimization problem.
  /// @param pose The robot's pose.
  /// @param linear_velocity The robot's linear velocity.
  /// @param angular_velocity The robot's angular velocity.
  /// @param linear_acceleration The robot's linear acceleration.
  /// @param angular_acceleration The robot's angular acceleration.
  void apply(
      [[maybe_unused]] slp::Problem<double>& problem,
      [[maybe_unused]] const slp::Pose2<double>& pose,
      const slp::RealVector<double>& linear_velocity,
      [[maybe_unused]] const slp::Real<double>& angular_velocity,
      [[maybe_unused]] const slp::RealVector<double>& linear_acceleration,
      [[maybe_unused]] const slp::Real<double>& angular_acceleration) {
    // <v_x, v_y> and <u_x, u_y> must be parallel
    //
    //   (v ⋅ u)/‖v‖ = 1
    //   v ⋅ u = ‖v‖
    //   (v ⋅ u)² = ‖v‖²
    auto dot = linear_velocity.dot(slp::RealVector<double>{
        Eigen::Vector2d{std::cos(m_angle), std::sin(m_angle)}});
    problem.subject_to(dot * dot == linear_velocity.squared_norm());
  }

 private:
  double m_angle;
};

}  // namespace trajopt
