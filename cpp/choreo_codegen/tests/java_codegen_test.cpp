// Copyright (c) Choreo contributors

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "choreo/document/codegen/java.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

using wpi::util::json;
namespace fs = std::filesystem;
namespace codegen = choreo::document::codegen::java;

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
    "codegen": {"root": "../src/main/java/frc/robot", "language": "Java", "genVars": true,
                "genTrajData": true, "useChoreoLib": false},
    "variables": {"variables": {
      "v": {"name": "length", "namespacePath": "Field", "type": "Quantity",
            "dimension": {"meter": 1}, "value": 2.5},
      "p": {"name": "start", "namespacePath": "Field", "type": "Pose2d",
            "value": {"translation": {"x": 1, "y": 2},
                      "rotation": {"radians": 0}}}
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
           ("choreo-java-codegen-" +
            std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) {
      throw std::runtime_error("Cannot create isolated test directory");
    }
    project = root / "deploy";
    output = root / "src" / "main" / "java" / "frc" / "robot";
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
  Require(
      text.find("public static final Distance length = Units.Meters.of(2.5)") !=
          std::string::npos,
      "Distance variable did not preserve the evaluated value");
  Require(text.find("\n        public static final Pose2d start = new "
                    "Pose2d(1.0, 2.0, Rotation2d.fromRadians(0.0))") !=
                  std::string::npos &&
              text.find("class Poses") == std::string::npos,
          "Pose variable was not placed directly in its declared namespace");
  auto project = Project();
  project["variables"]["variables"]["p"]["namespacePath"] = "";
  Require(codegen::RenderVariables(project, "frc.robot")
                  .find("\n    public static final Pose2d start =") !=
              std::string::npos,
          "Root pose was not placed directly in ChoreoVars");
  project["variables"]["variables"]["p"]["namespacePath"] = "Poses";
  Require(codegen::RenderVariables(project, "frc.robot")
                  .find("class Poses {\n        public static final Pose2d "
                        "start =") != std::string::npos,
          "An explicit Poses namespace was not preserved");
}

void TestTrajectorySplits() {
  const auto text =
      codegen::RenderTrajectories(Trajectories(), "frc.robot", false);
  Require(text.find("ChoreoTraj Route$1") != std::string::npos &&
              text.find("OptionalInt.of(1),\n        3.0") != std::string::npos,
          "Split trajectory duration was incorrect");
  Require(text.find("import choreo.auto.AutoRoutine;") == std::string::npos,
          "Disabled ChoreoLib helpers were generated");
  const auto withHelpers =
      codegen::RenderTrajectories(Trajectories(), "frc.robot", true);
  Require(
      withHelpers.find("asAutoTraj(AutoRoutine routine)") != std::string::npos,
      "Enabled ChoreoLib helper was missing");
}

void TestGeometryVariables() {
  const auto project = json::parse_or_throw(R"({"variables":{"variables":{
    "a":{"name":"translation","namespacePath":"","type":"Translation2d","value":{"x":1,"y":2}},
    "b":{"name":"rotation","namespacePath":"","type":"Rotation2d","value":{"radians":0.5}},
    "c":{"name":"transform","namespacePath":"","type":"Transform2d","value":{"translation":{"x":1,"y":2},"rotation":{"radians":0.5}}},
    "e":{"name":"rectangle","namespacePath":"","type":"Rectangle2d","value":{"center":{"translation":{"x":1,"y":2},"rotation":{"radians":0.5}},"xWidth":3,"yWidth":4}},
    "f":{"name":"ellipse","namespacePath":"","type":"Ellipse2d","value":{"center":{"translation":{"x":1,"y":2},"rotation":{"radians":0.5}},"xSemiAxis":3,"ySemiAxis":4}},
    "g":{"name":"polygon","namespacePath":"","type":"Polygon2d","value":{"vertices":[{"x":1,"y":2},{"x":3,"y":4}]}}
  }}})");
  const auto text = codegen::RenderVariables(project, "frc.robot");
  for (const auto& expression :
       {"new Translation2d(1.0, 2.0)", "Rotation2d.fromRadians(0.5)",
        "new Transform2d(", "new Rectangle2d(", "new Ellipse2d(",
        "new Translation2d[] {new Translation2d(1.0, 2.0), new "
        "Translation2d(3.0, 4.0)}"}) {
    Require(text.find(expression) != std::string::npos,
            "A geometry variable was not rendered correctly");
  }
}

