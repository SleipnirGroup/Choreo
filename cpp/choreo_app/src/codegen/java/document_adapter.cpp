// Copyright (c) Choreo contributors

#include "../document_adapter.hpp"

#include <string>
#include <vector>

#include "choreo/document/codegen/java.hpp"
#include "choreo/document/evaluation.hpp"

namespace choreo::document::codegen::java {
namespace fs = std::filesystem;

std::string RenderVariables(const Document& document,
                            std::string_view package) {
  const auto project = evaluation::MaterializeProject(document);
  const auto trajectories = detail::CodegenTrajectories(document);
  return RenderVariables(
      EvaluatedDocument{project, document.evaluation.variables, trajectories},
      package);
}

void WriteFiles(const fs::path& projectDirectory, const Document& document,
                const std::vector<std::string>& obsoleteRoots) {
  const auto project = evaluation::MaterializeProject(document);
  const auto trajectories = detail::CodegenTrajectories(document);
  WriteFiles(
      projectDirectory,
      EvaluatedDocument{project, document.evaluation.variables, trajectories},
      obsoleteRoots);
}

}  // namespace choreo::document::codegen::java
