// Copyright (c) TrajoptLib contributors

#pragma once

#include <concepts>
#include <optional>
#include <variant>

#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/optimization/problem.hpp>

#include "trajopt/constraint/angular_velocity_max_magnitude_constraint.hpp"
#include "trajopt/constraint/keep_in_ellipse_constraint.hpp"
#include "trajopt/constraint/keep_in_lane_constraint.hpp"
#include "trajopt/constraint/keep_in_polygon_constraint.hpp"
#include "trajopt/constraint/keep_out_ellipse_constraint.hpp"
#include "trajopt/constraint/keep_out_polygon_constraint.hpp"
#include "trajopt/constraint/linear_acceleration_max_magnitude_constraint.hpp"
#include "trajopt/constraint/linear_velocity_direction_constraint.hpp"
#include "trajopt/constraint/linear_velocity_max_magnitude_constraint.hpp"
#include "trajopt/constraint/point_at_constraint.hpp"
#include "trajopt/constraint/pose_equality_constraint.hpp"
#include "trajopt/constraint/translation_equality_constraint.hpp"

namespace trajopt {

/// ConstraintLike concept.
template <typename T>
concept ConstraintLike = requires(
    T self, slp::Problem<double>& problem, const slp::Pose2<double>& pose,
    const Eigen::Isometry2d& pose_guess,
    const std::optional<slp::Pose2<double>>& next_pose,
    const slp::RealVector<double>& linear_velocity,
    const slp::Real<double>& angular_velocity,
    const slp::RealVector<double>& linear_acceleration,
    const slp::Real<double>& angular_acceleration) {
  {
    self.apply(problem, pose, pose_guess, next_pose, linear_velocity,
               angular_velocity, linear_acceleration, angular_acceleration)
  } -> std::same_as<void>;
};

/// List of constraint types (must satisfy ConstraintLike concept).
using Constraint = std::variant<
    // clang-format off
    AngularVelocityMaxMagnitudeConstraint,
    KeepInEllipseConstraint,
    KeepInLaneConstraint,
    KeepInPolygonConstraint,
    KeepOutEllipseConstraint,
    KeepOutPolygonConstraint,
    LinearAccelerationMaxMagnitudeConstraint,
    LinearVelocityDirectionConstraint,
    LinearVelocityMaxMagnitudeConstraint,
    PointAtConstraint,
    PoseEqualityConstraint,
    TranslationEqualityConstraint
    // clang-format on
    >;

template <typename>
struct HoldsConstraintTypes;

/// Type trait that evaluates to true if variant only holds constraint types.
template <typename... Ts>
struct HoldsConstraintTypes<std::variant<Ts...>> {
  /// True if variant only holds constraint types.
  static constexpr bool value = (ConstraintLike<Ts> && ...);
};

static_assert(HoldsConstraintTypes<Constraint>::value);

}  // namespace trajopt
