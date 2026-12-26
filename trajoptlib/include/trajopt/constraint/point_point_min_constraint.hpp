// Copyright (c) TrajoptLib contributors

#pragma once

#include <cassert>
#include <utility>

#include <Eigen/Core>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Point-point minimum constraint.
///
/// Specifies the required minimum distance between a point on the robot's frame
/// and a point on the field.
class TRAJOPT_DLLEXPORT PointPointMinConstraint {
 public:
  /// Constructs a PointPointMinConstraint.
  ///
  /// @param robot_point Robot point.
  /// @param field_point Field point.
  /// @param min_distance Minimum distance between robot line and field point.
  ///     Must be nonnegative.
  explicit PointPointMinConstraint(Eigen::Vector2d robot_point,
                                   Eigen::Vector2d field_point,
                                   double min_distance)
      : m_robot_point{std::move(robot_point)},
        m_field_point{std::move(field_point)},
        m_min_distance{min_distance} {
    assert(min_distance >= 0.0);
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
    auto bumper_corner =
        pose.translation() +
        pose.rotation() * slp::RealVector<double>{m_robot_point};
    auto dx = m_field_point.x() - bumper_corner[0];
    auto dy = m_field_point.y() - bumper_corner[1];
    problem.subject_to(dx * dx + dy * dy >= m_min_distance * m_min_distance);
  }

 private:
  Eigen::Vector2d m_robot_point;
  Eigen::Vector2d m_field_point;
  double m_min_distance;
};

}  // namespace trajopt
