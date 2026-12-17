// Copyright (c) Choreo contributors

#include <algorithm>
#include <optional>
#include <stdexcept>

#include "choreo/document/codegen/cpp.hpp"
#include "choreo/document/codegen/detail/files.hpp"
#include "choreo/document/codegen/java.hpp"
#include "choreo/document/codegen/python.hpp"
#include "choreo/document/codegen/write.hpp"
#include "document_adapter.hpp"

namespace choreo::document::codegen {
namespace {

std::vector<detail::GeneratedFile> OtherLanguageFiles(
    CodeGenLanguage selected) {
  auto files = detail::KnownGeneratedFiles();
  std::erase_if(files, [selected](const auto& file) {
    if (selected == CodeGenLanguage::Java) {
      return file.name == "ChoreoVars.java" || file.name == "ChoreoTraj.java";
    }
    if (selected == CodeGenLanguage::Cpp) {
      return file.name == "ChoreoVars.hpp" || file.name == "ChoreoTraj.hpp";
    }
    return file.name == "choreo_vars.py" || file.name == "choreo_traj.py";
  });
  return files;
}

}  // namespace

void WriteFiles(const std::filesystem::path& projectDirectory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots) {
  if (!document.project.codegen ||
      document.project.codegen->language == CodeGenLanguage::Unspecified) {
    throw std::invalid_argument("code generation language is not selected");
  }
  auto serialized = detail::SerializeDocument(document);
  const auto selected = document.project.codegen->language;
  std::optional<std::filesystem::path> current;
  const auto otherLanguages = OtherLanguageFiles(selected);
  const auto knownFiles = detail::KnownGeneratedFiles();
  if (!document.project.codegen->root.empty()) {
    current = detail::ResolveCodegenDirectory(projectDirectory,
                                              document.project.codegen->root);
    detail::ValidateOwnedFiles(*current, otherLanguages);
  }
  detail::ValidateObsoleteGeneratedFiles(projectDirectory, current,
                                         obsoleteRoots, knownFiles);
  switch (selected) {
    case CodeGenLanguage::Java:
      java::WriteFiles(projectDirectory, serialized.project,
                       serialized.trajectories, {});
      break;
    case CodeGenLanguage::Cpp:
      cpp::WriteFiles(projectDirectory, serialized.project,
                      serialized.trajectories, {});
      break;
    case CodeGenLanguage::Python:
      python::WriteFiles(projectDirectory, serialized.project,
                         serialized.trajectories, {});
      break;
    case CodeGenLanguage::Unspecified:
      throw std::invalid_argument("code generation language is not selected");
    default:
      throw std::invalid_argument("Unsupported code generation language");
  }
  if (current) {
    detail::RemoveOwnedFiles(*current, otherLanguages);
  }
  detail::RemoveObsoleteGeneratedFiles(projectDirectory, current, obsoleteRoots,
                                       knownFiles);
}

}  // namespace choreo::document::codegen
