// Copyright (c) Choreo contributors

#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <print>
#include <stdexcept>
#include <vector>

#include <choreo/document/constraints/constraint.hpp>
#include <choreo/document/robot_config.hpp>
#include <choreo/document/waypoint.hpp>
#include <sleipnir/optimization/solver/exit_status.hpp>
#include <trajopt/swerve_trajectory_generator.hpp>
#include <wpi/math/geometry/Pose2d.hpp>
namespace choreo {

struct Segment {
  document::Waypoint start;

  std::optional<wpi::units::second_t> estimated_time = std::nullopt;
  std::vector<document::constraints::ConstraintData> segment_constraints;
  std::vector<document::constraints::ConstraintData> waypoint_constraints;
  bool coalesce_with_previous =
      false;  // Whether this segment should be merged with the previous one in
              // the optimization problem, by treating the first following point
              // as the start of the segment instead of the constrained
              // waypoint. This is used for waypoints that are marked as initial
              // guesses, since they aren't actually constrained and can be
              // treated as part of the previous segment for optimization
              // purposes.
  wpi::units::second_t estimate_segment_time(
      const Segment& next, const document::RobotConfig& config) const;
  static size_t checked_interval_count(double estimatedSeconds,
                                       double targetSeconds) {
    if (!std::isfinite(targetSeconds) || targetSeconds <= 0) {
      throw std::invalid_argument(
          "target interval must be finite and positive");
    }
    if (!std::isfinite(estimatedSeconds) || estimatedSeconds < 0) {
      throw std::invalid_argument(
          "estimated segment time must be finite and nonnegative");
    }
    const double count =
        std::max(1.0, std::ceil(estimatedSeconds / targetSeconds));
    if (!std::isfinite(count) || count < 0 ||
        count >= static_cast<double>(std::numeric_limits<size_t>::max())) {
      throw std::invalid_argument("estimated interval count is out of range");
    }
    return static_cast<size_t>(count);
  }
  /// Returns the number of intervals that should be used for this segment in
  /// the optimization problem, based on the estimated time and the target_dt,
  /// or the override_intervals if that is set. If neither is available, returns
  /// nullopt, which indicates that the optimizer should use a default value. If
  /// the override_intervals is set but is less than the number of intervals
  /// that would be estimated based on the estimated time and target_dt, a
  /// warning is printed since this may lead to a suboptimal trajectory. If the
  /// estimated time is very large compared to the target_dt, a warning is also
  /// printed since this may indicate an issue with the time estimation and
  /// could lead to a very long optimization time or an inability to find a
  /// solution.
  std::optional<size_t> interval_count(wpi::units::second_t target_dt) const {
    if (!estimated_time.has_value()) {
      return std::nullopt;
    }
    return checked_interval_count(estimated_time->value(), target_dt.value());
  }

  std::optional<size_t> interval_count(
      wpi::units::second_t target_dt, const Segment& next,
      const document::RobotConfig& config) const;

  void update_start_intervals(wpi::units::second_t target_dt,
                              const Segment& next,
                              const document::RobotConfig& config) {
    auto count = interval_count(target_dt, next, config);
    if (count.has_value()) {
      if (*count == 0 || *count > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument("segment interval count is out of range");
      }
      start.intervals = static_cast<std::uint32_t>(*count);
    }
  }
};
}  // namespace choreo
