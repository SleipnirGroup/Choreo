// Copyright (c) TrajoptLib contributors

#pragma once

#include <cassert>
#include <cmath>
#include <numbers>

#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Constrains the robot heading to an angular tolerance around a target.
class TRAJOPT_DLLEXPORT HeadingAngleConstraint {
 public:
  /// Constructs a heading angle constraint.
  ///
  /// @param heading Target heading in radians.
  /// @param tolerance Allowed angular deviation in radians, nonnegative.
  explicit HeadingAngleConstraint(double heading, double tolerance)
      : m_heading{heading}, m_tolerance{tolerance} {
    assert(tolerance >= 0.0);
  }

  /// Applies this constraint to the given problem.
  ///
  /// @param problem The optimization problem.
  /// @param pose The robot's pose.
  /// @param linear_velocity The robot's linear velocity.
  /// @param angular_velocity The robot's angular velocity.
  /// @param linear_acceleration The robot's linear acceleration.
  /// @param angular_acceleration The robot's angular acceleration.
  void apply(
      slp::Problem<double>& problem, const slp::Pose2<double>& pose,
      [[maybe_unused]] const slp::RealVector<double>& linear_velocity,
      [[maybe_unused]] const slp::Real<double>& angular_velocity,
      [[maybe_unused]] const slp::RealVector<double>& linear_acceleration,
      [[maybe_unused]] const slp::Real<double>& angular_acceleration) {
    if (m_tolerance >= std::numbers::pi) {
      return;
    }
    const double target_cos = std::cos(m_heading);
    const double target_sin = std::sin(m_heading);
    if (m_tolerance == 0.0) {
      problem.subject_to(pose.rotation().sin() * target_cos -
                             pose.rotation().cos() * target_sin ==
                         0.0);
      problem.subject_to(pose.rotation().cos() * target_cos +
                             pose.rotation().sin() * target_sin >=
                         0.0);
    } else {
      problem.subject_to(pose.rotation().cos() * target_cos +
                             pose.rotation().sin() * target_sin >=
                         std::cos(m_tolerance));
    }
  }

 private:
  double m_heading;
  double m_tolerance;
};

}  // namespace trajopt
