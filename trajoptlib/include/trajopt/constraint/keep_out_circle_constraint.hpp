// Copyright (c) TrajoptLib contributors

#pragma once

#include <cassert>

#include <Eigen/Core>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/bumper.hpp"
#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Keep-out circle constraint.
///
/// Specifies that the robot's bumper, treated as a filled rectangle, must stay
/// outside a circle on the field.
class TRAJOPT_DLLEXPORT KeepOutCircleConstraint {
 public:
  /// Constructs a KeepOutCircleConstraint.
  ///
  /// @param bumper The robot's bumper.
  /// @param center The circle's center.
  /// @param radius The circle's radius.
  /// @pre radius ≥ 0.
  explicit KeepOutCircleConstraint(const Bumper& bumper,
                                   const Eigen::Vector2d& center, double radius)
      : m_bumper{bumper}, m_center{center}, m_radius{radius} {
    assert(radius >= 0.0);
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
    // Circle's center in the robot's frame
    slp::RealVector<double> center =
        pose.rotation().inverse() *
        (slp::RealVector<double>{m_center} - pose.translation());

    // Signed distances from the rectangle's sides along each axis (negative
    // between the sides)
    auto dx = slp::max(-m_bumper.back - center[0], center[0] - m_bumper.front);
    auto dy = slp::max(-m_bumper.right - center[1], center[1] - m_bumper.left);

    // The circle's center must be outside the rectangle. The radius
    // constraint's gradient is zero inside the rectangle, so the solver needs
    // this constraint to find its way out.
    problem.subject_to(slp::max(dx, dy) >= 0.0);

    // The circle's center must be at least the radius from the rectangle
    auto outside_x = slp::max(dx, 0.0);
    auto outside_y = slp::max(dy, 0.0);
    problem.subject_to(outside_x * outside_x + outside_y * outside_y >=
                       m_radius * m_radius);
  }

 private:
  Bumper m_bumper;
  Eigen::Vector2d m_center;
  double m_radius;
};

}  // namespace trajopt
