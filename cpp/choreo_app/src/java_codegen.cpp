// Copyright (c) Choreo contributors

#include "choreo/document/java_codegen.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include "choreo/document/document_store.hpp"

namespace choreo::document::java_codegen {
namespace {

using Json = wpi::util::json;
namespace fs = std::filesystem;

bool ValidIdentifier(std::string_view value) {
  static const std::set<std::string_view> keywords{
      "abstract", "continue", "for",        "new",       "switch",
      "assert",   "default",  "goto",       "package",   "synchronized",
      "boolean",  "do",       "if",         "private",   "this",
      "break",    "double",   "implements", "protected", "throw",
      "byte",     "else",     "import",     "public",    "throws",
      "case",     "enum",     "instanceof", "return",    "transient",
      "catch",    "extends",  "int",        "short",     "try",
      "char",     "final",    "interface",  "static",    "void",
      "class",    "finally",  "long",       "strictfp",  "volatile",
      "const",    "float",    "native",     "super",     "while",
      "true",     "false",    "null",       "record",    "sealed",
      "permits",  "var",      "yield",      "False",     "None",
      "True",     "def",      "global",     "pass",      "raise",
      "and",      "del",      "as",         "elif",      "in",
      "is",       "with",     "async",      "except",    "lambda",
      "await",    "nonlocal", "from",       "not",       "or"};
  auto letter = [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
  };
  if (value.empty() || !letter(value.front()) || keywords.contains(value)) {
    return false;
  }
  return std::all_of(value.begin() + 1, value.end(), [&](char c) {
    return letter(c) || (c >= '0' && c <= '9') || c == '_';
  });
}

void RequireIdentifier(std::string_view value) {
  if (!ValidIdentifier(value)) {
    throw std::invalid_argument("Not a valid Java identifier: " +
                                std::string{value});
  }
}

std::string Number(double value) {
  if (!std::isfinite(value)) {
    throw std::invalid_argument("Java values must be finite");
  }
  char buffer[128];
  const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer),
                                          value, std::chars_format::general);
  if (error != std::errc{}) {
    throw std::runtime_error("Cannot format Java number");
  }
  std::string result{buffer, end};
  if (result.find_first_of(".eE") == std::string::npos) {
    result += ".0";
  }
  return result;
}

std::string Number(const Json& value, std::string_view key) {
  return Number(value.at(key).get_number());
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
    const auto number = Number(value.get_number());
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

struct Namespace {
  std::map<std::string, std::string> definitions;
  std::map<std::string, std::string> poses;
  std::map<std::string, Namespace> children;
};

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
  if (!scope.poses.empty() &&
      (scope.children.contains("Poses") ||
       scope.definitions.contains("Poses") ||
       std::find(parents.begin(), parents.end(), "Poses") != parents.end())) {
    throw std::invalid_argument("Poses conflicts with pose variables");
  }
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
  for (const auto& [name, definition] : scope.definitions) {
    output += padding + "public static final " + definition + ";\n";
  }
  if (!scope.poses.empty()) {
    output += padding + "public static final class Poses {\n";
    for (const auto& [name, definition] : scope.poses) {
      output += padding + "    public static final " + definition + ";\n";
    }
    output += padding + "}\n";
  }
  for (const auto& [name, child] : scope.children) {
    output += padding + "public static final class " + name + " {\n";
    RenderNamespace(child, indent + 4, output);
    output += padding + "}\n";
  }
}

}  // namespace

