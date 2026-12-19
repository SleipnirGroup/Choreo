// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/codegen/evaluated_document.hpp"

namespace choreo::document::codegen {

class CodeGenerator {
 public:
  struct GeneratedFile {
    std::string name;
    std::string marker;
    std::optional<std::string> content;
    std::string prefix;
  };

  virtual ~CodeGenerator() = default;

  void WriteFiles(const std::filesystem::path& projectDirectory,
                  const EvaluatedDocument& document,
                  const std::vector<std::string>& obsoleteRoots) const;
  void WriteFiles(const std::filesystem::path& projectDirectory,
                  const wpi::util::json& project,
                  const wpi::util::json& trajectories,
                  const std::vector<std::string>& obsoleteRoots) const;

  std::string RenderVariables(const EvaluatedDocument& document,
                              std::string_view nameSpace) const;
  std::string RenderTrajectories(const EvaluatedDocument& document,
                                 std::string_view nameSpace, bool useChoreoLib,
                                 std::string_view driveType) const;
  bool OwnsFile(std::string_view name) const;

 protected:
  virtual std::string_view Language() const = 0;
  virtual std::string Namespace(
      const CodeGenConfig& config,
      const std::filesystem::path& directory) const = 0;
  virtual std::string RenderVariablesJson(const wpi::util::json& project,
                                          std::string_view nameSpace) const = 0;
  virtual std::string RenderTrajectoriesJson(
      const wpi::util::json& trajectories, std::string_view nameSpace,
      bool useChoreoLib, std::string_view driveType) const = 0;
  virtual bool RequiresDriveType() const { return true; }
  virtual std::vector<GeneratedFile> GeneratedFiles(
      std::optional<std::string> variables,
      std::optional<std::string> trajectories) const = 0;

 private:
  void WriteFilesWithConfig(
      const std::filesystem::path& projectDirectory,
      const CodeGenConfig& config, const wpi::util::json& project,
      const wpi::util::json& trajectories,
      const std::vector<std::string>& obsoleteRoots) const;
};

const CodeGenerator& GetCodeGenerator(CodeGenLanguage language);

}  // namespace choreo::document::codegen
