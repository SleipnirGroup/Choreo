// Copyright (c) Choreo contributors

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

#include "../common.hpp"
#include "../generators.hpp"
#include "choreo/document/codegen/java.hpp"

namespace choreo::document::codegen::java {
namespace {
using Json = wpi::util::json;
namespace fs = std::filesystem;
using ::choreo::document::codegen::detail::RequireIdentifier;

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

class JavaGenerator final : public CodeGenerator {
 protected:
  std::string_view Language() const override { return "Java"; }
  bool RequiresDriveType() const override { return false; }

  std::string Namespace(const CodeGenConfig& config,
                        const fs::path& directory) const override {
    const auto package = config.namespaceOverride ? *config.namespaceOverride
                                                  : Package(directory);
    if (config.namespaceOverride) {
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
    return package;
  }

  std::string RenderVariablesJson(const Json& project,
                                  std::string_view package) const override {
    return java::RenderVariables(project, package);
  }
  std::string RenderTrajectoriesJson(const Json& trajectories,
                                     std::string_view package,
                                     bool useChoreoLib,
                                     std::string_view) const override {
    return java::RenderTrajectories(trajectories, package, useChoreoLib);
  }
  std::vector<GeneratedFile> GeneratedFiles(
      std::optional<std::string> vars,
      std::optional<std::string> traj) const override {
    return {{"ChoreoVars.java", "Generated from Choreo; do not edit.",
             std::move(vars), "// spotless:off"},
            {"ChoreoTraj.java",
             "A class containing the name, start pose, end pose, and total "
             "time of every Choreo trajectory.",
             std::move(traj), "// spotless:off"}};
  }
};

}  // namespace

void WriteFiles(const fs::path& projectDirectory, const Json& project,
                const Json& trajectories,
                const std::vector<std::string>& obsoleteRoots) {
  ::choreo::document::codegen::detail::JavaGenerator().WriteFiles(
      projectDirectory, project, trajectories, obsoleteRoots);
}

}  // namespace choreo::document::codegen::java

namespace choreo::document::codegen::detail {
const CodeGenerator& JavaGenerator() {
  static const java::JavaGenerator generator;
  return generator;
}
}  // namespace choreo::document::codegen::detail
