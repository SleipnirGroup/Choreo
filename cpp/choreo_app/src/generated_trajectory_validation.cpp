// Copyright (c) Choreo contributors

#include "generated_trajectory_validation.hpp"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <variant>

#include <wpi/util/json.hpp>

namespace choreo::document::detail {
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
  if (!document.CanGenerate(trajectory.uuid) || !document.project.config) {
    throw std::invalid_argument("current inputs do not permit generation");
  }
}

void RequireMatchingDriveType(const Document& document,
                              const Trajectory& trajectory) {
  if ((document.project.config->driveType != DriveType::Differential &&
       !std::holds_alternative<std::optional<wpi::math::HolonomicTrajectory>>(
           trajectory.output->trajectory)) ||
      (document.project.config->driveType == DriveType::Differential &&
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
  if (wpi::util::json{*trajectory.config} !=
          wpi::util::json{*document.project.config} ||
      wpi::util::json{*trajectory.snapshot} !=
          wpi::util::json{original.params} ||
      trajectory.events.size() != original.events.size()) {
    throw std::invalid_argument("generated trajectory does not match inputs");
  }
}

void RequireUnchangedEditableInputs(const Trajectory& original,
                                    const Trajectory& trajectory) {
  auto editable = trajectory;
  editable.config = original.config;
  editable.snapshot = original.snapshot;
  editable.output = original.output;
  for (std::size_t index = 0; index < editable.events.size(); ++index) {
    editable.events[index].from.targetTime =
        original.events[index].from.targetTime;
  }
  if (wpi::util::json{editable} != wpi::util::json{original}) {
    throw std::invalid_argument("generated trajectory changed editable inputs");
  }
}

}  // namespace

Trajectory ValidateGeneratedTrajectory(const Document& document,
                                       Trajectory trajectory) {
  const auto& original =
      RequireCompleteGeneratedTrajectory(document, trajectory);
  RequireCurrentInputsAllowGeneration(document, trajectory);
  trajectory = wpi::util::json{trajectory}.get<Trajectory>();
  RequireMatchingDriveType(document, trajectory);
  RequireMatchingGenerationInputs(document, original, trajectory);
  RequireUnchangedEditableInputs(original, trajectory);
  return trajectory;
}

}  // namespace choreo::document::detail
