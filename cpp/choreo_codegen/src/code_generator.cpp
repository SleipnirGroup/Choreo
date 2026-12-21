// Copyright (c) Choreo contributors

#include "choreo/document/codegen/code_generator.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

#include "document_adapter.hpp"
#include "files.hpp"
#include "generators.hpp"

namespace choreo::document::codegen {
namespace {

using Json = wpi::util::json;
namespace fs = std::filesystem;

bool Setting(const Json& config, std::string_view key, bool fallback) {
  return !config.contains(key) || config.at(key).is_null()
             ? fallback
             : config.at(key).get_bool();
}

std::invalid_argument LanguageError(std::string_view language) {
  return std::invalid_argument(std::string{language} +
                               " code generation requires the " +
                               std::string{language} + " language selection");
}

CodeGenConfig ParseConfig(const Json& config, std::string_view language,
                          bool requiresDriveType) {
  CodeGenConfig result;
  if (!config.is_null()) {
    if (!config.contains("language") ||
        config.at("language").get_string() != language) {
      throw LanguageError(language);
    }
    result.language = CodeGenLanguageFromString(language);
  }
  if (config.contains("root") && !config.at("root").is_null()) {
    result.root = config.at("root").get_string();
  }
  if (result.root.empty()) {
    return result;
  }
  if (config.contains("namespace") && !config.at("namespace").is_null()) {
    result.namespaceOverride = config.at("namespace").get_string();
  }
  result.genVars = Setting(config, "genVars", true);
  result.genTrajData = Setting(config, "genTrajData", true);
  if (result.genTrajData || requiresDriveType) {
    result.useChoreoLib = Setting(config, "useChoreoLib", false);
  }
  return result;
}

std::string DriveType(const Json& project) {
  if (!project.contains("config") || project.at("config").is_null() ||
      !project.at("config").contains("driveType")) {
    throw std::invalid_argument(
        "ChoreoLib trajectory helpers require an evaluated robot config");
  }
  return project.at("config").at("driveType").get_string();
}

}  // namespace

const CodeGenerator& GetCodeGenerator(CodeGenLanguage language) {
  switch (language) {
    case CodeGenLanguage::Java:
      return detail::JavaGenerator();
    case CodeGenLanguage::Cpp:
      return detail::CppGenerator();
    case CodeGenLanguage::Python:
      return detail::PythonGenerator();
    case CodeGenLanguage::Unspecified:
      throw std::invalid_argument("code generation language is not selected");
    default:
      throw std::invalid_argument("Unsupported code generation language");
  }
}

void CodeGenerator::WriteFiles(
    const fs::path& projectDirectory, const EvaluatedDocument& document,
    const std::vector<std::string>& obsoleteRoots) const {
  const auto serialized = detail::SerializeDocument(document);
  const auto& config = document.project.codegen;
  if (config && CodeGenLanguageToString(config->language) != Language()) {
    throw LanguageError(Language());
  }
  const CodeGenConfig empty;
  WriteFilesWithConfig(projectDirectory, config ? *config : empty,
                       serialized.project, serialized.trajectories,
                       obsoleteRoots);
}

std::string CodeGenerator::RenderVariables(const EvaluatedDocument& document,
                                           std::string_view nameSpace) const {
  return RenderVariablesJson(detail::SerializeDocument(document).project,
                             nameSpace);
}

std::string CodeGenerator::RenderTrajectories(
    const EvaluatedDocument& document, std::string_view nameSpace,
    bool useChoreoLib, std::string_view driveType) const {
  return RenderTrajectoriesJson(
      detail::SerializeDocument(document).trajectories, nameSpace, useChoreoLib,
      driveType);
}

bool CodeGenerator::OwnsFile(std::string_view name) const {
  const auto files = GeneratedFiles(std::nullopt, std::nullopt);
  return std::ranges::any_of(
      files, [name](const auto& file) { return file.name == name; });
}

void CodeGenerator::WriteFiles(
    const fs::path& projectDirectory, const Json& project,
    const Json& trajectories,
    const std::vector<std::string>& obsoleteRoots) const {
  const auto config =
      ParseConfig(project.at("codegen"), Language(), RequiresDriveType());
  WriteFilesWithConfig(projectDirectory, config, project, trajectories,
                       obsoleteRoots);
}

void CodeGenerator::WriteFilesWithConfig(
    const fs::path& projectDirectory, const CodeGenConfig& config,
    const Json& project, const Json& trajectories,
    const std::vector<std::string>& obsoleteRoots) const {
  std::optional<fs::path> current;
  if (!config.root.empty()) {
    current = detail::ResolveCodegenDirectory(projectDirectory, config.root);
    const auto nameSpace = Namespace(config, *current);
    const auto useChoreoLib = config.useChoreoLib.value_or(false);
    const auto driveType =
        useChoreoLib && RequiresDriveType() ? DriveType(project) : "";
    const auto vars =
        config.genVars ? std::optional{RenderVariablesJson(project, nameSpace)}
                       : std::nullopt;
    const auto traj =
        config.genTrajData
            ? std::optional{RenderTrajectoriesJson(trajectories, nameSpace,
                                                   useChoreoLib, driveType)}
            : std::nullopt;
    detail::WriteOwnedFiles(*current, GeneratedFiles(vars, traj));
  }
  detail::RemoveObsoleteGeneratedFiles(projectDirectory, current, obsoleteRoots,
                                       detail::KnownGeneratedFiles());
}

}  // namespace choreo::document::codegen
