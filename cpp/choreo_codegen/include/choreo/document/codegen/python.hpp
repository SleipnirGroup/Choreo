// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/codegen/evaluated_document.hpp"

namespace choreo::document::codegen::python {

std::string RenderVariables(const wpi::util::json& project,
                            std::string_view nameSpace = {});
std::string RenderVariables(const EvaluatedDocument& document,
                            std::string_view nameSpace = {});
std::string RenderTrajectories(const wpi::util::json& trajectories,
                               bool useChoreoLib, std::string_view driveType,
                               std::string_view nameSpace = {});
std::string RenderTrajectories(const EvaluatedDocument& document,
                               bool useChoreoLib, std::string_view driveType,
                               std::string_view nameSpace = {});
void WriteFiles(const std::filesystem::path& projectDirectory,
                const wpi::util::json& project,
                const wpi::util::json& trajectories,
                const std::vector<std::string>& obsoleteRoots);
void WriteFiles(const std::filesystem::path& projectDirectory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots);

}  // namespace choreo::document::codegen::python
