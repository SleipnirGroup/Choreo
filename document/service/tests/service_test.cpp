// Copyright (c) Choreo contributors

#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>

#include <choreo/document/service.hpp>
#include <wpi/util/json.hpp>

namespace {
using Json = wpi::util::json;

void Require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

Json Request(choreo::document::DocumentService& service, const char* method,
             Json params = Json::object()) {
  const auto request = Json::object("jsonrpc", "2.0", "id", 1, "method", method,
                                    "params", std::move(params));
  Json response;
  service.Receive(request.to_string(),
                  [&](const Json& value) { response = value; });
  return response;
}

constexpr auto kConfig = R"(
length: Length = 2 m;
namespace config {
  mass: Mass = 5 kg;
  inertia: MoI = 3 kg*m^2;
  gearing: Number = 6;
  radius: Length = 0.05 m;
  cof: Number = 1;
  bumpers: Polygon = [Translation(0 m, 0 m), Translation(1 m, 0 m),
                      Translation(0 m, 1 m)];
  namespace differential { trackwidth: Length = 0.5 m; }
  namespace motor {
    freeSpeed: AngVel = 60 RPM;
    stallTorque: Torque = 1 N*m;
    kT: KT = 0.02 N*m/A;
    k_V: KV = 0.02 V*s/rad;
    supplyLimit: Current = 40 A;
    statorLimit: Current = 60 A;
  }
}
)";
}  // namespace

