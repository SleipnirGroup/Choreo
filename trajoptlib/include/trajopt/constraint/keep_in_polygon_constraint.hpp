// Copyright (c) TrajoptLib contributors

#pragma once

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Keep-in polygon constraint.
///
/// Specifies that a point on the robot's frame must stay inside a convex
/// polygon on the field.
class TRAJOPT_DLLEXPORT KeepInPolygonConstraint {
 public:
  /// Constructs a KeepInPolygonConstraint.
  ///
  /// @param robot_point Robot point.
  /// @param field_points The polygon's vertices (must wind counterclockwise).
  explicit KeepInPolygonConstraint(const Eigen::Vector2d& robot_point,
                                   std::vector<Eigen::Vector2d> field_points)
      : m_robot_point{robot_point}, m_field_points{std::move(field_points)} {}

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
      slp::Problem<double>& problem, const slp::Pose2<double>& pose,
      [[maybe_unused]] const Eigen::Isometry2d& pose_guess,
      [[maybe_unused]] const std::optional<slp::Pose2<double>>& next_pose,
      [[maybe_unused]] const slp::RealVector<double>& linear_velocity,
      [[maybe_unused]] const slp::Real<double>& angular_velocity,
      [[maybe_unused]] const slp::RealVector<double>& linear_acceleration,
      [[maybe_unused]] const slp::Real<double>& angular_acceleration) {
    auto point = pose * m_robot_point;

    // The point must be to the left of each edge.
    //
    // The cross product a x b = |a|₂|b|₂sinθ for a and b vectors with the same
    // tail. If a x b > 0, b is to the left of a.
    //
    //   b
    //   ^
    //   |
    //   -----> a
    //
    // Let a be the edge start -> end and let b be the edge start -> point.
    for (size_t i = 0; i < m_field_points.size(); ++i) {
      const auto& start = m_field_points[i];
      const auto& end = m_field_points[(i + 1) % m_field_points.size()];

      problem.subject_to(slp::cross(end - start, point - start) > 0);
    }
  }

 private:
  Eigen::Vector2d m_robot_point;
  std::vector<Eigen::Vector2d> m_field_points;
};

}  // namespace trajopt
