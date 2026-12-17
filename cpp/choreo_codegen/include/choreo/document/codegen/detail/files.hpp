// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace choreo::document::codegen::detail {

struct GeneratedFile {
  std::string name;
  std::string marker;
  std::optional<std::string> content;
  std::string prefix;
};

std::filesystem::path ResolveCodegenDirectory(
    const std::filesystem::path& projectDirectory, std::string root);
std::vector<GeneratedFile> KnownGeneratedFiles();
bool IsOwnedGeneratedFile(const std::filesystem::path& path,
                          std::string_view marker,
                          std::string_view prefix = {});
void ValidateOwnedFiles(const std::filesystem::path& directory,
                        const std::vector<GeneratedFile>& files);
void RemoveOwnedFiles(const std::filesystem::path& directory,
                      const std::vector<GeneratedFile>& files);
void WriteOwnedFiles(const std::filesystem::path& directory,
                     const std::vector<GeneratedFile>& files);
void RemoveObsoleteGeneratedFiles(
    const std::filesystem::path& projectDirectory,
    const std::optional<std::filesystem::path>& currentDirectory,
    const std::vector<std::string>& obsoleteRoots,
    const std::vector<GeneratedFile>& knownFiles);
void ValidateObsoleteGeneratedFiles(
    const std::filesystem::path& projectDirectory,
    const std::optional<std::filesystem::path>& currentDirectory,
    const std::vector<std::string>& obsoleteRoots,
    const std::vector<GeneratedFile>& knownFiles);

}  // namespace choreo::document::codegen::detail
