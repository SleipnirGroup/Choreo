// Copyright (c) TrajoptLib contributors

#pragma once

#include <stdint.h>

#include <utility>

#include <Eigen/Core>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// The side of the line to stay on.
enum class Side : uint8_t {
  /// Stay above the line.
  ABOVE,
  /// Stay below the line.
  BELOW,
  /// Stay on the line.
  ON,
};

/// Point-line region constraint.
///
/// Specifies that a point on the robot must be on one side of a line defined by
/// two points on the field
class TRAJOPT_DLLEXPORT PointLineRegionConstraint {
 public:
  /// Constructs a PointLineRegionConstraint.
  ///
  /// @param robot_point Robot point.
  /// @param field_line_start Field line start.
  /// @param field_line_end Field line end.
  /// @param side The side to constrain the robot to.
  explicit PointLineRegionConstraint(Eigen::Vector2d robot_point,
                                     Eigen::Vector2d field_line_start,
                                     Eigen::Vector2d field_line_end, Side side)
      : m_robot_point{std::move(robot_point)},
        m_field_line_start{std::move(field_line_start)},
        m_field_line_end{std::move(field_line_end)},
        m_side{side} {}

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

    // Determine which side of the start-end field line a point is on.
    //
    // The cross product a x b = |a|₂|b|₂sinθ for a and b vectors with the same
    // tail. If a x b > 0, b is to the left of a.
    //
    //   b
    //   ^
    //   |
    //   -----> a
    //
    //
    // If a x b < 0, b is to the right of a.
    //
    //   -----> a
    //   |
    //   v
    //   b
    //
    // Let a be the field line start -> end and let b be the point start ->
    // point.
    //
    //   cross > 0 means point is left of line (above)
    //   cross = 0 means point is on line
    //   cross < 0 means point is right of line (below)
    auto line = slp::RealVector<double>{m_field_line_end - m_field_line_start};
    auto start_to_point = point - slp::RealVector<double>{m_field_line_start};
    auto cross = slp::cross(line, start_to_point)[0];

    switch (m_side) {
      case Side::ABOVE:
        problem.subject_to(cross > 0);
        break;
      case Side::BELOW:
        problem.subject_to(cross < 0);
        break;
      case Side::ON:
        problem.subject_to(cross == 0);
        break;
    }
  }

 private:
  Eigen::Vector2d m_robot_point;
  Eigen::Vector2d m_field_line_start;
  Eigen::Vector2d m_field_line_end;
  Side m_side;
};

}  // namespace trajopt
