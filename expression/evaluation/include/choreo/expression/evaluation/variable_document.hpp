// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "choreo/expression/evaluation/expression.hpp"

namespace wpilib::expression {

struct VariableDocumentSourceRange {
  std::size_t start;
  std::size_t end;
};

struct VariableDocumentDiagnostic {
  enum class Kind {
    syntax,
    invalid_type,
    duplicate,
    evaluation,
    forward_reference,
    unavailable_dependency
  };

  Kind kind;
  std::string message;
  VariableDocumentSourceRange range;
};

struct VariableDocumentDeclaration {
  std::string id;
  std::string namespace_path;
  std::string name;
  std::string type_name;
  std::string expression;
  VariableDocumentSourceRange range;
  std::optional<VariableDocumentDiagnostic> diagnostic;
};

struct VariableDocumentResult {
  std::vector<VariableDocumentDeclaration> declarations;
  std::vector<VariableInfo> definitions;
  EvaluationContext context;
};

/// Parses and partially evaluates variable declarations.
///
/// Declarations use name: Type = expression; with a scalar/geometry type or
/// Quantity("unit-expression").
/// Namespace blocks and C++ line/block comments are supported. The first
/// declaration of a qualified name owns it even when it cannot be evaluated.
/// Initializers may reference only earlier declarations, using their full
/// paths from the document root. Built-in names are reserved at every level.
/// Successful independent declarations are retained when others fail.
/// Existing structured definitions in base_context are replaced; directly
/// assigned values (set_variable) remain available as base globals unless the
/// document owns their root name. Prior types and failed values never fall
/// back.
VariableDocumentResult evaluate_variable_document(
    std::string_view source, const EvaluationContext& base_context = {});

}  // namespace wpilib::expression
