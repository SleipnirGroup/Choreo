// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

struct CliArgs {
  std::filesystem::path chor_path;
  std::filesystem::path traj_path;
  std::filesystem::path output_path;
  std::vector<std::string> trajectory_names;
  bool generate_project = false;
  bool all_trajectories = false;
  std::string progress_url;
  std::string error_message;
};

CliArgs parse_arguments(int argc, char** argv);
