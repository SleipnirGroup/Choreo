// Copyright (c) Choreo contributors

#include "../src/session/detail/generated_trajectory_validation.hpp"

#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace choreo::document;

void RequireError(const Document& document, const Trajectory& trajectory,
                  std::string_view expected) {
  try {
    session::detail::ValidateGeneratedTrajectory(document, trajectory);
  } catch (const std::invalid_argument& error) {
    if (error.what() == expected) {
      return;
    }
    throw std::runtime_error(std::string{"unexpected error: "} + error.what());
  }
  throw std::runtime_error("invalid generated trajectory was accepted");
}

int main() {
  try {
    Document document;
    Trajectory trajectory;
    trajectory.uuid = "missing-id";
    RequireError(document, trajectory, "unknown trajectory UUID: missing-id");

    document.trajectories =
        document.trajectories.set(trajectory.uuid, trajectory);
    RequireError(document, trajectory,
                 "generated trajectory is missing its robot configuration");
    trajectory.config = RobotConfig{};
    RequireError(document, trajectory,
                 "generated trajectory is missing its input snapshot");
    trajectory.snapshot = Parameters{};
    RequireError(document, trajectory,
                 "generated trajectory is missing its output");
    trajectory.output = TrajectoryOutput{};
    RequireError(document, trajectory,
                 "generated trajectory output is missing trajectory data");
    trajectory.output->trajectory =
        std::optional<wpi::math::DifferentialTrajectory>{};
    RequireError(document, trajectory,
                 "generated trajectory output is missing trajectory data");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
