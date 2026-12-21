// Copyright (c) Choreo contributors

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

#include "../common.hpp"
#include "choreo/document/codegen/cpp.hpp"

namespace choreo::document::codegen::cpp {
namespace {

using Json = wpi::util::json;
using ::choreo::document::codegen::detail::NamespaceNode;
using ::choreo::document::codegen::detail::RequireIdentifier;

std::string Quantity(const Json& variable) {
  std::map<std::string, int> powers;
  for (const auto& [name, exponent] : variable.at("dimension").get_object()) {
    if (exponent.get_int() != 0) {
      powers.emplace(name, static_cast<int>(exponent.get_int()));
    }
  }
  using Dimension = std::map<std::string, int>;
  static const std::map<Dimension, std::string> units{
      {{{"meter", 1}}, "meter_t"},
      {{{"meter", 1}, {"second", -1}}, "meters_per_second_t"},
      {{{"meter", 1}, {"second", -2}}, "meters_per_second_squared_t"},
      {{{"radian", 1}}, "radian_t"},
      {{{"radian", 1}, {"second", -1}}, "radians_per_second_t"},
      {{{"radian", 1}, {"second", -2}}, "radians_per_second_squared_t"},
      {{{"second", 1}}, "second_t"},
      {{{"kilogram", 1}}, "kilogram_t"},
      {{{"ampere", 1}}, "ampere_t"},
      {{{"kilogram", 1}, {"meter", 2}, {"second", -2}}, "newton_meter_t"},
      {{{"kilogram", 1}, {"meter", 2}}, "kilogram_square_meter_t"}};
  const auto number = ::choreo::document::codegen::detail::Number(
      variable.at("value").get_number());
  if (powers.empty()) {
    return "double{" + number + "}";
  }
  if (powers ==
      Dimension{
          {"kilogram", 1}, {"meter", 2}, {"second", -2}, {"ampere", -1}}) {
    return "wpi::units::newton_meter_t{" + number +
           "} / wpi::units::ampere_t{1.0}";
  }
  if (powers == Dimension{{"kilogram", 1},
                          {"meter", 2},
                          {"second", -2},
                          {"ampere", -1},
                          {"radian", -1}}) {
    return "wpi::units::volt_t{" + number +
           "} / wpi::units::radians_per_second_t{1.0}";
  }
  const auto found = units.find(powers);
  if (found == units.end()) {
    throw std::invalid_argument("Unsupported dimension for variable " +
                                variable.at("name").get_string());
  }
  return "wpi::units::" + found->second + "{" + number + "}";
}

std::string Translation(const Json& value) {
  return "wpi::math::Translation2d{wpi::units::meter_t{" +
         ::choreo::document::codegen::detail::Number(
             value.at("x").get_number()) +
         "}, wpi::units::meter_t{" +
         ::choreo::document::codegen::detail::Number(
             value.at("y").get_number()) +
         "}}";
}

std::string Rotation(const Json& value) {
  return "wpi::math::Rotation2d{wpi::units::radian_t{" +
         ::choreo::document::codegen::detail::Number(
             value.at("radians").get_number()) +
         "}}";
}

std::string Pose(const Json& value) {
  const auto& translation = value.at("translation");
  return "wpi::math::Pose2d{" + Translation(translation) + ", " +
         Rotation(value.at("rotation")) + "}";
}

std::pair<std::string, std::string> VariableDefinition(const Json& variable) {
  const auto type = variable.at("type").get_string();
  const auto& value = variable.at("value");
  if (type == "Quantity") {
    std::map<std::string, int> powers;
    for (const auto& [name, exponent] : variable.at("dimension").get_object()) {
      if (exponent.get_int() != 0) {
        powers.emplace(name, static_cast<int>(exponent.get_int()));
      }
    }
    const auto expression = Quantity(variable);
    if (powers.empty()) {
      return {"double", expression};
    }
    if (powers == std::map<std::string, int>{{"kilogram", 1},
                                             {"meter", 2},
                                             {"second", -2},
                                             {"ampere", -1}} ||
        powers == std::map<std::string, int>{{"kilogram", 1},
                                             {"meter", 2},
                                             {"second", -2},
                                             {"ampere", -1},
                                             {"radian", -1}}) {
      return {"auto", expression};
    }
    return {expression.substr(0, expression.find('{')), expression};
  }
  if (type == "Pose2d") {
    return {"wpi::math::Pose2d", Pose(value)};
  }
  if (type == "Translation2d") {
    return {"wpi::math::Translation2d", Translation(value)};
  }
  if (type == "Rotation2d") {
    return {"wpi::math::Rotation2d", Rotation(value)};
  }
  if (type == "Transform2d") {
    return {"wpi::math::Transform2d",
            "wpi::math::Transform2d{" + Translation(value.at("translation")) +
                ", " + Rotation(value.at("rotation")) + "}"};
  }
  if (type == "Rectangle2d" || type == "Ellipse2d") {
    const auto x = type == "Rectangle2d" ? "xWidth" : "xSemiAxis";
    const auto y = type == "Rectangle2d" ? "yWidth" : "ySemiAxis";
    const auto shape = type == "Rectangle2d" ? "Rectangle2d" : "Ellipse2d";
    return {std::string{"wpi::math::"} + shape,
            std::string{"wpi::math::"} + shape + "{" +
                Pose(value.at("center")) + ", wpi::units::meter_t{" +
                ::choreo::document::codegen::detail::Number(
                    value.at(x).get_number()) +
                "}, wpi::units::meter_t{" +
                ::choreo::document::codegen::detail::Number(
                    value.at(y).get_number()) +
                "}}"};
  }
  if (type == "Polygon2d") {
    std::string vertices;
    for (const auto& vertex : value.at("vertices").get_array()) {
      if (!vertices.empty()) {
        vertices += ", ";
      }
      vertices += Translation(vertex);
    }
    return {"std::vector<wpi::math::Translation2d>",
            "std::vector<wpi::math::Translation2d>{" + vertices + "}"};
  }
  throw std::invalid_argument("Unsupported variable type: " + type);
}

void ValidateNamespace(const NamespaceNode& scope,
                       std::vector<std::string> parents, bool root = false) {
  if (root && (scope.definitions.contains("ChoreoTraj") ||
               scope.children.contains("ChoreoTraj"))) {
    throw std::invalid_argument("ChoreoTraj conflicts with generated code");
  }
  for (const auto& [name, child] : scope.children) {
    if (scope.definitions.contains(name) ||
        std::find(parents.begin(), parents.end(), name) != parents.end()) {
      throw std::invalid_argument("Namespace conflicts with generated C++: " +
                                  name);
    }
    auto nested = parents;
    nested.push_back(name);
    ValidateNamespace(child, std::move(nested));
  }
}

void RenderNamespace(const NamespaceNode& scope, std::size_t indent,
                     std::string& output) {
  const std::string padding(indent, ' ');
  for (const auto& [name, variable] : scope.definitions) {
    const auto [type, value] = VariableDefinition(variable);
    output +=
        padding + "inline const " + type + " " + name + " = " + value + ";\n";
  }
  for (const auto& [name, child] : scope.children) {
    output += padding + "namespace " + name + " {\n";
    RenderNamespace(child, indent + 2, output);
    output += padding + "}\n";
  }
}

std::string NamespaceParts(std::string_view nameSpace) {
  std::string result;
  std::size_t start = 0;
  while (start < nameSpace.size()) {
    const auto end = nameSpace.find("::", start);
    const auto part = nameSpace.substr(start, end - start);
    RequireIdentifier(part);
    if (!result.empty()) {
      result += "::";
    }
    result += part;
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 2;
  }
  if (result.empty() || result.size() != nameSpace.size()) {
    throw std::invalid_argument("Invalid C++ namespace: " +
                                std::string{nameSpace});
  }
  return result;
}

std::string Includes() {
  return R"(#include <array>
#include <optional>
#include <string_view>
#include <vector>

#include <wpi/math/geometry/Pose2d.hpp>
#include <wpi/math/geometry/Rotation2d.hpp>
#include <wpi/math/geometry/Transform2d.hpp>
#include <wpi/math/geometry/Translation2d.hpp>
#include <wpi/math/shape/Ellipse2d.hpp>
#include <wpi/math/shape/Rectangle2d.hpp>
#include <wpi/units/acceleration.hpp>
#include <wpi/units/angle.hpp>
#include <wpi/units/angular_acceleration.hpp>
#include <wpi/units/angular_velocity.hpp>
#include <wpi/units/current.hpp>
#include <wpi/units/length.hpp>
#include <wpi/units/mass.hpp>
#include <wpi/units/moment_of_inertia.hpp>
#include <wpi/units/time.hpp>
#include <wpi/units/torque.hpp>
#include <wpi/units/velocity.hpp>
#include <wpi/units/voltage.hpp>

)";
}

}  // namespace

