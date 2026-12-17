// Copyright (c) Choreo contributors

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include <wpi/util/json.hpp>

#include "choreo/document/codegen/python.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

using wpi::util::json;
namespace fs = std::filesystem;
namespace codegen = choreo::document::codegen::python;

void Require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string{message});
  }
}

template <typename F>
void Reject(F work, std::string_view message) {
  try {
    work();
  } catch (const std::exception&) {
    return;
  }
  throw std::runtime_error(std::string{message});
}

json Project() {
  return json::parse_or_throw(R"({
    "codegen": {"root": "../src/main/python", "language": "Python",
                "namespace": "frc.robot", "genVars": true,
                "genTrajData": true, "useChoreoLib": true},
    "config": {"driveType": "Differential"},
    "variables": {"variables": {
      "v": {"name": "length", "namespacePath": "Field", "type": "Quantity",
            "dimension": {"meter": 1}, "value": 2.5},
      "p": {"name": "start", "namespacePath": "Field", "type": "Pose2d",
            "value": {"translation": {"x": 1, "y": 2},
                      "rotation": {"radians": 0}}},
      "g": {"name": "polygon", "namespacePath": "", "type": "Polygon2d",
            "value": {"vertices": [{"x": 1, "y": 2}, {"x": 3, "y": 4}]}}
    }}
  })");
}

json Trajectories() {
  return json::parse_or_throw(R"([{
    "name": "Route",
    "output": {"splits": [0, 1], "trajectory": {"samples": [
      {"time": 0, "pose": {"translation": {"x": 1, "y": 2}, "rotation": {"radians": 0}}},
      {"time": 2, "pose": {"translation": {"x": 3, "y": 4}, "rotation": {"radians": 1}}},
      {"time": 5, "pose": {"translation": {"x": 6, "y": 7}, "rotation": {"radians": 2}}}
    ]}}
  }])");
}

struct Workspace {
  fs::path root;
  fs::path project;
  fs::path output;

  Workspace() {
    root = fs::temp_directory_path() /
           ("choreo-python-codegen-" +
            std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) {
      throw std::runtime_error("Cannot create isolated test directory");
    }
    project = root / "deploy";
    output = root / "src" / "main" / "python";
    fs::create_directories(project);
    fs::create_directories(output);
  }

  ~Workspace() {
    std::error_code error;
    fs::remove_all(root, error);
    if (error) {
      std::cerr << "Cannot clean isolated test directory: " << error.message()
                << '\n';
    }
  }
};

std::string Read(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  Require(static_cast<bool>(input), "Cannot read generated output");
  return {std::istreambuf_iterator<char>{input},
          std::istreambuf_iterator<char>{}};
}

void TestVariables() {
  const auto text = codegen::RenderVariables(Project(), "frc.robot");
  for (const auto& expected :
       {"class frc:", "class robot:", "class ChoreoVars:",
        "_geometry.Pose2d(1.0, 2.0", "length = 2.5",
        "[_geometry.Translation2d(1.0, 2.0)"}) {
    Require(text.find(expected) != std::string::npos,
            "Python variable output omitted a RobotPy value or type");
  }
  Require(text.find("\n                start = _geometry.Pose2d(") !=
                  std::string::npos &&
              text.find("class Poses:") == std::string::npos,
          "Pose variable was not placed directly in its declared namespace");
  auto project = Project();
  project["variables"]["variables"]["p"]["namespacePath"] = "";
  Require(codegen::RenderVariables(project, "")
                  .find("\n    start = _geometry.Pose2d(") != std::string::npos,
          "Root pose was not placed directly in ChoreoVars");
  project["variables"]["variables"]["p"]["namespacePath"] = "Poses";
  Require(codegen::RenderVariables(project, "")
                  .find("class Poses:\n        start = _geometry.Pose2d(") !=
              std::string::npos,
          "An explicit Poses namespace was not preserved");
  project = Project();
  project["variables"]["variables"]["p"]["name"] = "length";
  Reject([&] { codegen::RenderVariables(project, "frc.robot"); },
         "A pose and another variable cannot share a generated name");
}

void TestTrajectoryMetadata() {
  const auto text = codegen::RenderTrajectories(Trajectories(), true,
                                                "Differential", "frc.robot");
  Require(text.find("Route_1 = _TrajectoryMetadata") != std::string::npos &&
              text.find("segment=1") != std::string::npos &&
              text.find("total_time_secs=3.0") != std::string::npos &&
              text.find("_choreo.load_differential_trajectory(self.name)") !=
                  std::string::npos,
          "Python trajectory segments or ChoreoLib helper were incorrect");
  auto invalid = Trajectories();
  invalid[0]["output"]["splits"] = json::array(0, 5);
  Reject([&] { codegen::RenderTrajectories(invalid, false, "", ""); },
         "Invalid split indices were accepted by Python codegen");
}

void TestFileWritingAndSafety() {
  Workspace workspace;
  auto project = Project();
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  const auto varsPath = workspace.output / "choreo_vars.py";
  const auto trajectoriesPath = workspace.output / "choreo_traj.py";
  Require(Read(varsPath).find("class ChoreoVars:") != std::string::npos &&
              Read(trajectoriesPath).find("load_differential_trajectory") !=
                  std::string::npos,
          "Python codegen did not write the expected modules");

  project["codegen"]["genVars"] = false;
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(!fs::exists(varsPath) && fs::exists(trajectoriesPath),
          "Disabling Python variables did not remove only its generated file");

  {
    std::ofstream file(varsPath);
    file << "user content";
  }
  project["codegen"]["genVars"] = true;
  Reject(
      [&] {
        codegen::WriteFiles(workspace.project, project, Trajectories(), {});
      },
      "Python codegen overwrote a user-owned file");
  Require(Read(varsPath) == "user content",
          "Python file ownership check modified a user-owned file");
}

int main() {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  try {
    TestVariables();
    TestTrajectoryMetadata();
    TestFileWritingAndSafety();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Python code generation test failed: " << error.what() << '\n';
    return 1;
  }
}
