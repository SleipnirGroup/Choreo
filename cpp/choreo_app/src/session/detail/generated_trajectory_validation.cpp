// Copyright (c) Choreo contributors

#include "generated_trajectory_validation.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include <wpi/util/json.hpp>

#include "../../queries/generation_parameters.hpp"
#include "choreo/document/evaluation.hpp"

namespace choreo::document::session::detail {
namespace {

const Trajectory& RequireCompleteGeneratedTrajectory(
    const Document& document, const Trajectory& trajectory) {
  const auto* original = document.trajectories.find(trajectory.uuid);
  if (!original) {
    throw std::invalid_argument("unknown trajectory UUID: " + trajectory.uuid);
  }
  if (!trajectory.config) {
    throw std::invalid_argument(
        "generated trajectory is missing its robot configuration");
  }
  if (!trajectory.snapshot) {
    throw std::invalid_argument(
        "generated trajectory is missing its input snapshot");
  }
  if (!trajectory.output) {
    throw std::invalid_argument("generated trajectory is missing its output");
  }
  if (std::visit([](const auto& samples) { return !samples; },
                 trajectory.output->trajectory)) {
    throw std::invalid_argument(
        "generated trajectory output is missing trajectory data");
  }
  return *original;
}

void RequireCurrentInputsAllowGeneration(const Document& document,
                                         const Trajectory& trajectory) {
  if (!queries::detail::CanAcceptGeneratedMotion(document, trajectory.uuid) ||
      !evaluation::MaterializeProject(document).config) {
    throw std::invalid_argument("current inputs do not permit generation");
  }
}

void RequireMatchingDriveType(const Document& document,
                              const Trajectory& trajectory) {
  const auto config = evaluation::MaterializeProject(document).config;
  if ((config->driveType != DriveType::Differential &&
       !std::holds_alternative<std::optional<wpi::math::HolonomicTrajectory>>(
           trajectory.output->trajectory)) ||
      (config->driveType == DriveType::Differential &&
       !std::holds_alternative<
           std::optional<wpi::math::DifferentialTrajectory>>(
           trajectory.output->trajectory))) {
    throw std::invalid_argument(
        "generated trajectory drive type does not match");
  }
}

void RequireMatchingGenerationInputs(const Document& document,
                                     const Trajectory& original,
                                     const Trajectory& trajectory) {
  if (*trajectory.config != *evaluation::MaterializeProject(document).config ||
      !queries::detail::SameGenerationParameters(original.params,
                                                 *trajectory.snapshot) ||
      wpi::util::json{trajectory.params} !=
          wpi::util::json{*trajectory.snapshot}) {
    throw std::invalid_argument("generated trajectory does not match inputs");
  }
  if (trajectory.output->waypoints.size() != original.params.waypoints.size()) {
    throw std::invalid_argument("generated waypoint times do not match inputs");
  }
}

void UpdateEventTimes(Trajectory& trajectory) {
  const auto& waypoints = trajectory.params.waypoints;
  for (auto& event : trajectory.events) {
    std::optional<std::size_t> index;
    if (const auto* boundary =
            std::get_if<WaypointBoundary>(&event.from.target)) {
      index = *boundary == WaypointBoundary::First ? 0 : waypoints.size() - 1;
    } else {
      const auto& id = std::get<std::string>(event.from.target);
      const auto found = std::find_if(
          waypoints.begin(), waypoints.end(),
          [&](const auto& waypoint) { return waypoint.uuid == id; });
      if (found != waypoints.end()) {
        index = static_cast<std::size_t>(found - waypoints.begin());
      }
    }
    event.from.targetTime =
        index ? std::optional{trajectory.output->waypoints[*index]}
              : std::nullopt;
  }
}

}  // namespace

Trajectory ValidateGeneratedTrajectory(const Document& document,
                                       Trajectory trajectory) {
  RequireCompleteGeneratedTrajectory(document, trajectory);
  RequireCurrentInputsAllowGeneration(document, trajectory);
  auto original = evaluation::MaterializeTrajectory(document, trajectory.uuid);
  trajectory = wpi::util::json{trajectory}.get<Trajectory>();
  RequireCompleteGeneratedTrajectory(document, trajectory);
  RequireMatchingDriveType(document, trajectory);
  RequireMatchingGenerationInputs(document, original, trajectory);
  original.config = std::move(trajectory.config);
  original.snapshot = std::move(trajectory.snapshot);
  original.output = std::move(trajectory.output);
  UpdateEventTimes(original);
  return original;
}

}  // namespace choreo::document::session::detail