int main() {
  choreo::document::DocumentService service;
  Require(Request(service, "choreo/evaluateConfig").contains("error"),
          "uninitialized service accepted a config request");
  Require(Request(service, "initialize").contains("result"),
          "initialize failed");
  auto set = Request(service, "expression/setVariableDocument",
                     Json::object("source", kConfig));
  Require(set.at("result").at("diagnostics").get_array().empty(),
          "valid document rejected");
  auto result = Request(service, "choreo/evaluateConfig");
  Require(result.contains("result"), "config materialization failed");
  const auto& config = result.at("result");
  Require(config.at("driveType").get_string() == "Differential" &&
              config.at("mass").get_number() == 5 &&
              std::abs(config.at("motor").at("freeSpeed").get_number() -
                       2 * std::numbers::pi) < 1e-9 &&
              config.at("differential").at("trackwidth").get_number() == 0.5,
          "incorrect evaluated config");
  const auto declarations = Request(service, "choreo/codegenDeclarations");
  const auto& entries = declarations.at("result").get_array();
  Require(entries.size() > 3 &&
              entries.at(0).at("kind").get_string() == "variable" &&
              entries.at(0).at("name").get_string() == "length" &&
              entries.at(1).at("kind").get_string() == "namespace" &&
              entries.at(1).at("path").get_string() == "config" &&
              entries.at(2).at("namespace").get_string() == "config" &&
              entries.at(2).at("name").get_string() == "mass",
          "code generation declarations did not preserve source order");

  auto trajectory = Json::parse_or_throw(R"json({
    "uuid":"00000000-0000-4000-8000-000000000002",
    "name":"Path","version":4,"config":null,"snapshot":null,"output":null,
    "params":{
      "targetDt":{"exp":"0.02 s","val":99},
      "waypoints":[
        {"uuid":"00000000-0000-4000-8000-000000000003",
         "pose":{"exp":"Pose(length, 0 m)","val":null},"intervals":4,
         "split":false,"fixTranslation":true,"fixHeading":true,"overrideIntervals":true},
        {"uuid":"00000000-0000-4000-8000-000000000004",
         "pose":{"exp":"Pose(0 m, 0 m)","val":null},"intervals":4,
         "split":false,"fixTranslation":true,"fixHeading":true,"overrideIntervals":true}
      ],
      "constraints":[{
        "uuid":"00000000-0000-4000-8000-000000000005",
        "from":"first","enabled":false,
        "data":{"type":"MaxLinearVelocity","max":{"exp":"invalid","val":null}}
      }]
    },
    "events":[{
      "uuid":"00000000-0000-4000-8000-000000000006",
      "name":"Event","enabled":false,
      "from":{"target":"first","targetTime":null,"offset":{"exp":"invalid","val":null}}
    }]
  })json");
  auto evaluated = Request(service, "choreo/evaluateGeneration",
                           Json::object("trajectory", trajectory));
  Require(evaluated.contains("result"), "generation evaluation failed");
  const auto& evaluated_trajectory = evaluated.at("result").at("trajectory");
  Require(
      evaluated_trajectory.at("params").at("targetDt").at("val").get_number() ==
              0.02 &&
          evaluated_trajectory.at("params")
                  .at("waypoints")
                  .at(0)
                  .at("pose")
                  .at("val")
                  .at("translation")
                  .at("x")
                  .get_number() == 2 &&
          evaluated_trajectory.at("events")
              .at(0)
              .at("from")
              .at("offset")
              .at("val")
              .is_null(),
      "generation did not use evaluated values or preserve disabled drafts");
  trajectory["params"]["constraints"][0]["enabled"] = true;
  Require(Request(service, "choreo/evaluateGeneration",
                  Json::object("trajectory", trajectory))
              .contains("error"),
          "invalid enabled constraint allowed generation");

  set = Request(service, "expression/setVariableDocument",
                Json::object("source", std::string{kConfig} +
                                           "broken: Length = missing;"));
  Require(!set.at("result").at("diagnostics").get_array().empty(),
          "invalid draft was not diagnosed");
  Require(Request(service, "choreo/evaluateConfig").contains("error"),
          "invalid current draft allowed config materialization");
  Require(Request(service, "choreo/codegenDeclarations").contains("error"),
          "invalid current draft allowed code generation declarations");
  auto analysis = Request(service, "expression/analyze",
                          Json::object("expression", "length"));
  Require(analysis.at("result").at("status").get_string() == "valid",
          "invalid draft replaced the last published expression context");

  std::string invalid_config{kConfig};
  invalid_config.replace(invalid_config.find("5 kg"), 4, "-5 kg");
  set = Request(service, "expression/setVariableDocument",
                Json::object("source", invalid_config));
  Require(set.at("result").at("diagnostics").get_array().empty(),
          "valid expressions with invalid config were rejected");
  Require(Request(service, "choreo/evaluateConfig").contains("error"),
          "invalid config was materialized");
  Require(Request(service, "choreo/codegenDeclarations").contains("result"),
          "invalid robot config blocked variable declarations");

  std::string missing_mass{kConfig};
  const std::string mass = "mass: Mass = 5 kg;";
  missing_mass.replace(missing_mass.find(mass), mass.size(), "// " + mass);
  set = Request(service, "expression/setVariableDocument",
                Json::object("source", missing_mass));
  Require(set.at("result").at("diagnostics").get_array().empty(),
          "commented config declaration should not be a syntax error");
  const auto missing_config = Request(service, "choreo/evaluateConfig");
  Require(missing_config.at("error").at("message").get_string().find(
              "config.mass") != std::string::npos,
          "missing mass declaration was not reported");

  std::string swerve{kConfig};
  const std::string differential =
      "namespace differential { trackwidth: Length = 0.5 m; }";
  swerve.replace(
      swerve.find(differential), differential.size(),
      "namespace swerve { positions: Polygon = [Translation(1 m, 1 m), "
      "Translation(1 m, -1 m), Translation(-1 m, 0 m)]; }");
  set = Request(service, "expression/setVariableDocument",
                Json::object("source", swerve));
  Require(set.at("result").at("diagnostics").get_array().empty(),
          "swerve document rejected");
  Require(Request(service, "choreo/evaluateConfig")
                  .at("result")
                  .at("driveType")
                  .get_string() == "Swerve",
          "swerve config was not materialized");

  std::string mecanum{kConfig};
  mecanum.replace(mecanum.find(differential), differential.size(),
                  "namespace mecanum { helper: Number = 1; }");
  set = Request(service, "expression/setVariableDocument",
                Json::object("source", mecanum));
  Require(set.at("result").at("diagnostics").get_array().empty(),
          "mecanum declarations should remain evaluable");
  const auto unsupported = Request(service, "choreo/evaluateConfig");
  Require(unsupported.at("error").at("message").get_string().find("mecanum") !=
              std::string::npos,
          "unsupported mecanum was not reported");

  set = Request(service, "expression/setVariableDocument",
                Json::object("source",
                             "namespace empty {} namespace group { a = 1; } "
                             "namespace group { b = 2; }"));
  Require(set.at("result").at("diagnostics").get_array().empty(),
          "reopened namespace document rejected");
  const auto reopened = Request(service, "choreo/codegenDeclarations");
  const auto& reopened_entries = reopened.at("result").get_array();
  Require(reopened_entries.size() == 4 &&
              reopened_entries.at(0).at("path").get_string() == "empty" &&
              reopened_entries.at(1).at("path").get_string() == "group" &&
              reopened_entries.at(2).at("name").get_string() == "a" &&
              reopened_entries.at(3).at("name").get_string() == "b",
          "empty or reopened namespaces were not preserved");
}
