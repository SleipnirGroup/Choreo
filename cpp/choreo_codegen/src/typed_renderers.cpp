// Copyright (c) Choreo contributors

#include "choreo/document/codegen/cpp.hpp"
#include "choreo/document/codegen/java.hpp"
#include "choreo/document/codegen/python.hpp"
#include "document_adapter.hpp"

namespace choreo::document::codegen::java {

std::string RenderTrajectories(const EvaluatedDocument& document,
                               std::string_view package, bool useChoreoLib) {
  return RenderTrajectories(detail::SerializeDocument(document).trajectories,
                            package, useChoreoLib);
}

void WriteFiles(const std::filesystem::path& directory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots) {
  const auto serialized = detail::SerializeDocument(document);
  WriteFiles(directory, serialized.project, serialized.trajectories,
             obsoleteRoots);
}

}  // namespace choreo::document::codegen::java

namespace choreo::document::codegen::cpp {

std::string RenderVariables(const EvaluatedDocument& document,
                            std::string_view nameSpace) {
  return RenderVariables(detail::SerializeDocument(document).project,
                         nameSpace);
}

std::string RenderTrajectories(const EvaluatedDocument& document,
                               std::string_view nameSpace, bool useChoreoLib,
                               std::string_view driveType) {
  return RenderTrajectories(detail::SerializeDocument(document).trajectories,
                            nameSpace, useChoreoLib, driveType);
}

void WriteFiles(const std::filesystem::path& directory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots) {
  const auto serialized = detail::SerializeDocument(document);
  WriteFiles(directory, serialized.project, serialized.trajectories,
             obsoleteRoots);
}

}  // namespace choreo::document::codegen::cpp

namespace choreo::document::codegen::python {

std::string RenderVariables(const EvaluatedDocument& document,
                            std::string_view nameSpace) {
  return RenderVariables(detail::SerializeDocument(document).project,
                         nameSpace);
}

std::string RenderTrajectories(const EvaluatedDocument& document,
                               bool useChoreoLib, std::string_view driveType,
                               std::string_view nameSpace) {
  return RenderTrajectories(detail::SerializeDocument(document).trajectories,
                            useChoreoLib, driveType, nameSpace);
}

void WriteFiles(const std::filesystem::path& directory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots) {
  const auto serialized = detail::SerializeDocument(document);
  WriteFiles(directory, serialized.project, serialized.trajectories,
             obsoleteRoots);
}

}  // namespace choreo::document::codegen::python
