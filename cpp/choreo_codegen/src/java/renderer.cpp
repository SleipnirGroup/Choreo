// Copyright (c) Choreo contributors

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

#include "../common.hpp"
#include "../document_adapter.hpp"
#include "choreo/document/codegen/java.hpp"
#include "identifiers.hpp"

namespace choreo::document::codegen::java {
namespace {

using Json = wpi::util::json;
std::string Number(const Json& value, std::string_view key) {
  return detail::Number(value.at(key).get_number());
}

std::string Translation(const Json& value) {
  return "new Translation2d(" + Number(value, "x") + ", " + Number(value, "y") +
         ")";
}

std::string Rotation(const Json& value) {
  return "Rotation2d.fromRadians(" + Number(value, "radians") + ")";
}

std::string Pose(const Json& value) {
  const auto& translation = value.at("translation");
  return "new Pose2d(" + Number(translation, "x") + ", " +
         Number(translation, "y") + ", " + Rotation(value.at("rotation")) + ")";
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
    using Dimension = std::map<std::string, int>;
    static const std::map<Dimension, std::pair<std::string, std::string>> units{
        {{{"meter", 1}}, {"Distance", "Meters"}},
        {{{"meter", 1}, {"second", -1}}, {"LinearVelocity", "MetersPerSecond"}},
        {{{"meter", 1}, {"second", -2}},
         {"LinearAcceleration", "MetersPerSecondPerSecond"}},
        {{{"radian", 1}}, {"Angle", "Radians"}},
        {{{"radian", 1}, {"second", -1}},
         {"AngularVelocity", "RadiansPerSecond"}},
        {{{"radian", 1}, {"second", -2}},
         {"AngularAcceleration", "RadiansPerSecondPerSecond"}},
        {{{"second", 1}}, {"Time", "Seconds"}},
        {{{"kilogram", 1}}, {"Mass", "Kilograms"}},
        {{{"ampere", 1}}, {"Current", "Amps"}},
        {{{"kilogram", 1}, {"meter", 2}, {"second", -2}, {"ampere", -1}},
         {"Per<TorqueUnit, CurrentUnit>", "NewtonMeters.per(Units.Amps)"}},
        {{{"kilogram", 1},
          {"meter", 2},
          {"second", -2},
          {"ampere", -1},
          {"radian", -1}},
         {"Per<VoltageUnit, AngularVelocityUnit>",
          "Volts.per(Units.RadiansPerSecond)"}},
        {{{"kilogram", 1}, {"meter", 2}, {"second", -2}},
         {"Torque", "NewtonMeters"}},
        {{{"kilogram", 1}, {"meter", 2}},
         {"MomentOfInertia", "KilogramSquareMeters"}}};
    const auto number = detail::Number(value.get_number());
    if (powers.empty()) {
      return {"double", number};
    }
    const auto found = units.find(powers);
    if (found == units.end()) {
      throw std::invalid_argument("Unsupported dimension for variable " +
                                  variable.at("name").get_string());
    }
    return {found->second.first,
            "Units." + found->second.second + ".of(" + number + ")"};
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
    return {type, "new Transform2d(" + Translation(value.at("translation")) +
                      ", " + Rotation(value.at("rotation")) + ")"};
  }
  if (type == "Rectangle2d" || type == "Ellipse2d") {
    const auto x = type == "Rectangle2d" ? "xWidth" : "xSemiAxis";
    const auto y = type == "Rectangle2d" ? "yWidth" : "ySemiAxis";
    return {type, "new " + type + "(" + Pose(value.at("center")) + ", " +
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
    return {"Translation2d[]", "new Translation2d[] {" + vertices + "}"};
  }
  throw std::invalid_argument("Unsupported variable type: " + type);
}

using Namespace = ::choreo::document::codegen::detail::NamespaceNode;

void ValidateNamespace(const Namespace& scope,
                       std::vector<std::string> parents) {
  static const std::set<std::string> types{"Units",
                                           "Pose2d",
                                           "Translation2d",
                                           "Rotation2d",
                                           "Transform2d",
                                           "Twist2d",
                                           "Rectangle2d",
                                           "Ellipse2d",
                                           "Distance",
                                           "LinearVelocity",
                                           "LinearAcceleration",
                                           "Angle",
                                           "AngularVelocity",
                                           "AngularAcceleration",
                                           "Time",
                                           "Mass",
                                           "Torque",
                                           "MomentOfInertia"};
  if (scope.definitions.contains("Units")) {
    throw std::invalid_argument("Units conflicts with generated expressions");
  }
  for (const auto& [name, child] : scope.children) {
    if (scope.definitions.contains(name) || types.contains(name) ||
        std::find(parents.begin(), parents.end(), name) != parents.end()) {
      throw std::invalid_argument("Namespace conflicts with generated Java: " +
                                  name);
    }
    auto nested = parents;
    nested.push_back(name);
    ValidateNamespace(child, std::move(nested));
  }
}

void RenderNamespace(const Namespace& scope, std::size_t indent,
                     std::string& output) {
  const std::string padding(indent, ' ');
  for (const auto& [name, variable] : scope.definitions) {
    const auto [type, value] = VariableDefinition(variable);
    output += padding + "public static final " + type + " " + name + " = " +
              value + ";\n";
  }
  for (const auto& [name, child] : scope.children) {
    output += padding + "public static final class " + name + " {\n";
    RenderNamespace(child, indent + 4, output);
    output += padding + "}\n";
  }
}

}  // namespace

std::string RenderVariables(const EvaluatedDocument& document,
                            std::string_view package) {
  return RenderVariables(
      ::choreo::document::codegen::detail::SerializeDocument(document).project,
      package);
}

std::string RenderVariables(const Json& project, std::string_view package) {
  auto root =
      ::choreo::document::codegen::detail::GetVariableNamespaces(project);
  ValidateNamespace(root, {"ChoreoVars"});
  std::string output = "// spotless:off\npackage " + std::string{package} +
                       ";\n\nimport org.wpilib.math.geometry.*;\n"
                       "import org.wpilib.math.shape.Ellipse2d;\n"
                       "import org.wpilib.math.shape.Rectangle2d;\n"
                       "import org.wpilib.units.*;\n"
                       "import org.wpilib.units.measure.*;\n\n"
                       "/** Generated from Choreo; do not edit. */\n"
                       "public final class ChoreoVars {\n";
  RenderNamespace(root, 4, output);
  return output + "}\n// spotless:on\n";
}

std::string RenderTrajectories(const Json& trajectories,
                               std::string_view package, bool useChoreoLib) {
  struct Entry {
    std::string field;
    std::string name;
    std::string segment;
    double duration;
    Json first;
    Json last;
  };
  std::vector<Entry> entries;
  static const std::set<std::string> reserved{
      "name",        "segment",          "totalTimeSecs", "initialPoseBlue",
      "endPoseBlue", "ALL_TRAJECTORIES", "ChoreoTraj",    "Map",
      "OptionalInt", "Rotation2d"};
  for (const auto& metadata : detail::GetTrajectoryMetadata(trajectories)) {
    const auto& name = metadata.name;
    if (reserved.contains(name)) {
      throw std::invalid_argument(
          "Trajectory name conflicts with generated Java: " + name);
    }
    const bool segment = metadata.segment.has_value();
    entries.push_back(
        {segment ? name + "$" + std::to_string(*metadata.segment) : name, name,
         segment ? "OptionalInt.of(" + std::to_string(*metadata.segment) + ")"
                 : "OptionalInt.empty()",
         metadata.duration, metadata.initialPose, metadata.endPose});
  }
  std::string output =
      "// spotless:off\npackage " + std::string{package} +
      ";\n\nimport org.wpilib.math.geometry.Pose2d;\n"
      "import org.wpilib.math.geometry.Rotation2d;\n"
      "import java.util.Map;\nimport java.util.OptionalInt;\n\n";
  if (useChoreoLib) {
    output +=
        "import choreo.auto.AutoRoutine;\n"
        "import choreo.auto.AutoTrajectory;\n\n";
  }
  output +=
      "/** A class containing the name, start pose, end pose, and total time "
      "of every Choreo trajectory. */\n"
      "public record ChoreoTraj(\n"
      "    String name, OptionalInt segment, double totalTimeSecs,\n"
      "    Pose2d initialPoseBlue, Pose2d endPoseBlue) {\n";
  for (const auto& entry : entries) {
    output += "    public static final ChoreoTraj " + entry.field +
              " = new ChoreoTraj(\n        \"" + entry.name + "\",\n        " +
              entry.segment + ",\n        " + detail::Number(entry.duration) +
              ",\n        " + Pose(entry.first) + ",\n        " +
              Pose(entry.last) + ");\n";
  }
  output +=
      "\n    public static final Map<String, ChoreoTraj> ALL_TRAJECTORIES = "
      "Map.ofEntries(\n";
  for (std::size_t index = 0; index < entries.size(); ++index) {
    if (index != 0) {
      output += ",\n";
    }
    output += "        Map.entry(\"" + entries[index].field + "\", " +
              entries[index].field + ")";
  }
  output +=
      "\n    );\n"
      "    public ChoreoTraj segment(int segment) {\n"
      "        var traj = ChoreoTraj.ALL_TRAJECTORIES.get(this.name + \"$\" + "
      "segment);\n"
      "        if (traj == null) {\n"
      "            throw new NullPointerException(\"Trajectory \" + this.name "
      "+ "
      "\" does not have segment #\" + segment + \".\");\n"
      "        }\n"
      "        return traj;\n"
      "    }\n";
  if (useChoreoLib) {
    output +=
        "    public AutoTrajectory asAutoTraj(AutoRoutine routine) {\n"
        "        if (this.segment.isPresent()) {\n"
        "            return routine.trajectory(this.name, "
        "this.segment.getAsInt());\n"
        "        }\n"
        "        return routine.trajectory(this.name);\n"
        "    }\n";
  }
  return output + "}\n// spotless:on\n";
}

}  // namespace choreo::document::codegen::java
