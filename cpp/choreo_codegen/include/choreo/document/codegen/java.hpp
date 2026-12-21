// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/codegen/evaluated_document.hpp"

namespace choreo::document {
class Document;
}

namespace choreo::document::codegen::java {

std::string RenderVariables(const wpi::util::json& project,
                            std::string_view package);
std::string RenderVariables(const EvaluatedDocument& document,
                            std::string_view package);
// Document overloads are provided by choreo::document_app.
std::string RenderVariables(const Document& document, std::string_view package);
std::string RenderTrajectories(const wpi::util::json& trajectories,
                               std::string_view package, bool useChoreoLib);
std::string RenderTrajectories(const EvaluatedDocument& document,
                               std::string_view package, bool useChoreoLib);
void WriteFiles(const std::filesystem::path& projectDirectory,
                const wpi::util::json& project,
                const wpi::util::json& trajectories,
                const std::vector<std::string>& obsoleteRoots);
void WriteFiles(const std::filesystem::path& projectDirectory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots);
void WriteFiles(const std::filesystem::path& projectDirectory,
                const Document& document,
                const std::vector<std::string>& obsoleteRoots);

}  // namespace choreo::document::codegen::java
