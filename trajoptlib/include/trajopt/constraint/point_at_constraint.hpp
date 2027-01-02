// Copyright (c) TrajoptLib contributors

#pragma once

#include <cassert>
#include <cmath>
#include <optional>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Point-at constraint.
///
/// Specifies a point on the field at which the robot should point.
class TRAJOPT_DLLEXPORT PointAtConstraint {
 public:
  /// Constructs a PointAtConstraint.
  ///
  /// @param field_point Field point.
  /// @param heading_tolerance The allowed robot heading tolerance (radians).
  /// @param flip Whether to point away from the field point.
  /// @pre heading_tolerance ≥ 0.
  explicit PointAtConstraint(const Eigen::Vector2d& field_point,
                             double heading_tolerance, bool flip = false)
      : m_field_point{field_point},
        m_heading_tolerance{heading_tolerance},
        m_flip{flip} {
    assert(m_heading_tolerance >= 0.0);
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
    //         field point
    //             /|
    //            / |
    //       ‖d‖ /  | p_y
    //          /   |
    //         /θ   |
    //  robot *-----*---> heading
    //          p_x
    //
    // p_x = ‖d‖cosθ
    auto d = m_field_point - pose.translation();
    auto p = pose.rotation().inverse() * d;
    if (!m_flip) {
      // Point toward. θ is within tolerance of 0 if p_x ≥ ‖d‖cos(tol).
      problem.subject_to(p[0] >= d.norm() * std::cos(m_heading_tolerance));
    } else {
      // Point away. θ is within tolerance of π if p_x ≤ −‖d‖cos(tol).
      problem.subject_to(p[0] <= -d.norm() * std::cos(m_heading_tolerance));
    }
  }

 private:
  Eigen::Vector2d m_field_point;
  double m_heading_tolerance;
  bool m_flip;
};

}  // namespace trajopt