std::string RenderVariables(const Json& project, std::string_view nameSpace) {
  auto root =
      ::choreo::document::codegen::detail::GetVariableNamespaces(project);
  ValidateNamespace(root, {}, true);
  const auto qualifiedNamespace = NamespaceParts(nameSpace);
  std::string output =
      "// Generated by Choreo; do not edit.\n#pragma once\n\n" + Includes();
  output += "namespace " + qualifiedNamespace + " {\n";
  RenderNamespace(root, 2, output);
  return output + "}  // namespace " + qualifiedNamespace + "\n";
}

std::string RenderTrajectories(const Json& trajectories,
                               std::string_view nameSpace, bool useChoreoLib,
                               std::string_view driveType) {
  const auto qualifiedNamespace = NamespaceParts(nameSpace);
  auto entries =
      ::choreo::document::codegen::detail::GetTrajectoryMetadata(trajectories);
  std::set<std::string> fields;
  static const std::set<std::string> reserved{"Metadata", "ALL_TRAJECTORIES",
                                              "FindTrajectory"};
  for (const auto& entry : entries) {
    const auto field = entry.segment
                           ? entry.name + "_" + std::to_string(*entry.segment)
                           : entry.name;
    if (reserved.contains(field) || !fields.insert(field).second) {
      throw std::invalid_argument(
          "Trajectory name conflicts with generated C++: " + field);
    }
  }
  std::string output =
      "// Generated by Choreo; do not edit.\n#pragma once\n\n" + Includes();
  if (useChoreoLib) {
    if (driveType != "Differential" && driveType != "Swerve" &&
        driveType != "Mecanum") {
      throw std::invalid_argument(
          "ChoreoLib trajectory helpers require a supported drive type");
    }
    output += "#include <choreo/Choreo.hpp>\n\n";
  }
  output += "namespace " + qualifiedNamespace + " {\nnamespace ChoreoTraj {\n";
  output += R"(struct Metadata {
  std::string_view name;
  std::string_view key;
  std::optional<int> segment;
  double totalTimeSecs;
  wpi::math::Pose2d initialPoseBlue;
  wpi::math::Pose2d endPoseBlue;
)";
  if (useChoreoLib) {
    const auto sample = driveType == "Differential"
                            ? "choreo::DifferentialSample"
                            : "choreo::SwerveSample";
    output +=
        "  std::optional<choreo::Trajectory<" + std::string{sample} +
        ">> Load() const {\n"
        "    using Sample = " +
        std::string{sample} +
        ";\n"
        "    if (segment) {\n"
        "      return choreo::Choreo::TrajectoryCache<Sample>::LoadTrajectory("
        "name, *segment);\n"
        "    }\n"
        "    return choreo::Choreo::TrajectoryCache<Sample>::LoadTrajectory("
        "name);\n"
        "  }\n";
  }
  output += "};\n";
  for (const auto& entry : entries) {
    const auto field = entry.segment
                           ? entry.name + "_" + std::to_string(*entry.segment)
                           : entry.name;
    const auto segment =
        entry.segment
            ? "std::optional<int>{" + std::to_string(*entry.segment) + "}"
            : "std::nullopt";
    output += "inline const Metadata " + field + "{\"" + entry.name + "\", \"" +
              field + "\", " + segment + ", " +
              ::choreo::document::codegen::detail::Number(entry.duration) +
              ", " + Pose(entry.initialPose) + ", " + Pose(entry.endPose) +
              "};\n";
  }
  output += "inline const std::array<Metadata, " +
            std::to_string(entries.size()) + "> ALL_TRAJECTORIES{{";
  for (std::size_t index = 0; index < entries.size(); ++index) {
    const auto& entry = entries[index];
    output += index == 0 ? "\n    " : ",\n    ";
    output += entry.segment ? entry.name + "_" + std::to_string(*entry.segment)
                            : entry.name;
  }
  if (!entries.empty()) {
    output += "\n";
  }
  output +=
      "}};\ninline const Metadata* FindTrajectory(std::string_view key) {\n"
      "  for (const auto& trajectory : ALL_TRAJECTORIES) {\n"
      "    if (trajectory.key == key) {\n"
      "      return &trajectory;\n"
      "    }\n"
      "  }\n"
      "  return nullptr;\n"
      "}\n}  // namespace ChoreoTraj\n}  // namespace " +
      qualifiedNamespace + "\n";
  return output;
}

}  // namespace choreo::document::codegen::cpp
