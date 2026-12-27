// Copyright (c) Choreo contributors

#pragma once

#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <choreo/document/constraints/constraint.hpp>
#include <choreo/document/project.hpp>
#include <choreo/document/waypoint.hpp>
#include <trajopt/constraint/angular_velocity_max_magnitude_constraint.hpp>
#include <trajopt/constraint/heading_angle_constraint.hpp>
#include <trajopt/constraint/linear_acceleration_max_magnitude_constraint.hpp>
#include <trajopt/constraint/linear_velocity_max_magnitude_constraint.hpp>
#include <trajopt/constraint/point_at_constraint.hpp>
#include <trajopt/differential_trajectory_generator.hpp>
#include <trajopt/swerve_trajectory_generator.hpp>
#include <wpi/math/trajectory/DifferentialSample.hpp>
#include <wpi/math/trajectory/HolonomicSample.hpp>

namespace choreo {

inline std::optional<std::size_t> ResolveWaypointId(
    const document::WaypointId& id,
    const std::vector<document::Waypoint>& waypoints) {
  if (const auto* uuid = std::get_if<std::string>(&id)) {
    for (std::size_t index = 0; index < waypoints.size(); ++index) {
      if (waypoints[index].uuid == *uuid) {
        return index;
      }
    }
    return std::nullopt;
  }
  if (waypoints.empty()) {
    return std::nullopt;
  }
  switch (std::get<document::WaypointBoundary>(id)) {
    case document::WaypointBoundary::First:
      return 0;
    case document::WaypointBoundary::Last:
      return waypoints.size() - 1;
  }
  return std::nullopt;
}

inline Eigen::Isometry2d ToTrajoptPose(const document::Waypoint& waypoint) {
  const auto& pose = waypoint.pose.value.value();
  return Eigen::Translation2d{pose.X().value(), pose.Y().value()} *
         Eigen::Rotation2Dd{pose.Rotation().Radians().value()};
}

inline wpi::math::HolonomicSample ToWPILibSample(
    const trajopt::SwerveTrajectorySample& sample) {
  wpi::math::HolonomicSample result;
  result.time = wpi::units::second_t{sample.timestamp};
  result.pose = {wpi::units::meter_t{sample.x}, wpi::units::meter_t{sample.y},
                 wpi::math::Rotation2d{wpi::units::radian_t{sample.heading}}};
  result.velocity.vx = wpi::units::meters_per_second_t{sample.velocity_x};
  result.velocity.vy = wpi::units::meters_per_second_t{sample.velocity_y};
  result.velocity.omega =
      wpi::units::radians_per_second_t{sample.angular_velocity};
  result.acceleration.ax =
      wpi::units::meters_per_second_squared_t{sample.acceleration_x};
  result.acceleration.ay =
      wpi::units::meters_per_second_squared_t{sample.acceleration_y};
  result.acceleration.alpha =
      wpi::units::radians_per_second_squared_t{sample.angular_acceleration};
  return result;
}

inline wpi::math::DifferentialSample ToWPILibSample(
    const trajopt::DifferentialTrajectorySample& sample) {
  const double cos_heading = std::cos(sample.heading);
  const double sin_heading = std::sin(sample.heading);
  const double linear_velocity = 0.5 * (sample.velocity_l + sample.velocity_r);
  const double linear_acceleration =
      0.5 * (sample.acceleration_l + sample.acceleration_r);
  wpi::math::HolonomicSample result;
  result.time = wpi::units::second_t{sample.timestamp};
  result.pose = {wpi::units::meter_t{sample.x}, wpi::units::meter_t{sample.y},
                 wpi::math::Rotation2d{wpi::units::radian_t{sample.heading}}};
  result.velocity.vx =
      wpi::units::meters_per_second_t{linear_velocity * cos_heading};
  result.velocity.vy =
      wpi::units::meters_per_second_t{linear_velocity * sin_heading};
  result.velocity.omega =
      wpi::units::radians_per_second_t{sample.angular_velocity};
  result.acceleration.ax = wpi::units::meters_per_second_squared_t{
      linear_acceleration * cos_heading -
      sample.angular_velocity * linear_velocity * sin_heading};
  result.acceleration.ay = wpi::units::meters_per_second_squared_t{
      linear_acceleration * sin_heading +
      sample.angular_velocity * linear_velocity * cos_heading};
  result.acceleration.alpha =
      wpi::units::radians_per_second_squared_t{sample.angular_acceleration};
  return {result, wpi::units::meters_per_second_t{sample.velocity_l},
          wpi::units::meters_per_second_t{sample.velocity_r}};
}

inline trajopt::SwerveDrivetrain ToSwerveDrivetrain(
    const document::RobotConfig& config) {
  if (!config.swerve) {
    throw std::invalid_argument("swerve project has no swerve wheel config");
  }
  std::vector<Eigen::Vector2d> modules;
  const auto& positions = config.swerve->positions.vertices();
  modules.reserve(positions.size());
  for (const auto& module : positions) {
    modules.emplace_back(module.X().value(), module.Y().value());
  }
  return {
      .mass = config.mass.value(),
      .moi = config.inertia.value(),
      .wheel_radius = config.radius.value(),
      .wheel_max_angular_velocity =
          (config.motor.freeSpeed / config.gearing).value(),
      .wheel_max_torque = (config.motor.stallTorque * config.gearing).value(),
      .wheel_cof = config.cof,
      .modules = std::move(modules)};
}

inline trajopt::DifferentialDrivetrain ToDifferentialDrivetrain(
    const document::RobotConfig& config) {
  if (!config.differential) {
    throw std::invalid_argument(
        "differential project has no differential wheel config");
  }
  return {
      .mass = config.mass.value(),
      .moi = config.inertia.value(),
      .wheel_radius = config.radius.value(),
      .wheel_max_angular_velocity =
          (config.motor.freeSpeed / config.gearing).value(),
      .wheel_max_torque = (config.motor.stallTorque * config.gearing).value(),
      .wheel_cof = config.cof,
      .trackwidth = config.differential->trackwidth.value()};
}

inline trajopt::Constraint ToTrajoptConstraint(
    const document::constraints::ConstraintData& constraint) {
  return std::visit(
      [](const auto& data) -> trajopt::Constraint {
        using Type = std::remove_cvref_t<decltype(data)>;
        if constexpr (std::is_same_v<
                          Type, document::constraints::MaxLinearVelocity>) {
          if (!data.max.value) {
            throw std::invalid_argument(
                "maximum linear velocity has no evaluated value");
          }
          if (data.max.value.value().value() < 0) {
            throw std::invalid_argument(
                "maximum linear velocity must be nonnegative");
          }
          return trajopt::LinearVelocityMaxMagnitudeConstraint{
              data.max.value.value().value()};
        } else if constexpr (std::is_same_v<Type, document::constraints::
                                                      MaxLinearAcceleration>) {
          if (!data.max.value) {
            throw std::invalid_argument(
                "maximum linear acceleration has no evaluated value");
          }
          if (data.max.value.value().value() < 0) {
            throw std::invalid_argument(
                "maximum linear acceleration must be nonnegative");
          }
          return trajopt::LinearAccelerationMaxMagnitudeConstraint{
              data.max.value.value().value()};
        } else if constexpr (std::is_same_v<
                                 Type,
                                 document::constraints::MaxAngularVelocity>) {
          if (!data.max.value) {
            throw std::invalid_argument(
                "maximum angular velocity has no evaluated value");
          }
          if (data.max.value.value().value() < 0) {
            throw std::invalid_argument(
                "maximum angular velocity must be nonnegative");
          }
          return trajopt::AngularVelocityMaxMagnitudeConstraint{
              data.max.value.value().value()};
        } else if constexpr (std::is_same_v<Type,
                                            document::constraints::PointAt>) {
          if (!data.target.value || !data.heading.value ||
              !data.tolerance.value) {
            throw std::invalid_argument(
                "point-at constraint has no evaluated value");
          }
          const double tolerance = data.tolerance.value->value();
          if (!std::isfinite(tolerance) || tolerance < 0 ||
              tolerance > std::numbers::pi) {
            throw std::invalid_argument(
                "point-at tolerance must be between 0 and pi");
          }
          return trajopt::PointAtConstraint::with_heading(
              {data.target.value->X().value(), data.target.value->Y().value()},
              tolerance, data.heading.value->Radians().value());
        } else if constexpr (std::is_same_v<
                                 Type,
                                 document::constraints::HeadingConstraint>) {
          if (!data.heading.value || !data.tolerance.value) {
            throw std::invalid_argument(
                "heading constraint has no evaluated value");
          }
          const double tolerance = data.tolerance.value.value().value();
          if (!std::isfinite(tolerance) || tolerance < 0 ||
              tolerance > std::numbers::pi) {
            throw std::invalid_argument(
                "heading tolerance must be between 0 and pi");
          }
          return trajopt::HeadingAngleConstraint{
              data.heading.value.value().Radians().value(), tolerance};
        } else {
          throw std::invalid_argument(
              "stop point requires both linear and angular constraints");
        }
      },
      constraint);
}

}  // namespace choreo
