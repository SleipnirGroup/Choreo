// Copyright (c) Choreo contributors

#include "choreo/document/codegen.hpp"

#include <stdexcept>
#include <string>
#include <vector>

#include "choreo/document/codegen/write.hpp"
#include "codegen/document_adapter.hpp"

namespace choreo::document::codegen {

void WriteFiles(const std::filesystem::path& projectDirectory,
                const Document& document,
                const std::vector<std::string>& obsoleteRoots) {
  if (!document.project.codegen ||
      document.project.codegen->language == CodeGenLanguage::Unspecified) {
    throw std::invalid_argument("code generation language is not selected");
  }
  const auto trajectories = detail::CodegenTrajectories(document);
  WriteFiles(
      projectDirectory,
      EvaluatedDocument{document.project, document.variables, trajectories},
      obsoleteRoots);
}

}  // namespace choreo::document::codegen
