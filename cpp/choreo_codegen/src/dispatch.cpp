// Copyright (c) Choreo contributors

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "choreo/document/codegen/code_generator.hpp"
#include "choreo/document/codegen/write.hpp"
#include "files.hpp"

namespace choreo::document::codegen {
namespace {

std::vector<detail::GeneratedFile> OtherLanguageFiles(
    const CodeGenerator& generator) {
  auto files = detail::KnownGeneratedFiles();
  std::erase_if(files, [&generator](const auto& file) {
    return generator.OwnsFile(file.name);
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
  const auto selected = document.project.codegen->language;
  const auto& generator = GetCodeGenerator(selected);
  std::optional<std::filesystem::path> current;
  const auto otherLanguages = OtherLanguageFiles(generator);
  const auto knownFiles = detail::KnownGeneratedFiles();
  if (!document.project.codegen->root.empty()) {
    current = detail::ResolveCodegenDirectory(projectDirectory,
                                              document.project.codegen->root);
    detail::ValidateOwnedFiles(*current, otherLanguages);
  }
  detail::ValidateObsoleteGeneratedFiles(projectDirectory, current,
                                         obsoleteRoots, knownFiles);
  generator.WriteFiles(projectDirectory, document, {});
  if (current) {
    detail::RemoveOwnedFiles(*current, otherLanguages);
  }
  detail::RemoveObsoleteGeneratedFiles(projectDirectory, current, obsoleteRoots,
                                       knownFiles);
}

}  // namespace choreo::document::codegen
