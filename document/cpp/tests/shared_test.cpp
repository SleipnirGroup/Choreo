// Copyright (c) Choreo contributors

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include "choreo/document/document.hpp"
#include "choreo/document/robot_trajectory.hpp"

using wpi::util::json;

void Check(bool condition, const std::string& message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <typename Value>
bool RoundTrips(const json& input) {
  return json::parse_or_throw(json{input.get<Value>()}.to_string()) ==
         json::parse_or_throw(input.to_string());
}

template <typename Value>
void Rejects(const json& input) {
  try {
    input.get<Value>();
  } catch (const std::exception&) {
    return;
  }
  throw std::runtime_error("invalid document was accepted: " +
                           input.to_string());
}

int main(int argc, char** argv) {
  try {
    Check(argc == 2, "expected fixture output directory");
    auto project = json::parse_or_throw(R"({
      "uuid":"00000000-0000-4000-8000-000000000001","name":"Test","version":4,
      "fieldId":"test","variablesFile":"variables.chex","config":null,"codegen":null
    })");
    Check(RoundTrips<choreo::document::Project>(project),
          "project draft must round-trip nullable caches");
    auto invalid = project;
    invalid["variablesFile"] = "../outside.chex";
    Rejects<choreo::document::Project>(invalid);
    invalid = project;
    invalid["variablesFile"] = "variables.txt";
    Rejects<choreo::document::Project>(invalid);
    invalid = project;
    invalid["variables"] = json::object();
    Rejects<choreo::document::Project>(invalid);
    invalid = project;
    invalid["config"] = json::object();
    Rejects<choreo::document::Project>(invalid);
    auto config = json::parse_or_throw(R"({
      "driveType":"Swerve","mass":50,"inertia":5,"gearing":6,"radius":0.05,"cof":1,
      "wheels":{"swerve":{"positions":{"vertices":[
        {"x":1,"y":1},{"x":1,"y":-1},{"x":-1,"y":-1},{"x":-1,"y":1}]}}},
      "bumpers":{"vertices":[{"x":1,"y":1},{"x":1,"y":-1},{"x":-1,"y":-1},{"x":-1,"y":1}]},
      "motor":{"freeSpeed":600,"stallTorque":7,"kT":0.02,"kV":0.02,"supplyLimit":40,"statorLimit":80}
    })");
    Check(RoundTrips<choreo::document::RobotConfig>(config),
          "clockwise bumpers and wheel order must round-trip");
    invalid = config;
    invalid["driveType"] = "Differential";
    Rejects<choreo::document::RobotConfig>(invalid);
    invalid = config;
    invalid["wheels"]["differential"] = json::object("trackwidth", 0.6);
    Rejects<choreo::document::RobotConfig>(invalid);
    invalid = config;
    invalid["mass"] = 0;
    Rejects<choreo::document::RobotConfig>(invalid);
    invalid = config;
    invalid["bumpers"]["vertices"][2] = json::object("x", 0.5, "y", 0.5);
    Rejects<choreo::document::RobotConfig>(invalid);
    auto differential = config;
    differential["driveType"] = "Differential";
    differential["wheels"] =
        json::object("differential", json::object("trackwidth", 0.6));
    Check(RoundTrips<choreo::document::RobotConfig>(differential),
          "differential config must round-trip");
    auto mecanum = config;
    mecanum["driveType"] = "Mecanum";
    const auto pose = json::parse_or_throw(
        R"({"translation":{"x":0,"y":0},"rotation":{"radians":0}})");
    mecanum["wheels"] = json::object(
        "mecanum",
        json::object("positions",
                     json::object("center", pose, "xWidth", 1, "yWidth", 0.6)));
    Check(RoundTrips<choreo::document::RobotConfig>(mecanum),
          "mecanum config must preserve rectangle representation");
    invalid = mecanum;
    invalid["wheels"]["mecanum"]["positions"]["xWidth"] = 0;
    Rejects<choreo::document::RobotConfig>(invalid);
    project["config"] = config;
    project["codegen"] =
        json::object("root", "../src/main/java", "language", "Java", "genVars",
                     true, "genTrajData", false);
    Check(RoundTrips<choreo::document::Project>(project),
          "evaluated config and codegen must round-trip");

    auto waypoint = json::parse_or_throw(R"({
      "uuid":"00000000-0000-4000-8000-000000000003",
      "pose":{"exp":"invalid","val":null},"intervals":0,
      "split":false,"fixTranslation":true,"fixHeading":true,"overrideIntervals":false
    })");
    Check(RoundTrips<choreo::document::Waypoint>(waypoint),
          "invalid expression drafts must preserve null values");
    invalid = waypoint;
    invalid["pose"]["dimension"] = "Pose";
    Rejects<choreo::document::Waypoint>(invalid);
    invalid = waypoint;
    invalid["pose"].erase("val");
    Rejects<choreo::document::Waypoint>(invalid);
    auto params = json::object("waypoints", std::vector<json>{waypoint},
                               "constraints", json::array(), "targetDt",
                               json::object("exp", "0.02 s", "val", nullptr));
    auto trajectory = json::object(
        "uuid", "00000000-0000-4000-8000-000000000002", "name", "Path",
        "version", 4, "config", nullptr, "snapshot", nullptr, "params", params,
        "output", nullptr, "events", json::array());
    Check(RoundTrips<choreo::document::Trajectory>(trajectory),
          "incomplete trajectory drafts must round-trip");
    waypoint["pose"] = json::object("exp", "Pose(0 m, 0 m)", "val", pose);
    params["waypoints"] = std::vector<json>{waypoint, waypoint};
    params["waypoints"][1]["uuid"] = "00000000-0000-4000-8000-000000000004";
    params["targetDt"]["val"] = 0.02;
    const auto point = json::object(
        "uuid", "00000000-0000-4000-8000-000000000005", "from", "first",
        "enabled", true, "data",
        json::object("type", "PointAt", "target",
                     json::object("exp", "Translation(1 m, 0 m)", "val",
                                  json::object("x", 1, "y", 0)),
                     "heading",
                     json::object("exp", "Rotation(0 deg)", "val",
                                  json::object("radians", 0)),
                     "tolerance", json::object("exp", "1 deg", "val", 0.02)));
    params["constraints"] = std::vector<json>{point};
    Check(RoundTrips<choreo::document::Constraint>(point),
          "PointAt must use target translation and local heading");
    invalid = point;
    invalid["data"]["flip"] = true;
    Rejects<choreo::document::Constraint>(invalid);
    invalid = point;
    invalid["data"] = json::object("type", "KeepInCircle");
    Rejects<choreo::document::Constraint>(invalid);
    const auto velocity = json::object("vx", 0, "vy", 0, "omega", 0);
    const auto acceleration = json::object("ax", 0, "ay", 0, "alpha", 0);
    auto sample = json::object("time", 0, "pose", pose, "velocity", velocity,
                               "acceleration", acceleration);
    auto end = sample;
    end["time"] = 1;
    auto output = json::object(
        "sampleType", "Holonomic", "waypoints", std::vector<double>{0, 1},
        "intervals", std::vector<int>{1}, "splits", std::vector<int>{0},
        "trajectory", json::object("samples", std::vector<json>{sample, end}));
    Check(RoundTrips<choreo::document::TrajectoryOutput>(output),
          "Holonomic output must retain generated intervals");
    invalid = output;
    invalid["sampleType"] = "Swerve";
    Rejects<choreo::document::TrajectoryOutput>(invalid);
    invalid = output;
    invalid["intervals"] = std::vector<int>{0};
    Rejects<choreo::document::TrajectoryOutput>(invalid);
    invalid = output;
    invalid["intervals"] = json::array();
    Rejects<choreo::document::TrajectoryOutput>(invalid);
    trajectory["params"] = params;
    trajectory["snapshot"] = params;
    trajectory["config"] = config;
    trajectory["output"] = output;
    const auto marker =
        json::object("uuid", "00000000-0000-4000-8000-000000000006", "name",
                     "Intake", "enabled", false, "from",
                     json::object("target", "first", "targetTime", 0, "offset",
                                  json::object("exp", "0 s", "val", 0)));
    trajectory["events"] = std::vector<json>{marker};
    Check(RoundTrips<choreo::document::Trajectory>(trajectory),
          "generated trajectory must round-trip");
    Check(choreo::document::LoadRobotTrajectory(trajectory.to_string())
              .events.empty(),
          "disabled markers must not trigger");
    invalid = marker;
    invalid["name"] = " Intake";
    Rejects<choreo::document::EventMarker>(invalid);
    invalid = marker;
    invalid["event"] = json::object();
    Rejects<choreo::document::EventMarker>(invalid);
    std::ofstream{std::filesystem::path{argv[1]} / "schema-project.json"}
        << project.to_string();
    std::ofstream{std::filesystem::path{argv[1]} / "schema-trajectory.json"}
        << trajectory.to_string();
    std::cout << "Document v4 round trips and invalid input checks passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
