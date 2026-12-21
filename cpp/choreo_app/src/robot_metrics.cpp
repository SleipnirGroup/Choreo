// Copyright (c) Choreo contributors

#include "choreo/document/robot_metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>

namespace choreo::document::evaluation {

RobotMetrics EvaluateRobotMetrics(const Project& project) {
  if (!project.config) {
    throw std::invalid_argument("robot config is unavailable");
  }
  const auto config = wpi::util::json{*project.config}.get<RobotConfig>();
  double radius = 0;
  std::size_t motors = 4;
  if (config.wheels.differential) {
    radius = config.wheels.differential->trackwidth.value() / 2;
  } else {
    auto observe = [&](const auto& positions) {
      motors = positions.size();
      for (const auto& position : positions) {
        radius = std::max(
            radius, std::hypot(position.X().value(), position.Y().value()));
      }
    };
    if (config.wheels.swerve) {
      observe(config.wheels.swerve->positions.vertices());
    } else {
      const auto& rectangle = config.wheels.mecanum->positions;
      for (const int x : {-1, 1}) {
        for (const int y : {-1, 1}) {
          const auto position =
              wpi::math::Translation2d{rectangle.XWidth() / 2 * x,
                                       rectangle.YWidth() / 2 * y}
                  .RotateBy(rectangle.Center().Rotation()) +
              rectangle.Center().Translation();
          radius = std::max(
              radius, std::hypot(position.X().value(), position.Y().value()));
        }
      }
    }
  }
  if (radius <= 0) {
    throw std::invalid_argument("robot drive radius must be positive");
  }
  const double traction = 9.81 * config.cof;
  const double force = motors * config.motor.stallTorque.value() *
                       config.gearing / config.radius.value();
  const double speed =
      config.motor.freeSpeed.value() / config.gearing * config.radius.value();
  return {traction,
          force / config.mass.value(),
          speed,
          std::min(force / config.mass.value(), traction),
          speed / radius,
          std::min(force, config.mass.value() * traction) * radius /
              config.inertia.value()};
}

}  // namespace choreo::document::evaluation
