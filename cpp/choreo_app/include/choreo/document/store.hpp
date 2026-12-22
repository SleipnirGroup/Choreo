// Copyright (c) Choreo contributors

#pragma once

#include <memory>
#include <string>
#include <vector>

#include <choreo/expression/evaluation/variable_document.hpp>
#include <immer/map.hpp>

#include "choreo/document/document.hpp"

namespace choreo::document {

namespace detail {
struct DocumentEvaluationCache;
}

struct EvaluationDiagnostic {
  std::string objectId;
  std::string field;
  std::string message;
};

class Document {
 public:
  Project project;
  immer::map<std::string, Trajectory> trajectories;
  std::string variablesSource;
  wpilib::expression::EvaluationContext context;
  std::vector<wpilib::expression::VariableInfo> variables;
  std::vector<wpilib::expression::VariableDocumentDeclaration>
      variableDeclarations;
  std::vector<EvaluationDiagnostic> diagnostics;
  bool variablesValid = false;
  bool configValid = false;

  bool CanGenerate(const std::string& trajectoryId) const;
  bool AreTrajectoryParametersDirty(const std::string& trajectoryId) const;
  bool IsTrajectoryConfigDirty(const std::string& trajectoryId) const;
  bool AreTrajectoryGenerationInputsDirty(
      const std::string& trajectoryId) const;

  // Evaluation-owned bookkeeping, rebuilt from the prior published snapshot.
  std::shared_ptr<const detail::DocumentEvaluationCache> evaluationCache;
};

}  // namespace choreo::document