void TestQuantityDimensions() {
  const auto quantities = json::parse_or_throw(R"([
    [{"meter":1}, "Distance", "Meters"],
    [{"meter":1,"second":-1}, "LinearVelocity", "MetersPerSecond"],
    [{"meter":1,"second":-2}, "LinearAcceleration", "MetersPerSecondPerSecond"],
    [{"radian":1}, "Angle", "Radians"],
    [{"radian":1,"second":-1}, "AngularVelocity", "RadiansPerSecond"],
    [{"radian":1,"second":-2}, "AngularAcceleration", "RadiansPerSecondPerSecond"],
    [{"second":1}, "Time", "Seconds"],
    [{"kilogram":1}, "Mass", "Kilograms"],
    [{"kilogram":1,"meter":2,"second":-2}, "Torque", "NewtonMeters"],
    [{"kilogram":1,"meter":2}, "MomentOfInertia", "KilogramSquareMeters"]
  ])");
  for (const auto& quantity : quantities.get_array()) {
    auto project = Project();
    project["variables"]["variables"]["v"]["dimension"] = quantity.at(0);
    const auto text = codegen::RenderVariables(project, "frc.robot");
    const auto expected = quantity.at(1).get_string() + " length = Units." +
                          quantity.at(2).get_string() + ".of(2.5)";
    Require(text.find(expected) != std::string::npos,
            "A supported quantity dimension was not rendered correctly");
  }
}

void TestScopeCollisions() {
  auto project = Project();
  project["variables"]["variables"]["v"]["name"] = "Poses";
  Require(
      codegen::RenderVariables(project, "frc.robot").find("Distance Poses =") !=
          std::string::npos,
      "A non-pose variable named Poses should be allowed");
  project["variables"]["variables"]["p"]["name"] = "Poses";
  Reject([&] { codegen::RenderVariables(project, "frc.robot"); },
         "A pose and another variable cannot share a generated name");
  project = Project();
  project["variables"]["variables"]["v"]["namespacePath"] = "Field.Field";
  Reject([&] { codegen::RenderVariables(project, "frc.robot"); },
         "A namespace must not shadow its enclosing namespace");
}

void TestInvalidInputs() {
  auto project = Project();
  project["variables"]["variables"]["v"]["dimension"] =
      json::object("kelvin", 1);
  Reject([&] { codegen::RenderVariables(project, "frc.robot"); },
         "Unsupported dimensions must be rejected");
  auto trajectories = Trajectories();
  trajectories[0]["output"]["splits"] = json::array(0, 5);
  Reject([&] { codegen::RenderTrajectories(trajectories, "frc.robot", false); },
         "Out-of-range split indices must be rejected");
}

void TestInvalidTrajectoryNames() {
  for (const auto* name : {"name", "Map", "\xe8\xb7\xaf\xe5\xbe\x84"}) {
    auto trajectories = Trajectories();
    trajectories[0]["name"] = name;
    Reject(
        [&] { codegen::RenderTrajectories(trajectories, "frc.robot", false); },
        "Invalid or conflicting trajectory names must be rejected");
  }
  const auto trajectory = Trajectories().at(0);
  const auto duplicate = json::array(trajectory, trajectory);
  Reject([&] { codegen::RenderTrajectories(duplicate, "frc.robot", false); },
         "Duplicate trajectory names must be rejected");
}

void TestFiles() {
  Workspace workspace;
  auto project = Project();
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(
      Read(workspace.output / "ChoreoVars.java").find("package frc.robot;") !=
          std::string::npos,
      "Java package was not derived from the canonical folder");
  project["codegen"]["genVars"] = false;
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(!fs::exists(workspace.output / "ChoreoVars.java") &&
              fs::exists(workspace.output / "ChoreoTraj.java"),
          "Disabling variables must remove only the generated variables file");
  project["codegen"]["root"] = "";
  codegen::WriteFiles(workspace.project, project, Trajectories(),
                      {"../src/main/java/frc/robot"});
  Require(!fs::exists(workspace.output / "ChoreoTraj.java"),
          "Obsolete generated trajectory file was not removed");
}

void TestUserFileSafety() {
  Workspace workspace;
  const auto path = workspace.output / "ChoreoVars.java";
  {
    std::ofstream file(path);
    file << "user content";
  }
  Reject(
      [&] {
        codegen::WriteFiles(workspace.project, Project(), Trajectories(), {});
      },
      "An unrelated file must not be overwritten");
  Require(Read(path) == "user content" &&
              !fs::exists(workspace.output / "ChoreoTraj.java"),
          "File safety validation must occur before writing either output");
}

void TestIncompleteOwnershipMarker() {
  Workspace workspace;
  const auto path = workspace.output / "ChoreoVars.java";
  {
    std::ofstream file(path);
    file << "// spotless:off\nGenerated from Choreo";
  }
  const auto original = Read(path);
  Reject(
      [&] {
        codegen::WriteFiles(workspace.project, Project(), Trajectories(), {});
      },
      "Java codegen must reject incomplete ownership markers");
  Require(Read(path) == original,
          "Java codegen modified a file with an incomplete ownership marker");
}

void TestDisabledTrajectorySettings() {
  Workspace workspace;
  auto project = Project();
  project["codegen"]["genTrajData"] = false;
  project["codegen"]["useChoreoLib"] = "unused";
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(fs::exists(workspace.output / "ChoreoVars.java") &&
              !fs::exists(workspace.output / "ChoreoTraj.java"),
          "Disabled Java trajectory settings affected variable generation");
}

