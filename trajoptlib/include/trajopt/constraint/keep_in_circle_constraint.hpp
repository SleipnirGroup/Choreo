// Copyright (c) TrajoptLib contributors

#pragma once

#include <cassert>

#include <Eigen/Core>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Keep-in circle constraint.
///
/// Specifies that a point on the robot's frame must stay inside a circle on the
/// field.
class TRAJOPT_DLLEXPORT KeepInCircleConstraint {
 public:
  /// Constructs a KeepInCircleConstraint.
  ///
  /// @param robot_point Robot point.
  /// @param center The circle's center.
  /// @param radius The circle's radius.
  /// @pre radius ≥ 0.
  explicit KeepInCircleConstraint(const Eigen::Vector2d& robot_point,
                                  const Eigen::Vector2d& center, double radius)
      : m_robot_point{robot_point}, m_center{center}, m_radius{radius} {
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
    auto point = pose.translation() +
                 pose.rotation() * slp::RealVector<double>{m_robot_point};
    auto dx = m_center.x() - point[0];
    auto dy = m_center.y() - point[1];
    problem.subject_to(dx * dx + dy * dy <= m_radius * m_radius);
  }

 private:
  Eigen::Vector2d m_robot_point;
  Eigen::Vector2d m_center;
  double m_radius;
};

}  // namespace trajopt
