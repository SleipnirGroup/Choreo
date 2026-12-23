// Copyright (c) Choreo contributors

#include <string>
#include <vector>

#include "choreo/document/codegen/cpp.hpp"
#include "choreo/document/codegen/java.hpp"
#include "choreo/document/codegen/python.hpp"
#include "generators.hpp"

namespace choreo::document::codegen::java {

std::string RenderVariables(const EvaluatedDocument& document,
                            std::string_view package) {
  return ::choreo::document::codegen::detail::JavaGenerator().RenderVariables(
      document, package);
}

std::string RenderTrajectories(const EvaluatedDocument& document,
                               std::string_view package, bool useChoreoLib) {
  return ::choreo::document::codegen::detail::JavaGenerator()
      .RenderTrajectories(document, package, useChoreoLib, {});
}

void WriteFiles(const std::filesystem::path& directory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots) {
  ::choreo::document::codegen::detail::JavaGenerator().WriteFiles(
      directory, document, obsoleteRoots);
}

}  // namespace choreo::document::codegen::java

namespace choreo::document::codegen::cpp {

std::string RenderVariables(const EvaluatedDocument& document,
                            std::string_view nameSpace) {
  return detail::CppGenerator().RenderVariables(document, nameSpace);
}

std::string RenderTrajectories(const EvaluatedDocument& document,
                               std::string_view nameSpace, bool useChoreoLib,
                               std::string_view driveType) {
  return detail::CppGenerator().RenderTrajectories(document, nameSpace,
                                                   useChoreoLib, driveType);
}

void WriteFiles(const std::filesystem::path& directory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots) {
  detail::CppGenerator().WriteFiles(directory, document, obsoleteRoots);
}

}  // namespace choreo::document::codegen::cpp

namespace choreo::document::codegen::python {

std::string RenderVariables(const EvaluatedDocument& document,
                            std::string_view nameSpace) {
  return detail::PythonGenerator().RenderVariables(document, nameSpace);
}

std::string RenderTrajectories(const EvaluatedDocument& document,
                               bool useChoreoLib, std::string_view driveType,
                               std::string_view nameSpace) {
  return detail::PythonGenerator().RenderTrajectories(document, nameSpace,
                                                      useChoreoLib, driveType);
}

void WriteFiles(const std::filesystem::path& directory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots) {
  detail::PythonGenerator().WriteFiles(directory, document, obsoleteRoots);
}

}  // namespace choreo::document::codegen::python
