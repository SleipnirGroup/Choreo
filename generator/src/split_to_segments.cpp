// Copyright (c) Choreo contributors

#include "split_to_segments.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <print>
#include <ranges>
#include <stdexcept>
#include <string>
#include <vector>

#include <choreo/document/parameters.hpp>
#include <sleipnir/optimization/solver/exit_status.hpp>
#include <trajopt/swerve_trajectory_generator.hpp>
#include <wpi/math/geometry/Pose2d.hpp>
#include <wpi/util/json.hpp>

#include "document_adapter.hpp"
#include "segment.hpp"
namespace choreo {
/// @brief Converts the waypoints and constraints in the Parameters into a
/// vector of Segments, where each segment contains the constraints that apply
/// to it. This is done by first validating and processing the constraints to
/// determine which waypoints they apply to, then creating segments for each
/// waypoint and assigning the appropriate constraints to each segment. If a
/// Segment's start Waypoint is marked as an initial guess (i.e. it is not the
/// start or end of the path, is not referenced by any constraints, and does not
/// have its translation or heading fixed), then it will be marked to coalesce
/// with the previous segment, which means that it will be treated as part of
/// the previous segment in the optimization problem instead of as a separate
/// segment with its own constraints. This allows for waypoints that are only
/// meant to provide an initial guess for the optimizer to be included in the
/// path without forcing them to be treated as hard constraints.
/// @param params The Parameters containing the waypoints and constraints to
/// convert into segments.
/// @return A vector of Segments, where each Segment contains a start Waypoint
/// and the constraints that apply to it.

std::vector<Segment> convert_to_segments(const document::Parameters& params) {
  if (params.waypoints.empty()) {
    throw std::runtime_error(
        "Trajectory has no waypoints; cannot generate segments");
  }
  if (params.waypoints.size() < 2) {
    throw std::runtime_error(
        "Trajectory must have at least two waypoints; cannot generate "
        "segments");
  }

  struct IndexedConstraint {
    std::size_t from;
    std::optional<std::size_t> to;
    document::constraints::ConstraintData data;
  };
  std::vector<IndexedConstraint> constraints;
  // First, we need to convert the constraints from the parameters into a more
  // convenient format for processing. We also need to validate that the 'from'
  // and 'to' indices are within bounds of the waypoints vector, and print
  // warnings for any malformed constraints. This filters out constraints with
  // invalid indices.
  for (const auto& constraint : params.constraints) {
    if (!constraint.enabled) {
      continue;
    }
    if (constraint.to &&
        std::holds_alternative<document::constraints::StopPoint>(
            constraint.data)) {
      throw std::invalid_argument("stop point must apply to a single waypoint");
    }
    auto from = ResolveWaypointId(constraint.from, params.waypoints);
    auto to = constraint.to
                  ? ResolveWaypointId(*constraint.to, params.waypoints)
                  : std::nullopt;
    if (!from || (constraint.to && !to)) {
      throw std::invalid_argument(
          "enabled constraint references an unknown waypoint UUID");
    }
    constraints.push_back({*from, to, constraint.data});
  }
  // Clean up malformed data: if 'to' is the same as 'from', we can treat it as
  // a waypoint constraint instead of a segment constraint, since it only
  // applies to one waypoint and doesn't actually constrain the segment between
  // two waypoints. If 'to' is less than 'from', we can swap them so that 'from'
  // is always less than 'to', which simplifies processing later on.
  for (auto& constraint : constraints) {
    if (constraint.to.has_value()) {
      if (constraint.to.value() == constraint.from) {
        constraint.to = std::nullopt;
      } else if (constraint.to.value() < constraint.from) {
        auto temp = constraint.to.value();
        constraint.to = constraint.from;
        constraint.from = temp;
      }
    } else {
      // This is a waypoint constraint already.
      continue;
    }
  }
  std::vector<bool> is_unconstrained(params.waypoints.size(), true);
  // Mark waypoints that are referenced by constraints as not being initial
  // guesses.
  // SAFETY: The constraints have already been validated to ensure that their
  // 'from' and 'to' indices are within bounds of the waypoints vector, so these
  // accesses are safe.
  for (const auto& constraint : constraints) {
    if (constraint.to) {
      is_unconstrained.at(constraint.to.value()) = false;
    }
    is_unconstrained.at(constraint.from) = false;
  }
  // First waypoint can't be an initial guess,
  // since it's the start of the path
  is_unconstrained.at(0) = false;
  // Last waypoint can't be an initial guess, since it's the end of the path
  is_unconstrained.at(is_unconstrained.size() - 1) = false;

  std::vector<Segment> segments;
  // Create the segments.
  for (const auto& [i, tuple] :
       (std::views::zip(params.waypoints, is_unconstrained) |
        std::views::enumerate)) {
    const auto [waypoint, unconstrained] = tuple;
    const auto isInitialGuess =
        unconstrained && !waypoint.fixTranslation && !waypoint.fixHeading;
    segments.push_back(
        Segment{.start = waypoint, .coalesce_with_previous = isInitialGuess});
  }

  // Apply the constraints.
  // we already verified that to, if it exists, is greater than from, so we can
  // just apply the constraint to every segment between from and to, exclusive
  // of to.
  for (const auto& constraint : constraints) {
    if (constraint.to) {  // Apply to every segment between 'from' and
                          // 'to', exclusive of 'to'
      for (size_t i = constraint.from; i < constraint.to.value(); i++) {
        segments.at(i).segment_constraints.push_back(constraint.data);
      }
    } else {  // Apply only to the waypoint at 'from', which is the start of the
              // segment, since the constraint is a waypoint constraint

      segments.at(constraint.from)
          .waypoint_constraints.push_back(constraint.data);
    }
  }

  std::vector<std::optional<double>> heading_guesses(segments.size());
  for (const auto& constraint : constraints) {
    for (size_t i = constraint.from;
         i <= constraint.to.value_or(constraint.from); ++i) {
      const auto& waypoint = segments[i].start;
      if (waypoint.fixHeading || heading_guesses[i] || !waypoint.pose.value) {
        continue;
      }
      if (const auto* heading =
              std::get_if<document::constraints::HeadingConstraint>(
                  &constraint.data);
          heading && heading->heading.value && heading->tolerance.value &&
          heading->tolerance.value->value() < std::numbers::pi) {
        heading_guesses[i] = heading->heading.value->Radians().value();
      } else if (const auto* point =
                     std::get_if<document::constraints::PointAt>(
                         &constraint.data);
                 point && point->target.value && point->heading.value &&
                 point->tolerance.value &&
                 point->tolerance.value->value() < std::numbers::pi) {
        const auto& pose = *waypoint.pose.value;
        const double dx = point->target.value->X().value() - pose.X().value();
        const double dy = point->target.value->Y().value() - pose.Y().value();
        if (dx != 0 || dy != 0) {
          heading_guesses[i] =
              std::atan2(dy, dx) - point->heading.value->Radians().value();
        }
      }
    }
  }

  // A zero-angular-velocity range needs a consistent initial orientation.
  for (size_t start = 0; start + 1 < segments.size();) {
    const auto zero_angular_velocity = [&](size_t index) {
      return std::ranges::any_of(
          segments[index].segment_constraints, [](const auto& constraint) {
            const auto* limit =
                std::get_if<document::constraints::MaxAngularVelocity>(
                    &constraint);
            return limit && limit->max.value && limit->max.value->value() == 0;
          });
    };
    if (!zero_angular_velocity(start)) {
      ++start;
      continue;
    }
    size_t end = start + 1;
    while (end + 1 < segments.size() && zero_angular_velocity(end)) {
      ++end;
    }
    std::optional<double> heading;
    for (size_t i = start; i <= end; ++i) {
      if (segments[i].start.fixHeading && segments[i].start.pose.value) {
        heading = segments[i].start.pose.value->Rotation().Radians().value();
        break;
      }
    }
    for (size_t i = start; i <= end && !heading; ++i) {
      heading = heading_guesses[i];
    }
    if (!heading && segments[start].start.pose.value) {
      heading = segments[start].start.pose.value->Rotation().Radians().value();
    }
    if (heading) {
      for (size_t i = start; i <= end; ++i) {
        if (!segments[i].start.fixHeading)
          heading_guesses[i] = heading;
      }
    }
    start = end;
  }
  for (size_t i = 0; i < segments.size(); ++i) {
    if (heading_guesses[i] && segments[i].start.pose.value) {
      const auto& pose = *segments[i].start.pose.value;
      segments[i].start.pose.value = wpi::math::Pose2d{
          pose.Translation(),
          wpi::math::Rotation2d{wpi::units::radian_t{*heading_guesses[i]}}};
    }
  }
  return segments;
}

std::optional<size_t> Segment::interval_count(
    wpi::units::second_t target_dt, const Segment& next,
    const document::RobotConfig& config) const {
  if (start.overrideIntervals) {
    return start.intervals;
  }
  const auto estimated_time = estimate_segment_time(next, config);
  double spacing = std::numeric_limits<double>::infinity();
  if (config.driveType == document::DriveType::Swerve && config.swerve) {
    const auto& positions = config.swerve->positions.vertices();
    for (size_t i = 0; i < positions.size(); ++i) {
      for (size_t j = 0; j < i; ++j) {
        spacing = std::min(
            spacing,
            std::hypot(positions[i].X().value() - positions[j].X().value(),
                       positions[i].Y().value() - positions[j].Y().value()));
      }
    }
  } else if (config.driveType == document::DriveType::Differential &&
             config.differential) {
    spacing = config.differential->trackwidth.value();
  }
  const double max_velocity =
      config.motor.freeSpeed.value() / config.gearing * config.radius.value();
  const double ceiling = spacing / max_velocity;
  if (!std::isfinite(ceiling) || ceiling <= 0) {
    throw std::invalid_argument("robot wheel spacing is invalid");
  }
  const auto count = checked_interval_count(
      estimated_time.value(), std::min(target_dt.value(), ceiling));
  if (count > 1000) {
    std::println("Warning: estimated segment requires {} intervals", count);
  }
  return count;
}

wpi::units::second_t Segment::estimate_segment_time(
    const Segment& next, const document::RobotConfig& config) const {
  const double mass = config.mass.value();
  const double radius = config.radius.value();
  const double gearing = config.gearing;
  const double free_speed = config.motor.freeSpeed.value();
  const double stall_torque = config.motor.stallTorque.value();
  for (double value : {mass, radius, gearing, free_speed, stall_torque}) {
    if (!std::isfinite(value) || value <= 0) {
      throw std::invalid_argument(
          "robot config must have positive finite mass, wheel radius, gearing, "
          "motor free speed, and stall torque");
    }
  }

  double wheel_radius = 0;
  size_t wheel_count = 0;
  if (config.driveType == document::DriveType::Swerve && config.swerve) {
    const auto& positions = config.swerve->positions.vertices();
    wheel_count = positions.size();
    for (const auto& position : positions) {
      wheel_radius = std::max(
          wheel_radius, std::hypot(position.X().value(), position.Y().value()));
    }
  } else if (config.driveType == document::DriveType::Differential &&
             config.differential) {
    wheel_count = 2;
    wheel_radius = config.differential->trackwidth.value() / 2;
  }
  if (wheel_count == 0 || !std::isfinite(wheel_radius) || wheel_radius <= 0) {
    throw std::invalid_argument("robot wheel positions are invalid");
  }

  double max_velocity = free_speed / gearing * radius;
  double max_acceleration =
      stall_torque * gearing / radius * wheel_count / mass;
  double max_angular_velocity = max_velocity / wheel_radius;
  const double max_angular_acceleration = max_acceleration / wheel_radius;
  for (const auto& constraint : segment_constraints) {
    if (const auto* limit =
            std::get_if<document::constraints::MaxLinearVelocity>(&constraint);
        limit && limit->max.value && limit->max.value->value() > 0) {
      max_velocity = std::min(max_velocity, limit->max.value->value());
    } else if (const auto* limit =
                   std::get_if<document::constraints::MaxLinearAcceleration>(
                       &constraint);
               limit && limit->max.value && limit->max.value->value() > 0) {
      max_acceleration = std::min(max_acceleration, limit->max.value->value());
    } else if (const auto* limit =
                   std::get_if<document::constraints::MaxAngularVelocity>(
                       &constraint);
               limit && limit->max.value && limit->max.value->value() > 0) {
      max_angular_velocity =
          std::min(max_angular_velocity, limit->max.value->value());
    }
  }
  const auto& from = start.pose.value.value();
  const auto& to = next.start.pose.value.value();
  const double distance = std::hypot(to.X().value() - from.X().value(),
                                     to.Y().value() - from.Y().value());
  const double angle = std::abs(std::remainder(
      to.Rotation().Radians().value() - from.Rotation().Radians().value(),
      2 * std::numbers::pi));
  const auto travel_time = [](double distance, double velocity,
                              double acceleration) {
    if (distance == 0) {
      return 0.0;
    }
    if (distance > velocity * velocity / acceleration) {
      return distance / velocity + velocity / acceleration;
    }
    return 2 * std::sqrt(distance / acceleration);
  };
  return wpi::units::second_t{
      travel_time(distance, max_velocity, max_acceleration) +
      travel_time(angle, max_angular_velocity, max_angular_acceleration)};
}
}  // namespace choreo
