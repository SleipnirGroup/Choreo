// Copyright (c) TrajoptLib contributors

#pragma once

#include <cassert>
#include <optional>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Keep-in ellipse constraint.
///
/// Specifies that a point on the robot's frame must stay inside an ellipse on
/// the field.
class TRAJOPT_DLLEXPORT KeepInEllipseConstraint {
 public:
  /// Constructs a KeepInEllipseConstraint.
  ///
  /// @param robot_point Robot point.
  /// @param center The ellipse's center pose. Its semi-axes are along the
  ///     pose's x and y axes.
  /// @param radii The ellipse's semi-axis lengths along those axes.
  /// @pre Both radii are positive.
  explicit KeepInEllipseConstraint(const Eigen::Vector2d& robot_point,
                                   const Eigen::Isometry2d& center,
                                   const Eigen::Vector2d& radii)
      : m_robot_point{robot_point}, m_center{center}, m_radii{radii} {
    assert(radii.x() > 0.0 && radii.y() > 0.0);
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
      slp::Problem<double>& problem, const slp::Pose2<double>& pose,
      [[maybe_unused]] const Eigen::Isometry2d& pose_guess,
      [[maybe_unused]] const std::optional<slp::Pose2<double>>& next_pose,
      [[maybe_unused]] const slp::RealVector<double>& linear_velocity,
      [[maybe_unused]] const slp::Real<double>& angular_velocity,
      [[maybe_unused]] const slp::RealVector<double>& linear_acceleration,
      [[maybe_unused]] const slp::Real<double>& angular_acceleration) {
    auto point = pose * m_robot_point;

    // A circle looks the same from any angle, so the point doesn't need to be
    // rotated into its frame
    if (m_radii.x() == m_radii.y()) {
      problem.subject_to((point - m_center.translation()).squared_norm() <=
                         m_radii.x() * m_radii.x());
      return;
    }

    // Let (x, y) be the point in the ellipse's frame and let a and b be the
    // semi-axis lengths. The point is inside the ellipse if
    //
    //   (x/a)² + (y/b)² ≤ 1
    //
    // Multiply by ab to match the circle constraint scaling.
    //
    //   b/a x² + a/b y² ≤ ab
    auto p = m_center.inverse() * point;
    const auto& x = p[0];
    const auto& y = p[1];
    const double a = m_radii.x();
    const double b = m_radii.y();
    problem.subject_to(b / a * x * x + a / b * y * y <= a * b);
  }

 private:
  Eigen::Vector2d m_robot_point;
  Eigen::Isometry2d m_center;
  Eigen::Vector2d m_radii;
};

}  // namespace trajopt
