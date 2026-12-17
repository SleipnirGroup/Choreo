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
#include "choreo/document/codegen/python.hpp"

namespace choreo::document::codegen::python {
namespace {

using Json = wpi::util::json;
using ::choreo::document::codegen::detail::NamespaceNode;
using ::choreo::document::codegen::detail::RequireIdentifier;

std::string Number(const Json& value, std::string_view key) {
  return ::choreo::document::codegen::detail::Number(
      value.at(key).get_number());
}

std::string Translation(const Json& value) {
  return "_geometry.Translation2d(" + Number(value, "x") + ", " +
         Number(value, "y") + ")";
}

std::string Rotation(const Json& value) {
  return "_geometry.Rotation2d(" + Number(value, "radians") + ")";
}

std::string Pose(const Json& value) {
  const auto& translation = value.at("translation");
  return "_geometry.Pose2d(" + Number(translation, "x") + ", " +
         Number(translation, "y") + ", " + Rotation(value.at("rotation")) + ")";
}

std::pair<std::string, std::string> VariableDefinition(const Json& variable) {
  const auto type = variable.at("type").get_string();
  const auto& value = variable.at("value");
  if (type == "Quantity") {
    return {"float",
            ::choreo::document::codegen::detail::Number(value.get_number())};
  }
  if (type == "Pose2d") {
    return {type, Pose(value)};
  }
  if (type == "Translation2d") {
    return {type, Translation(value)};
  }
  if (type == "Rotation2d") {
    return {type, Rotation(value)};
  }
  if (type == "Transform2d") {
    return {type, "_geometry.Transform2d(" +
                      Translation(value.at("translation")) + ", " +
                      Rotation(value.at("rotation")) + ")"};
  }
  if (type == "Rectangle2d" || type == "Ellipse2d") {
    const auto x = type == "Rectangle2d" ? "xWidth" : "xSemiAxis";
    const auto y = type == "Rectangle2d" ? "yWidth" : "ySemiAxis";
    return {"_geometry." + type,
            "_geometry." + type + "(" + Pose(value.at("center")) + ", " +
                Number(value, x) + ", " + Number(value, y) + ")"};
  }
  if (type == "Polygon2d") {
    std::string vertices;
    for (const auto& vertex : value.at("vertices").get_array()) {
      if (!vertices.empty()) {
        vertices += ", ";
      }
      vertices += Translation(vertex);
    }
    return {"list[_geometry.Translation2d]", "[" + vertices + "]"};
  }
  throw std::invalid_argument("Unsupported variable type: " + type);
}

void ValidateNamespace(const NamespaceNode& scope,
                       std::vector<std::string> parents) {
  for (const auto& [name, child] : scope.children) {
    if (scope.definitions.contains(name) ||
        std::find(parents.begin(), parents.end(), name) != parents.end()) {
      throw std::invalid_argument(
          "Namespace conflicts with generated Python: " + name);
    }
    auto nested = parents;
    nested.push_back(name);
    ValidateNamespace(child, std::move(nested));
  }
}

void RenderNamespace(const NamespaceNode& scope, std::size_t indent,
                     std::string& output) {
  const std::string padding(indent, ' ');
  bool empty = true;
  for (const auto& [name, variable] : scope.definitions) {
    const auto [type, value] = VariableDefinition(variable);
    output += padding + name + " = " + value + "\n";
    empty = false;
  }
  for (const auto& [name, child] : scope.children) {
    output += padding + "class " + name + ":\n";
    const auto before = output.size();
    RenderNamespace(child, indent + 4, output);
    if (before == output.size()) {
      output += padding + "    pass\n";
    }
    empty = false;
  }
  if (empty) {
    output += padding + "pass\n";
  }
}

std::string TrajectoryField(const detail::TrajectoryMetadata& entry) {
  return entry.segment ? entry.name + "_" + std::to_string(*entry.segment)
                       : entry.name;
}

std::vector<std::string> NamespaceParts(std::string_view nameSpace) {
  std::vector<std::string> parts;
  for (std::size_t start = 0; start < nameSpace.size();) {
    const auto end = nameSpace.find('.', start);
    const auto part = nameSpace.substr(start, end - start);
    RequireIdentifier(part);
    parts.emplace_back(part);
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1;
    if (start == nameSpace.size()) {
      throw std::invalid_argument("Empty namespace component");
    }
  }
  return parts;
}

std::size_t RenderNamespaceOpen(const std::vector<std::string>& parts,
                                std::string& output) {
  std::size_t indent = 0;
  for (const auto& part : parts) {
    output += std::string(indent, ' ') + "class " + part + ":\n";
    indent += 4;
  }
  return indent;
}

}  // namespace

std::string RenderVariables(const Json& project, std::string_view nameSpace) {
  auto root =
      ::choreo::document::codegen::detail::GetVariableNamespaces(project);
  ValidateNamespace(root, {});
  std::string output =
      "# Generated by Choreo; do not edit.\n"
      "import wpimath.geometry as _geometry\n\n";
  const auto indent = RenderNamespaceOpen(NamespaceParts(nameSpace), output);
  output += std::string(indent, ' ') + "class ChoreoVars:\n";
  RenderNamespace(root, indent + 4, output);
  return output;
}

std::string RenderTrajectories(const Json& trajectories, bool useChoreoLib,
                               std::string_view driveType,
                               std::string_view nameSpace) {
  const auto entries =
      ::choreo::document::codegen::detail::GetTrajectoryMetadata(trajectories);
  std::set<std::string> fields;
  static const std::set<std::string> reserved{"ALL_TRAJECTORIES", "Metadata",
                                              "TrajectoryMetadata"};
  for (const auto& entry : entries) {
    const auto field = TrajectoryField(entry);
    if (reserved.contains(field) || !fields.insert(field).second) {
      throw std::invalid_argument(
          "Trajectory name conflicts with generated Python: " + field);
    }
  }
  std::string output =
      "# Generated by Choreo; do not edit.\n"
      "from dataclasses import dataclass\n"
      "from typing import Optional\n"
      "import wpimath.geometry as _geometry\n";
  if (useChoreoLib) {
    if (driveType != "Differential" && driveType != "Swerve" &&
        driveType != "Mecanum") {
      throw std::invalid_argument(
          "ChoreoLib trajectory helpers require a supported drive type");
    }
    output += "import choreo as _choreo\n";
  }
  output += R"(
@dataclass(frozen=True)
class _TrajectoryMetadata:
    name: str
    key: str
    segment: Optional[int]
    total_time_secs: float
    initial_pose_blue: _geometry.Pose2d
    end_pose_blue: _geometry.Pose2d
)";
  if (useChoreoLib) {
    const auto loader = driveType == "Differential"
                            ? "load_differential_trajectory"
                            : "load_swerve_trajectory";
    output +=
        "\n    def load_trajectory(self):\n"
        "        return _choreo." +
        std::string{loader} + "(self.name)\n";
  }
  output += "\n\n";
  const auto indent = RenderNamespaceOpen(NamespaceParts(nameSpace), output);
  output += std::string(indent, ' ') + "class ChoreoTraj:\n";
  if (entries.empty()) {
    output += std::string(indent + 4, ' ') + "ALL_TRAJECTORIES = {}\n";
    return output;
  }
  for (const auto& entry : entries) {
    const auto field = TrajectoryField(entry);
    const auto segment =
        entry.segment ? std::to_string(*entry.segment) : "None";
    output +=
        std::string(indent + 4, ' ') + field + " = _TrajectoryMetadata(\n" +
        std::string(indent + 8, ' ') + "name=\"" + entry.name + "\", key=\"" +
        field + "\", segment=" + segment + ",\n" +
        std::string(indent + 8, ' ') + "total_time_secs=" +
        ::choreo::document::codegen::detail::Number(entry.duration) + ",\n" +
        std::string(indent + 8, ' ') +
        "initial_pose_blue=" + Pose(entry.initialPose) + ",\n" +
        std::string(indent + 8, ' ') + "end_pose_blue=" + Pose(entry.endPose) +
        ",\n" + std::string(indent + 4, ' ') + ")\n";
  }
  output += "\n" + std::string(indent + 4, ' ') + "ALL_TRAJECTORIES = {\n";
  for (const auto& entry : entries) {
    const auto field = TrajectoryField(entry);
    output +=
        std::string(indent + 8, ' ') + "\"" + field + "\": " + field + ",\n";
  }
  output += std::string(indent + 4, ' ') + "}\n";
  return output;
}

}  // namespace choreo::document::codegen::python
