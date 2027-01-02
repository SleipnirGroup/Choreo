// Copyright (c) TrajoptLib contributors

#pragma once

#include <algorithm>
#include <cassert>
#include <limits>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/autodiff/unit_vector.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/constraint/detail/keep_bumper_outside_shape.hpp"
#include "trajopt/util/bumper.hpp"
#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Keep-out polygon constraint.
///
/// Specifies that the robot's bumper, treated as a filled rectangle, must stay
/// outside a convex polygon on the field.
class TRAJOPT_DLLEXPORT KeepOutPolygonConstraint {
 public:
  /// Constructs a KeepOutPolygonConstraint.
  ///
  /// @param bumper The robot's bumper.
  /// @param field_points The polygon's vertices in any order. If the
  ///     polygon isn't convex, its convex hull is used.
  /// @pre field_points isn't empty.
  explicit KeepOutPolygonConstraint(const Bumper& bumper,
                                    std::vector<Eigen::Vector2d> field_points)
      : m_bumper{bumper}, m_field_points{std::move(field_points)} {
    assert(!m_field_points.empty());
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
    // The vertices' average c is inside their convex hull
    Eigen::Vector2d c =
        std::accumulate(m_field_points.begin(), m_field_points.end(),
                        Eigen::Vector2d{0.0, 0.0}) /
        static_cast<double>(m_field_points.size());

    // A convex polygon's farthest point in any direction is a vertex, so its
    // extent is at least each vertex's distance from c along n
    auto extent = [&](const slp::UnitVector<double>& n) {
      auto max_distance = problem.real_decision_variable();
      max_distance.set_value(-std::numeric_limits<double>::infinity());

      for (const auto& vertex : m_field_points) {
        slp::Real<double> distance = n.dot(vertex - c);

        problem.subject_to(distance <= max_distance);
        max_distance.set_value(
            std::max(max_distance.value(), distance.value()));
      }

      return max_distance;
    };

    detail::keep_bumper_outside_shape(problem, m_bumper, pose, pose_guess,
                                      next_pose, c, extent);
  }

 private:
  Bumper m_bumper;
  std::vector<Eigen::Vector2d> m_field_points;
};

}  // namespace trajopt
