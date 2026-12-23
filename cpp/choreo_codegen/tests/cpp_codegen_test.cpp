// Copyright (c) Choreo contributors

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/codegen/code_generator.hpp"
#include "choreo/document/codegen/cpp.hpp"
#include "choreo/document/codegen/java.hpp"
#include "choreo/document/codegen/python.hpp"
#include "choreo/document/codegen/write.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

using wpi::util::json;
namespace fs = std::filesystem;
namespace codegen = choreo::document::codegen::cpp;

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
    "codegen": {"root": "../src/main/include/frc/robot", "language": "C++",
                "genVars": true, "genTrajData": true, "useChoreoLib": false},
    "variables": {"variables": {
      "v": {"name": "length", "namespacePath": "Field", "type": "Quantity",
            "dimension": {"meter": 1}, "value": 2.5},
      "p": {"name": "start", "namespacePath": "Field", "type": "Pose2d",
            "value": {"translation": {"x": 1, "y": 2},
                      "rotation": {"radians": 0}}},
      "t": {"name": "torqueConstant", "namespacePath": "", "type": "Quantity",
            "dimension": {"kilogram": 1, "meter": 2, "second": -2, "ampere": -1},
            "value": 0.02},
      "k": {"name": "backEmf", "namespacePath": "", "type": "Quantity",
            "dimension": {"kilogram": 1, "meter": 2, "second": -2,
                          "ampere": -1, "radian": -1}, "value": 0.03},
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
           ("choreo-cpp-codegen-" +
            std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) {
      throw std::runtime_error("Cannot create isolated test directory");
    }
    project = root / "deploy";
    output = root / "src" / "main" / "include" / "frc" / "robot";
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
  const auto text = codegen::RenderVariables(Project(), "frc::robot");
  for (const auto& expected :
       {"wpi::units::meter_t{2.5}", "wpi::math::Pose2d",
        "wpi::units::newton_meter_t{0.02}", "wpi::units::ampere_t{1.0}",
        "wpi::units::volt_t{0.03}", "std::vector<wpi::math::Translation2d>{"}) {
    Require(text.find(expected) != std::string::npos,
            "C++ variable output omitted a WPILib value or type");
  }
  Require(text.find("\n    inline const wpi::math::Pose2d start =") !=
                  std::string::npos &&
              text.find("namespace Poses") == std::string::npos,
          "Pose variable was not placed directly in its declared namespace");
  auto project = Project();
  project["variables"]["variables"]["p"]["namespacePath"] = "";
  Require(codegen::RenderVariables(project, "frc::robot")
                  .find("\n  inline const wpi::math::Pose2d start =") !=
              std::string::npos,
          "Root pose was not placed directly in the output namespace");
  project["variables"]["variables"]["p"]["namespacePath"] = "Poses";
  Require(codegen::RenderVariables(project, "frc::robot")
                  .find("namespace Poses {\n    inline const "
                        "wpi::math::Pose2d start =") != std::string::npos,
          "An explicit Poses namespace was not preserved");
  project = Project();
  project["variables"]["variables"]["p"]["name"] = "length";
  Reject([&] { codegen::RenderVariables(project, "frc::robot"); },
         "A pose and another variable cannot share a generated name");
}

void TestTrajectoryMetadata() {
  const auto text = codegen::RenderTrajectories(Trajectories(), "frc::robot",
                                                true, "Differential");
  Require(text.find("Route_1") != std::string::npos &&
              text.find("std::optional<int>{1}") != std::string::npos &&
              text.find("3.0") != std::string::npos &&
              text.find("LoadTrajectory(name, *segment)") != std::string::npos,
          "C++ trajectory segments or ChoreoLib helper were incorrect");
  auto invalid = Trajectories();
  invalid[0]["output"]["splits"] = json::array(0, 5);
  Reject([&] { codegen::RenderTrajectories(invalid, "frc::robot", false, ""); },
         "Invalid split indices were accepted by C++ codegen");
}

void TestFileWritingAndSafety() {
  Workspace workspace;
  auto project = Project();
  choreo::document::codegen::GetCodeGenerator(
      choreo::document::CodeGenLanguage::Cpp)
      .WriteFiles(workspace.project, project, Trajectories(), {});
  const auto varsPath = workspace.output / "ChoreoVars.hpp";
  const auto trajectoriesPath = workspace.output / "ChoreoTraj.hpp";
  const auto original = Read(varsPath);
  Require(
      original.find("namespace frc::robot") != std::string::npos &&
          Read(trajectoriesPath).find("ALL_TRAJECTORIES") != std::string::npos,
      "C++ namespace inference or trajectory output failed");

  Reject(
      [&] {
        choreo::document::codegen::GetCodeGenerator(
            choreo::document::CodeGenLanguage::Python)
            .WriteFiles(workspace.project, project, Trajectories(), {});
      },
      "A generator accepted another language's configuration");
  Require(Read(varsPath) == original,
          "A rejected generator changed an existing output");

  project["codegen"]["genVars"] = false;
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(!fs::exists(varsPath) && fs::exists(trajectoriesPath),
          "Disabling C++ variables did not remove only its generated file");

  {
    std::ofstream file(varsPath);
    file << "user content";
  }
  project["codegen"]["genVars"] = true;
  Reject(
      [&] {
        codegen::WriteFiles(workspace.project, project, Trajectories(), {});
      },
      "C++ codegen overwrote a user-owned file");
  Require(Read(varsPath) == "user content",
          "C++ file ownership check modified a user-owned file");
}

void TestTypedCodegenInput() {
  using namespace wpilib::expression;
  choreo::document::Project project;
  project.uuid = "00000000-0000-4000-8000-000000000001";
  project.fieldId = "test";
  project.codegen = choreo::document::CodeGenConfig{};
  project.codegen->language = choreo::document::CodeGenLanguage::Cpp;
  project.codegen->root = "output";
  std::vector<VariableInfo> variables{
      {{"pose-id", "Field", "start", "", std::nullopt, std::nullopt},
       VariableType::pose,
       std::nullopt,
       wpi::math::Pose2d{}}};
  std::vector<const choreo::document::Trajectory*> trajectories;
  const choreo::document::codegen::EvaluatedDocument input{project, variables,
                                                           trajectories};
  using choreo::document::CodeGenLanguage;
  using choreo::document::codegen::GetCodeGenerator;
  Require(GetCodeGenerator(CodeGenLanguage::Cpp)
                      .RenderVariables(input, "frc::robot") ==
                  codegen::RenderVariables(input, "frc::robot") &&
              GetCodeGenerator(CodeGenLanguage::Java)
                      .RenderVariables(input, "frc.robot") ==
                  choreo::document::codegen::java::RenderVariables(
                      input, "frc.robot") &&
              GetCodeGenerator(CodeGenLanguage::Python)
                      .RenderVariables(input, "") ==
                  choreo::document::codegen::python::RenderVariables(input),
          "Generator interface did not select the correct renderer");
  Reject([&] { GetCodeGenerator(CodeGenLanguage::Unspecified); },
         "An unspecified generator language must be rejected");
  Require(
      codegen::RenderVariables(input, "frc::robot")
                  .find("wpi::math::Pose2d start") != std::string::npos &&
          choreo::document::codegen::java::RenderVariables(input, "frc.robot")
                  .find("Pose2d start") != std::string::npos &&
          choreo::document::codegen::python::RenderVariables(input).find(
              "start = _geometry.Pose2d") != std::string::npos,
      "Typed variables did not reach all language renderers");

  wpi::math::HolonomicSample start, middle, end;
  middle.time = wpi::units::second_t{2};
  end.time = wpi::units::second_t{5};
  choreo::document::TrajectoryOutput output;
  output.waypoints = {wpi::units::second_t{0}, wpi::units::second_t{5}};
  output.intervals = {2};
  output.splits = {0, 1};
  output.trajectory = std::optional{
      wpi::math::HolonomicTrajectory{std::vector{start, middle, end}}};
  choreo::document::Trajectory zulu, alpha;
  zulu.uuid = "00000000-0000-4000-8000-000000000002";
  zulu.name = "Zulu";
  zulu.output = output;
  alpha.uuid = "00000000-0000-4000-8000-000000000003";
  alpha.name = "Alpha";
  alpha.output = output;
  trajectories = {&zulu, &alpha};
  const choreo::document::codegen::EvaluatedDocument trajectoryInput{
      project, variables, trajectories};
  const auto text =
      codegen::RenderTrajectories(trajectoryInput, "frc::robot", false, "");
  Require(GetCodeGenerator(CodeGenLanguage::Cpp)
                  .RenderTrajectories(trajectoryInput, "frc::robot", false,
                                      "") == text,
          "Generator interface did not render trajectory metadata");
  Require(text.find("Metadata Alpha{") < text.find("Metadata Zulu{") &&
              text.find("Alpha_1") != std::string::npos &&
              text.find("3.0") != std::string::npos,
          "Typed trajectories did not preserve ordering and split duration");
  trajectories.clear();

  variables.push_back(variables.front());
  const choreo::document::codegen::EvaluatedDocument duplicate{
      project, variables, trajectories};
  Reject([&] { codegen::RenderVariables(duplicate, "frc::robot"); },
         "Duplicate typed variable IDs must be rejected");
  variables.pop_back();
  trajectories.push_back(nullptr);
  const choreo::document::codegen::EvaluatedDocument nullTrajectory{
      project, variables, trajectories};
  Reject([&] { choreo::document::codegen::WriteFiles({}, nullTrajectory, {}); },
         "Null typed trajectory pointers must be rejected");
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
    TestTypedCodegenInput();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "C++ code generation test failed: " << error.what() << '\n';
    return 1;
  }
}
