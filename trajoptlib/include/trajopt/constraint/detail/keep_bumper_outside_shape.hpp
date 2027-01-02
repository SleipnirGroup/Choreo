// Copyright (c) TrajoptLib contributors

#pragma once

#include <concepts>
#include <optional>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/autodiff/rotation2.hpp>
#include <sleipnir/autodiff/unit_vector.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/bumper.hpp"

namespace trajopt::detail {

/// Keeps the robot's bumper outside a convex shape on the field.
///
/// If there's a next pose, this also prevents the robot from passing through
/// the shape between the two poses.
///
/// @param problem The optimization problem.
/// @param bumper The robot's bumper.
/// @param pose The robot's pose.
/// @param pose_guess The initial guess for the robot's pose.
/// @param next_pose The robot's pose at the next sample, or std::nullopt if the
///     constraint is only being applied at one sample.
/// @param c The shape's center, or any other point inside it.
/// @param extent Function that takes a unit vector and returns the distance
///     from the center to the shape's farthest point in that direction. For
///     example, a circle returns its radius. It can also return a decision
///     variable that's constrained to be at least that distance. If it's
///     larger, the separating line is just farther from the shape than
///     necessary.
template <typename F>
  requires std::invocable<F, const slp::UnitVector<double>&>
void keep_bumper_outside_shape(
    slp::Problem<double>& problem, const Bumper& bumper,
    const slp::Pose2<double>& pose, const Eigen::Isometry2d& pose_guess,
    const std::optional<slp::Pose2<double>>& next_pose,
    const Eigen::Vector2d& c, F&& extent) {
  // If a straight line can be drawn with the shape on one side and the bumper
  // on the other, they don't overlap. Since both are convex, such a line exists
  // whenever they don't overlap.
  //
  //     .---. |
  //    /     \|    +--------+
  //   |   c---+--> | bumper |
  //    \     /| n  +--------+
  //     '---' |
  //          line
  //       |---|
  //     extent(n)
  //
  // The solver chooses the line's unit normal n, which points toward the
  // bumper. The line is placed extent(n) away from the shape's center c, so it
  // touches the shape's edge. Each bumper corner must be on or past the line:
  //
  //   n·(corner_field − c) ≥ extent(n)

  // Initialize the normal to point from the shape's center to the bumper's
  // center. If they coincide, any direction works.
  Eigen::Vector2d n_guess = pose_guess * bumper.center() - c;
  if (n_guess.norm() < 1e-9) {
    n_guess = Eigen::Vector2d::UnitY();
  }
  auto n = problem.unit_vector_decision_variable(2);
  n.set_value(n_guess);

  const slp::Real<double> extent_n = extent(n);

  auto stay_beyond_line = [&](const slp::Pose2<double>& robot_pose) {
    // Substitute corner_field = t + R corner, where corner is in the robot
    // frame, and separate the terms that don't depend on the corner:
    //
    //   n·(corner_field − c) ≥ extent(n)
    //   n·(t + R corner − c) ≥ extent(n)
    //   n·(t − c) + n·(R corner) ≥ extent(n)
    //   n·(t − c) + (Rᵀn)·corner ≥ extent(n)
    const auto& t = robot_pose.translation();
    const auto& R = robot_pose.rotation();
    auto n_dot_t_minus_c = n.dot(t - c);
    auto Rᵀn = R.inverse() * n;

    for (const auto& corner : bumper.corners()) {
      problem.subject_to(n_dot_t_minus_c + Rᵀn.dot(corner) >= extent_n);
    }
  };

  stay_beyond_line(pose);

  // The bumper must be past the same line at the next pose too. Otherwise, the
  // robot could be on one side of the shape at one sample and on the opposite
  // side at the next, having driven through it in between.
  if (next_pose) {
    stay_beyond_line(*next_pose);
  }
}

}  // namespace trajopt::detail
