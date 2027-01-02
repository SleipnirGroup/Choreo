// Copyright (c) TrajoptLib contributors

#pragma once

#include <optional>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Keep-in lane constraint.
///
/// Specifies that the robot's center must stay between two lines on the field.
class TRAJOPT_DLLEXPORT KeepInLaneConstraint {
 public:
  /// Constructs a KeepInLaneConstraint.
  ///
  /// @param center_line_start Start point of the center line.
  /// @param center_line_end End point of the center line.
  /// @param tolerance Distance from center line to lane edge. Passing zero
  ///     creates a line constraint.
  KeepInLaneConstraint(const Eigen::Vector2d& center_line_start,
                       const Eigen::Vector2d& center_line_end, double tolerance)
      : m_center_line_start{center_line_start},
        m_center_line_direction{
            (center_line_end - center_line_start).normalized()},
        m_tolerance{tolerance} {}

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
    // Signed distance from center line to robot (positive left of the line)
    auto distance = slp::cross(m_center_line_direction,
                               pose.translation() - m_center_line_start)[0];

    if (m_tolerance == 0.0) {
      problem.subject_to(distance == 0);
    } else {
      problem.subject_to(slp::bounds(-m_tolerance, distance, m_tolerance));
    }
  }

 private:
  Eigen::Vector2d m_center_line_start;
  Eigen::Vector2d m_center_line_direction;
  double m_tolerance;
};

}  // namespace trajopt