std::string RenderVariables(const Json& project, std::string_view package) {
  Namespace root;
  for (const auto& [id, variable] :
       project.at("variables").at("variables").get_object()) {
    const auto name = variable.at("name").get_string();
    RequireIdentifier(name);
    auto* scope = &root;
    const auto path = variable.at("namespacePath").get_string();
    for (std::size_t start = 0; start < path.size();) {
      const auto end = path.find('.', start);
      const auto part = path.substr(start, end - start);
      RequireIdentifier(part);
      scope = &scope->children[part];
      if (end == std::string::npos) {
        break;
      }
      start = end + 1;
      if (start == path.size()) {
        throw std::invalid_argument("Empty namespace component");
      }
    }
    const auto [type, value] = VariableDefinition(variable);
    auto& definitions = type == "Pose2d" ? scope->poses : scope->definitions;
    if (!definitions.emplace(name, type + " " + name + " = " + value).second) {
      throw std::invalid_argument("Duplicate variable: " + name);
    }
  }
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
  std::set<std::string> names;
  static const std::set<std::string> reserved{
      "name",        "segment",          "totalTimeSecs", "initialPoseBlue",
      "endPoseBlue", "ALL_TRAJECTORIES", "ChoreoTraj",    "Map",
      "OptionalInt", "Rotation2d"};
  for (const auto& trajectory : trajectories.get_array()) {
    const auto& output = trajectory.at("output");
    if (output.is_null() || output.at("trajectory").is_null()) {
      continue;
    }
    const auto& samples = output.at("trajectory").at("samples").get_array();
    if (samples.empty()) {
      continue;
    }
    const auto name = trajectory.at("name").get_string();
    RequireIdentifier(name);
    if (reserved.contains(name) || !names.insert(name).second) {
      throw std::invalid_argument(
          "Trajectory name conflicts with generated Java: " + name);
    }
    const auto& splits = output.at("splits").get_array();
    std::vector<std::size_t> indices;
    for (const auto& split : splits) {
      if ((!split.is_int() && !split.is_uint()) ||
          (split.is_int() && split.get_int() < 0)) {
        throw std::invalid_argument("Invalid trajectory split indices: " +
                                    name);
      }
      const auto raw = split.is_uint()
                           ? split.get_uint()
                           : static_cast<std::uint64_t>(split.get_int());
      if (raw >= samples.size()) {
        throw std::invalid_argument("Invalid trajectory split indices: " +
                                    name);
      }
      const auto index = static_cast<std::size_t>(raw);
      if (!indices.empty() && index <= indices.back()) {
        throw std::invalid_argument("Invalid trajectory split indices: " +
                                    name);
      }
      indices.push_back(index);
    }
    if (indices.empty() || indices.front() != 0) {
      throw std::invalid_argument("Invalid trajectory split indices: " + name);
    }
    entries.push_back({name, name, "OptionalInt.empty()",
                       samples.back().at("time").get_number(),
                       samples.front().at("pose"), samples.back().at("pose")});
    if (indices.size() > 1) {
      indices.push_back(samples.size() - 1);
      for (std::size_t index = 0; index + 1 < indices.size(); ++index) {
        const auto& first = samples[indices[index]];
        const auto& last = samples[indices[index + 1]];
        entries.push_back(
            {name + "$" + std::to_string(index), name,
             "OptionalInt.of(" + std::to_string(index) + ")",
             last.at("time").get_number() - first.at("time").get_number(),
             first.at("pose"), last.at("pose")});
      }
    }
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
              entry.segment + ",\n        " + Number(entry.duration) +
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

namespace {

fs::path Directory(const fs::path& projectDirectory, std::string root) {
  if (!projectDirectory.is_absolute() || !fs::is_directory(projectDirectory)) {
    throw std::invalid_argument(
        "Project directory must be an existing absolute path");
  }
  std::replace(root.begin(), root.end(), '\\', '/');
  const auto directory = fs::canonical(projectDirectory / fs::u8path(root));
  if (!fs::is_directory(directory)) {
    throw std::invalid_argument(
        "Code generation destination is not a directory");
  }
  return directory;
}

std::string Package(const fs::path& directory) {
  std::vector<std::string> parts;
  for (const auto& component : directory) {
    const auto utf8 = component.u8string();
    parts.emplace_back(utf8.begin(), utf8.end());
  }
  std::size_t java = parts.size();
  for (std::size_t i = 0; i + 2 < parts.size(); ++i) {
    if (parts[i] == "src" && parts[i + 1] == "main" && parts[i + 2] == "java") {
      java = i + 2;
    }
  }
  if (java == parts.size()) {
    const auto found = std::find(parts.begin(), parts.end(), "java");
    if (found != parts.end()) {
      java = std::distance(parts.begin(), found);
    }
  }
  if (java >= parts.size() || java + 1 == parts.size()) {
    throw std::invalid_argument("Code generation folder needs a Java package");
  }
  std::string package;
  for (std::size_t i = java + 1; i < parts.size(); ++i) {
    RequireIdentifier(parts[i]);
    if (!package.empty()) {
      package += ".";
    }
    package += parts[i];
  }
  return package;
}

bool ExistingGeneratedFile(const fs::path& path, bool variables) {
  std::error_code error;
  const auto status = fs::status(path, error);
  if (error == std::errc::no_such_file_or_directory ||
      status.type() == fs::file_type::not_found) {
    return false;
  }
  if (error) {
    throw std::system_error(error, "Cannot inspect generated file");
  }
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("Cannot read generated file: " + path.string());
  }
  const std::string content{std::istreambuf_iterator<char>{input},
                            std::istreambuf_iterator<char>{}};
  if (input.bad()) {
    throw std::runtime_error("Cannot read generated file: " + path.string());
  }
  const bool marker =
      variables
          ? content.find("Generated from Choreo") != std::string::npos ||
                content.find(
                    "Generated file containing variables defined in Choreo") !=
                    std::string::npos
          : content.find("A class containing the name, start pose") !=
                std::string::npos;
  if (!content.starts_with("// spotless:off") || !marker) {
    throw std::runtime_error(
        "Refusing to overwrite or remove non-Choreo file: " + path.string());
  }
  return true;
}

bool Setting(const Json& config, std::string_view key) {
  return !config.contains(key) || config.at(key).is_null() ||
         config.at(key).get_bool();
}

void RemoveGenerated(const fs::path& directory) {
  const auto vars = directory / "ChoreoVars.java";
  const auto traj = directory / "ChoreoTraj.java";
  const auto varsExists = ExistingGeneratedFile(vars, true);
  const auto trajExists = ExistingGeneratedFile(traj, false);
  if (varsExists) {
    fs::remove(vars);
  }
  if (trajExists) {
    fs::remove(traj);
  }
}

}  // namespace

void WriteFiles(const fs::path& projectDirectory, const Json& project,
                const Json& trajectories,
                const std::vector<std::string>& obsoleteRoots) {
  const auto& config = project.at("codegen");
  if (!config.is_null() && (!config.contains("language") ||
                            config.at("language").get_string() != "Java")) {
    throw std::invalid_argument(
        "Java code generation requires the Java language selection");
  }
  const auto root = !config.contains("root") || config.at("root").is_null()
                        ? std::string{}
                        : config.at("root").get_string();
  std::optional<fs::path> current;
  if (!root.empty()) {
    current = Directory(projectDirectory, root);
    const bool override =
        config.contains("namespace") && !config.at("namespace").is_null();
    const auto package =
        override ? config.at("namespace").get_string() : Package(*current);
    if (override) {
      std::size_t start = 0;
      do {
        const auto end = package.find('.', start);
        RequireIdentifier(package.substr(start, end - start));
        if (end == std::string::npos) {
          break;
        }
        start = end + 1;
      } while (true);
    }
    const auto varsEnabled = Setting(config, "genVars");
    const auto trajEnabled = Setting(config, "genTrajData");
    const auto vars = varsEnabled ? RenderVariables(project, package) : "";
    const auto traj = trajEnabled
                          ? RenderTrajectories(trajectories, package,
                                               Setting(config, "useChoreoLib"))
                          : "";
    const auto varsPath = *current / "ChoreoVars.java";
    const auto trajPath = *current / "ChoreoTraj.java";
    const auto varsExists = ExistingGeneratedFile(varsPath, true);
    const auto trajExists = ExistingGeneratedFile(trajPath, false);
    if (varsEnabled) {
      WriteDocumentFileAtomically(varsPath, vars);
    } else if (varsExists) {
      fs::remove(varsPath);
    }
    if (trajEnabled) {
      WriteDocumentFileAtomically(trajPath, traj);
    } else if (trajExists) {
      fs::remove(trajPath);
    }
  }
  if (!obsoleteRoots.empty() && (!projectDirectory.is_absolute() ||
                                 !fs::is_directory(projectDirectory))) {
    throw std::invalid_argument(
        "Project directory must be an existing absolute path");
  }
  for (auto obsolete : obsoleteRoots) {
    if (obsolete.empty()) {
      throw std::invalid_argument(
          "An obsolete code generation folder cannot be empty");
    }
    std::replace(obsolete.begin(), obsolete.end(), '\\', '/');
    const auto candidate = projectDirectory / fs::u8path(obsolete);
    std::error_code error;
    if (!fs::exists(candidate, error)) {
      if (error) {
        throw std::system_error(
            error, "Cannot inspect obsolete code generation folder");
      }
      continue;
    }
    const auto directory = Directory(projectDirectory, obsolete);
    if (current && fs::equivalent(*current, directory)) {
      continue;
    }
    Package(directory);
    RemoveGenerated(directory);
  }
}

namespace {

Json EvaluatedProject(const Document& document) {
  if (!document.variablesValid || !document.configValid) {
    throw std::invalid_argument(
        "variable code generation requires valid variables and config");
  }
  Json project = document.project;
  Json entries = Json::object();
  for (const auto& variable : document.variables) {
    Json entry = Json::object("name", variable.definition.name, "namespacePath",
                              variable.definition.namespace_path);
    std::visit(
        [&](const auto& value) {
          using Value = std::remove_cvref_t<decltype(value)>;
          if constexpr (std::is_same_v<Value, units::precise_measurement>) {
            entry["type"] = "Quantity";
            entry["value"] = value.value() * value.units().multiplier();
            const auto base = value.units().base_units();
            entry["dimension"] = Json::object(
                "meter", base.meter(), "kilogram", base.kg(), "second",
                base.second(), "ampere", base.ampere(), "kelvin", base.kelvin(),
                "mole", base.mole(), "candela", base.candela(), "radian",
                base.radian());
          } else {
            if constexpr (std::is_same_v<Value, wpi::math::Pose2d>) {
              entry["type"] = "Pose2d";
            } else if constexpr (std::is_same_v<Value,
                                                wpi::math::Translation2d>) {
              entry["type"] = "Translation2d";
            } else if constexpr (std::is_same_v<Value, wpi::math::Rotation2d>) {
              entry["type"] = "Rotation2d";
            } else if constexpr (std::is_same_v<Value,
                                                wpi::math::Transform2d>) {
              entry["type"] = "Transform2d";
            } else if constexpr (std::is_same_v<Value, wpi::math::Polygon2d>) {
              entry["type"] = "Polygon2d";
            } else if constexpr (std::is_same_v<Value,
                                                wpi::math::Rectangle2d>) {
              entry["type"] = "Rectangle2d";
            } else {
              entry["type"] = "Ellipse2d";
            }
            if constexpr (std::is_same_v<Value, wpi::math::Transform2d>) {
              entry["value"] = Json::object("translation", value.Translation(),
                                            "rotation", value.Rotation());
            } else {
              entry["value"] = detail::WriteGeometry(value);
            }
          }
        },
        variable.value);
    entries[variable.definition.id] = std::move(entry);
  }
  project["variables"] = Json::object("variables", std::move(entries));
  return project;
}

}  // namespace

std::string RenderVariables(const Document& document,
                            std::string_view package) {
  return RenderVariables(EvaluatedProject(document), package);
}

void WriteFiles(const fs::path& projectDirectory, const Document& document,
                const std::vector<std::string>& obsoleteRoots) {
  Json trajectories = Json::array();
  for (const auto& [id, trajectory] : document.trajectories) {
    trajectories.get_array().push_back(Json{trajectory});
  }
  WriteFiles(projectDirectory, EvaluatedProject(document), trajectories,
             obsoleteRoots);
}

}  // namespace choreo::document::java_codegen
