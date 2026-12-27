// Copyright (c) Choreo contributors

#include "cli_parser.hpp"

#include <string>

#include <tclap/CmdLine.h>
#include <tclap/MultiArg.h>
#include <tclap/SwitchArg.h>
#include <tclap/ValueArg.h>

CliArgs parse_arguments(int argc, char** argv) {
  CliArgs args;

  try {
    TCLAP::CmdLine cmd(
        "Choreo Generator CLI - Generate optimal trajectories for robot motion "
        "planning",
        ' ', "0.1.0");

    // File Options
    TCLAP::ValueArg<std::string> chorArg(
        "", "chor", "Path to the .chor project file", false, "",
        "path/to/myproject.chor", cmd);

    TCLAP::MultiArg<std::string> trajectoryArg(
        "", "trajectory",
        "Project mode: trajectory names (comma-separated or repeated); "
        "worker mode: path to the input trajectory",
        false, "trajectoryName", cmd);
    TCLAP::SwitchArg generateArg("g", "generate",
                                 "Generate and save project trajectories", cmd);
    TCLAP::SwitchArg allArg("", "all-trajectory",
                            "Generate every trajectory in the project folder",
                            cmd);
    TCLAP::ValueArg<std::string> outputArg(
        "", "output", "Path to the output trajectory file", false, "",
        "path/to/output.traj", cmd);
    TCLAP::ValueArg<std::string> progressUrlArg(
        "", "progress-url",
        "Optional WebSocket URL for progress updates (ws://host:port/path)",
        false, "", "ws://localhost:8080/progress", cmd);

    cmd.parse(argc, argv);

    // Extract values
    if (!chorArg.getValue().empty()) {
      args.chor_path = std::filesystem::absolute(
          std::filesystem::u8path(chorArg.getValue()));
    }

    if (!outputArg.getValue().empty()) {
      args.output_path = std::filesystem::absolute(
          std::filesystem::u8path(outputArg.getValue()));
    }

    if (!progressUrlArg.getValue().empty()) {
      args.progress_url = progressUrlArg.getValue();
    }

    if (args.chor_path.empty()) {
      args.error_message = "A project path must be provided with --chor";
      return args;
    }
    args.generate_project = generateArg.getValue();
    args.all_trajectories = allArg.getValue();
    const auto& trajectories = trajectoryArg.getValue();
    if (args.generate_project) {
      if (!args.output_path.empty() || !args.progress_url.empty()) {
        args.error_message =
            "--output and --progress-url are only supported in worker mode";
        return args;
      }
      if (args.all_trajectories == !trajectories.empty()) {
        args.error_message =
            "Specify either --all-trajectory or one or more --trajectory names";
        return args;
      }
      for (const auto& value : trajectories) {
        std::size_t start = 0;
        do {
          const auto end = value.find(',', start);
          const auto name = value.substr(start, end - start);
          if (name.empty()) {
            args.error_message = "Trajectory names cannot be empty";
            return args;
          }
          args.trajectory_names.push_back(name);
          if (end == std::string::npos) {
            break;
          }
          start = end + 1;
        } while (true);
      }
    } else {
      if (args.all_trajectories || trajectories.size() != 1) {
        args.error_message =
            "Worker mode requires exactly one --trajectory path";
        return args;
      }
      if (args.output_path.empty()) {
        args.error_message = "Worker mode requires an --output path";
        return args;
      }
      args.traj_path = std::filesystem::absolute(
          std::filesystem::u8path(trajectories.front()));
    }
  } catch (TCLAP::ArgException& e) {
    args.error_message = std::string("Command line error: ") + e.error() +
                         " for arg " + e.argId();
  } catch (std::exception& e) {
    args.error_message = std::string("Error: ") + e.what();
  }

  return args;
}
