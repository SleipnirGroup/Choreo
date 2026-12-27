// Copyright (c) TrajoptLib contributors

#pragma once

#include <cassert>
#include <cmath>
#include <utility>

#include <Eigen/Core>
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
  ///     Must be nonnegative.
  /// @param flip Whether to point away from the field point.
  explicit PointAtConstraint(Eigen::Vector2d field_point,
                             double heading_tolerance, bool flip = false)
      : m_field_point{std::move(field_point)},
        m_heading_tolerance{heading_tolerance},
        m_flip{flip} {
    assert(m_heading_tolerance >= 0.0);
  }

  /// Constructs a constraint using a robot-local direction in radians.
  ///
  /// @param field_point Field point.
  /// @param heading_tolerance Allowed angular deviation in radians.
  /// @param local_heading Robot-local direction in radians.
  /// @return The point-at constraint.
  static PointAtConstraint with_heading(Eigen::Vector2d field_point,
                                        double heading_tolerance,
                                        double local_heading) {
    PointAtConstraint result{std::move(field_point), heading_tolerance};
    result.m_heading_offset = local_heading;
    return result;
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
    // dx,dy = desired heading
    // ux,uy = unit vector of desired heading
    // hx,hy = heading
    // dot = dot product of ux,uy and hx,hy
    //
    // constrain dot to cos(1.0), which is colinear
    // and cos(theta_tolerance)
    auto dx = m_field_point.x() - pose.translation()[0];
    auto dy = m_field_point.y() - pose.translation()[1];
    const double offset_cos = std::cos(m_heading_offset);
    const double offset_sin = std::sin(m_heading_offset);
    auto heading_x =
        pose.rotation().cos() * offset_cos - pose.rotation().sin() * offset_sin;
    auto heading_y =
        pose.rotation().sin() * offset_cos + pose.rotation().cos() * offset_sin;
    auto dot = heading_x * dx + heading_y * dy;
    if (!m_flip) {
      // dot close to 1 * hypot (point toward)
      problem.subject_to(dot >=
                         std::cos(m_heading_tolerance) * slp::hypot(dx, dy));
    } else {
      // dot close to -1 * hypot (point away)
      problem.subject_to(dot <=
                         -std::cos(m_heading_tolerance) * slp::hypot(dx, dy));
    }
  }

 private:
  Eigen::Vector2d m_field_point;
  double m_heading_tolerance;
  bool m_flip;
  double m_heading_offset = 0.0;
};

}  // namespace trajopt
