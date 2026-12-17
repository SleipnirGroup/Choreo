// Copyright (c) Choreo contributors

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/codegen/java.hpp"
#include "choreo/util/atomic_file.hpp"
#include "identifiers.hpp"

namespace choreo::document::codegen::java {
namespace {
using Json = wpi::util::json;
namespace fs = std::filesystem;
using detail::RequireIdentifier;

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

bool Setting(const Json& config, std::string_view key, bool fallback = true) {
  if (!config.contains(key) || config.at(key).is_null()) {
    return fallback;
  }
  return config.at(key).get_bool();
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
    const auto traj =
        trajEnabled ? RenderTrajectories(trajectories, package,
                                         Setting(config, "useChoreoLib", false))
                    : "";
    const auto varsPath = *current / "ChoreoVars.java";
    const auto trajPath = *current / "ChoreoTraj.java";
    const auto varsExists = ExistingGeneratedFile(varsPath, true);
    const auto trajExists = ExistingGeneratedFile(trajPath, false);
    if (varsEnabled) {
      choreo::util::WriteFileAtomically(varsPath, vars);
    } else if (varsExists) {
      fs::remove(varsPath);
    }
    if (trajEnabled) {
      choreo::util::WriteFileAtomically(trajPath, traj);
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

}  // namespace choreo::document::codegen::java
