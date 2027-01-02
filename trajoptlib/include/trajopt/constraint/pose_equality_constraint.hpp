// Copyright (c) TrajoptLib contributors

#pragma once

#include <optional>

#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Pose equality constraint.
class TRAJOPT_DLLEXPORT PoseEqualityConstraint {
 public:
  /// Constructs a PoseEqualityConstraint.
  ///
  /// @param pose The robot's pose.
  explicit PoseEqualityConstraint(const Eigen::Isometry2d& pose)
      : m_pose{pose} {}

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
    problem.subject_to(pose ==
                       slp::Pose2{m_pose.translation(),
                                  Eigen::Rotation2Dd{m_pose.linear()}.angle()});
  }

 private:
  Eigen::Isometry2d m_pose;
};

}  // namespace trajopt