void TestJsonConfigDefaults() {
  Workspace workspace;
  auto project = Project();
  project["codegen"] =
      json::object("root", "../src/main/java/frc/robot", "language", "Java");
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(fs::exists(workspace.output / "ChoreoVars.java") &&
              fs::exists(workspace.output / "ChoreoTraj.java"),
          "Missing JSON settings did not use their existing defaults");

  project["codegen"] = json::object(
      "root", "../src/main/java/frc/robot", "language", "Java", "namespace",
      json{}, "genVars", json{}, "genTrajData", json{}, "useChoreoLib", json{});
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(fs::exists(workspace.output / "ChoreoVars.java") &&
              fs::exists(workspace.output / "ChoreoTraj.java") &&
              Read(workspace.output / "ChoreoVars.java")
                      .find("package frc.robot;") != std::string::npos,
          "Null JSON settings did not use their existing defaults");

  project["codegen"] =
      json::object("root", "", "language", "Java", "genVars", "unused",
                   "namespace", json::array("unused"));
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(fs::exists(workspace.output / "ChoreoVars.java"),
          "Inactive JSON settings changed existing output");
  project["codegen"] = json{};
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  Require(fs::exists(workspace.output / "ChoreoVars.java"),
          "A null JSON configuration changed existing output");
}

void TestObsoleteFileSafety() {
  Workspace workspace;
  auto project = Project();
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  const auto trajectoryPath = workspace.output / "ChoreoTraj.java";
  {
    std::ofstream file(trajectoryPath);
    file << "user content";
  }
  project["codegen"]["root"] = "";
  Reject(
      [&] {
        codegen::WriteFiles(workspace.project, project, Trajectories(),
                            {"../src/main/java/frc/robot"});
      },
      "An unrelated obsolete file must not be deleted");
  Require(Read(trajectoryPath) == "user content" &&
              fs::exists(workspace.output / "ChoreoVars.java"),
          "Cleanup must validate both files before deleting either");
}

void TestEquivalentRootIsPreserved() {
  Workspace workspace;
  const auto project = Project();
  codegen::WriteFiles(workspace.project, project, Trajectories(),
                      {"../src/main/java/frc/./robot"});
  Require(fs::exists(workspace.output / "ChoreoVars.java") &&
              fs::exists(workspace.output / "ChoreoTraj.java"),
          "Cleanup must preserve the current canonical output directory");
}

void TestObsoleteMixedLanguageFiles() {
  Workspace workspace;
  auto project = Project();
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  const auto cppPath = workspace.output / "ChoreoVars.hpp";
  {
    std::ofstream file(cppPath);
    file << "user content";
  }
  project["codegen"]["root"] = "";
  Reject(
      [&] {
        codegen::WriteFiles(workspace.project, project, Trajectories(),
                            {"../src/main/java/frc/robot"});
      },
      "Obsolete cleanup must reject unowned files from another language");
  Require(fs::exists(workspace.output / "ChoreoVars.java") &&
              Read(cppPath) == "user content",
          "Obsolete cleanup changed files before validating all languages");
  {
    std::ofstream file(cppPath);
    file << "// Generated by Choreo; do not edit.\n";
  }
  codegen::WriteFiles(workspace.project, project, Trajectories(),
                      {"../src/main/java/frc/robot"});
  Require(
      !fs::exists(workspace.output / "ChoreoVars.java") && !fs::exists(cppPath),
      "Obsolete cleanup did not remove owned files across languages");
}

void TestNamespaceAndLanguage() {
  Workspace workspace;
  auto project = Project();
  project["codegen"]["namespace"] = "frc.custom";
  codegen::WriteFiles(workspace.project, project, Trajectories(), {});
  const auto original = Read(workspace.output / "ChoreoVars.java");
  Require(original.find("package frc.custom;") != std::string::npos,
          "Explicit Java namespace was ignored");
  project["codegen"]["language"] = "Python";
  Reject(
      [&] {
        codegen::WriteFiles(workspace.project, project, Trajectories(), {});
      },
      "Unsupported language was accepted by Java codegen");
  Require(Read(workspace.output / "ChoreoVars.java") == original,
          "Unsupported language changed an existing generated file");
}

int main() {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  try {
    TestVariables();
    TestGeometryVariables();
    TestQuantityDimensions();
    TestScopeCollisions();
    TestTrajectorySplits();
    TestInvalidInputs();
    TestInvalidTrajectoryNames();
    TestFiles();
    TestUserFileSafety();
    TestIncompleteOwnershipMarker();
    TestDisabledTrajectorySettings();
    TestJsonConfigDefaults();
    TestObsoleteFileSafety();
    TestEquivalentRootIsPreserved();
    TestObsoleteMixedLanguageFiles();
    TestNamespaceAndLanguage();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Java code generation test failed: " << error.what() << '\n';
    return 1;
  }
}
