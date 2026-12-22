// Copyright (c) Choreo contributors

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <choreo/expression/evaluation/variable_document.hpp>

#include "choreo/document/document_content.hpp"

namespace choreo::document {

namespace evaluation {
namespace detail {
struct DocumentEvaluationCache;
class TrajectoryValues;
}  // namespace detail
}  // namespace evaluation

struct EvaluationDiagnostic {
  std::string objectId;
  std::string field;
  std::string message;
};

namespace evaluation {

struct State {
  wpilib::expression::EvaluationContext context;
  std::vector<wpilib::expression::VariableInfo> variables;
  std::vector<wpilib::expression::VariableDocumentDeclaration>
      variableDeclarations;
  std::vector<EvaluationDiagnostic> diagnostics;
  bool variablesValid = false;
  bool configValid = false;

  std::optional<RobotConfig> config;
  immer::map<std::string, std::shared_ptr<const detail::TrajectoryValues>>
      trajectoryValues;
  std::shared_ptr<const detail::DocumentEvaluationCache> cache;
};

}  // namespace evaluation

class Document : public DocumentContent {
 public:
  Document() = default;
  explicit Document(DocumentContent content)
      : DocumentContent{std::move(content)} {}

  evaluation::State evaluation;
};

}  // namespace choreo::document
