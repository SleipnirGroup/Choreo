// Copyright (c) Choreo contributors

#include "choreo/document/project.hpp"

#include <filesystem>
#include <stdexcept>
#include <utility>

#include "choreo/document/json_validation.hpp"

namespace choreo::document {
namespace {

void CheckProject(const Project& project) {
  detail::CheckUuid(project.uuid);
  const std::filesystem::path variables{project.variablesFile};
  if (project.version != kProjectSchemaVersion || project.fieldId.empty() ||
      variables.empty() || variables.is_absolute() ||
      variables.has_root_name() || variables.extension() != ".chex") {
    throw std::invalid_argument(
        "invalid project version, field or variables path");
  }
  for (const auto& part : variables.lexically_normal()) {
    if (part == "..") {
      throw std::invalid_argument(
          "variables file must remain in the project directory");
    }
  }
}

}  // namespace

void to_json(wpi::util::json& json, const Project& project) {
  CheckProject(project);
  json = wpi::util::json::object(
      "uuid", project.uuid, "name", project.name, "version", project.version,
      "fieldId", project.fieldId, "variablesFile", project.variablesFile,
      "config",
      project.config ? wpi::util::json{*project.config} : wpi::util::json{},
      "codegen",
      project.codegen ? wpi::util::json{*project.codegen} : wpi::util::json{});
}

void from_json(const wpi::util::json& json, Project& project) {
  detail::CheckProperties(json, {"uuid", "name", "version", "fieldId",
                                 "variablesFile", "config", "codegen"});
  if (!json.at("version").is_int() ||
      json.at("version").get_int() != kProjectSchemaVersion) {
    throw std::invalid_argument("unsupported project schema version");
  }
  Project result;
  result.uuid = json.at("uuid").get_string();
  result.name = json.at("name").get_string();
  result.fieldId = json.at("fieldId").get_string();
  result.variablesFile = json.at("variablesFile").get_string();
  if (!json.at("config").is_null()) {
    result.config = json.at("config").get<RobotConfig>();
  }
  if (!json.at("codegen").is_null()) {
    result.codegen = json.at("codegen").get<CodeGenConfig>();
  }
  CheckProject(result);
  project = std::move(result);
}

}  // namespace choreo::document
