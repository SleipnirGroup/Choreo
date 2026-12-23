// Copyright (c) Choreo contributors

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "choreo/document/trajectory.hpp"

namespace choreo::document::evaluation::detail {

// Restore only to a trajectory with identical authored fields and structure.
class TrajectoryValues {
 public:
  explicit TrajectoryValues(const Trajectory& trajectory,
                            const TrajectoryValues* previous = nullptr);
  void Restore(Trajectory& trajectory) const;
  void RestoreMatching(Trajectory& target, bool includeTargetDt = true) const;
  static bool Clear(Trajectory& trajectory);

 private:
  struct LinearVelocity {
    std::optional<dimension::LinearVelocity::Value> max;
  };
  struct AngularVelocity {
    std::optional<dimension::AngularVelocity::Value> max;
  };
  struct Heading {
    std::optional<wpi::math::Rotation2d> heading;
    std::optional<dimension::Angle::Value> tolerance;
  };
  struct LinearAcceleration {
    std::optional<dimension::LinearAcceleration::Value> max;
  };
  struct StopPoint {};
  struct PointAt {
    std::optional<wpi::math::Translation2d> target;
    std::optional<dimension::Angle::Value> tolerance;
    std::optional<wpi::math::Rotation2d> heading;
  };
  using ConstraintValues =
      std::variant<LinearVelocity, AngularVelocity, Heading, LinearAcceleration,
                   StopPoint, PointAt>;
  static ConstraintValues CaptureConstraint(
      const constraints::ConstraintData& data);
  static void RestoreConstraint(const ConstraintValues& values,
                                constraints::ConstraintData& data);

  struct Identities {
    std::vector<std::string> waypoints;
    std::vector<std::string> constraints;
    std::vector<std::size_t> constraintTypes;
    std::vector<std::string> events;
  };
  bool Matches(const Trajectory& trajectory) const;
  std::shared_ptr<const Identities> identities_;
  std::optional<dimension::Time::Value> targetDt_;
  std::vector<std::optional<wpi::math::Pose2d>> waypoints_;
  std::vector<ConstraintValues> constraints_;
  std::vector<std::optional<dimension::Time::Value>> eventOffsets_;
};

}  // namespace choreo::document::evaluation::detail
