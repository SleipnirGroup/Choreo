#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/store.hpp"

namespace choreo::document::java_codegen {

std::string RenderVariables(const wpi::util::json& project,
                            std::string_view package);
std::string RenderVariables(const Document& document, std::string_view package);
std::string RenderTrajectories(const wpi::util::json& trajectories,
                               std::string_view package, bool useChoreoLib);
void WriteFiles(const std::filesystem::path& projectDirectory,
                const wpi::util::json& project,
                const wpi::util::json& trajectories,
                const std::vector<std::string>& obsoleteRoots);
void WriteFiles(const std::filesystem::path& projectDirectory,
                const Document& document,
                const std::vector<std::string>& obsoleteRoots);

}  // namespace choreo::document::java_codegen
