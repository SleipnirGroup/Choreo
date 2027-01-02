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

#include "trajopt/constraint/detail/keep_bumper_outside_shape.hpp"
#include "trajopt/util/bumper.hpp"
#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Keep-out ellipse constraint.
///
/// Specifies that the robot's bumper, treated as a filled rectangle, must stay
/// outside an ellipse on the field.
class TRAJOPT_DLLEXPORT KeepOutEllipseConstraint {
 public:
  /// Constructs a KeepOutEllipseConstraint.
  ///
  /// @param bumper The robot's bumper.
  /// @param center The ellipse's center pose. Its semi-axes are along the
  ///     pose's x and y axes.
  /// @param radii The ellipse's semi-axis lengths along those axes.
  /// @pre Both radii are positive.
  explicit KeepOutEllipseConstraint(const Bumper& bumper,
                                    const Eigen::Isometry2d& center,
                                    const Eigen::Vector2d& radii)
      : m_bumper{bumper}, m_center{center}, m_radii{radii} {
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
      const Eigen::Isometry2d& pose_guess,
      const std::optional<slp::Pose2<double>>& next_pose,
      [[maybe_unused]] const slp::RealVector<double>& linear_velocity,
      [[maybe_unused]] const slp::Real<double>& angular_velocity,
      [[maybe_unused]] const slp::RealVector<double>& linear_acceleration,
      [[maybe_unused]] const slp::Real<double>& angular_acceleration) {
    // A circle extends the same distance in every direction
    if (m_radii.x() == m_radii.y()) {
      detail::keep_bumper_outside_shape(
          problem, m_bumper, pose, pose_guess, next_pose,
          m_center.translation(), [&](const auto&) { return m_radii.x(); });
      return;
    }

    // The ellipse is the unit circle scaled by the radii, then rotated by R, so
    // each point u on the unit circle maps to an edge point c + R diag(radii)
    // u. The farthest edge point from c along n is at a distance of
    //
    //   maxᵤ n·(R diag(radii) u)
    //   = maxᵤ (diag(radii) Rᵀn)·u
    //   = |diag(radii) Rᵀn|₂
    detail::keep_bumper_outside_shape(
        problem, m_bumper, pose, pose_guess, next_pose, m_center.translation(),
        [&](const auto& n) {
          return (m_radii.asDiagonal() * m_center.linear().transpose() * n)
              .norm();
        });
  }

 private:
  Bumper m_bumper;
  Eigen::Isometry2d m_center;
  Eigen::Vector2d m_radii;
};

}  // namespace trajopt
