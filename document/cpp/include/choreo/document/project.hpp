// Copyright (c) Choreo contributors

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "choreo/document/codegen_config.hpp"
#include "choreo/document/project_schema_version.hpp"
#include "choreo/document/robot_config.hpp"

namespace choreo::document {

class Project {
 public:
  std::string uuid;
  std::string name;
  std::uint32_t version = kProjectSchemaVersion;
  std::string fieldId;
  std::string variablesFile = "variables.chex";
  std::optional<RobotConfig> config;
  std::optional<CodeGenConfig> codegen;
};

void to_json(wpi::util::json& json, const Project& project);
void from_json(const wpi::util::json& json, Project& project);

}  // namespace choreo::document
