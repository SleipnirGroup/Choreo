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
    cyclic_dependency,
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

/// Parses and partially evaluates C++-style variable declarations.
///
/// Supported declarations use an explicit scalar/geometry type, or
/// Quantity<unit-expression>, followed by a name, initializer, and semicolon.
/// Namespace blocks and C++ line/block comments are supported. The first
/// declaration of a qualified name owns it even when it cannot be evaluated.
/// Successful independent declarations are retained when others fail.
/// Existing structured definitions in base_context are replaced; directly
/// assigned values (set_variable) remain available as base globals unless the
/// document owns their root name. Prior types and failed values never fall
/// back.
VariableDocumentResult evaluate_variable_document(
    std::string_view source, const EvaluationContext& base_context = {});

}  // namespace wpilib::expression
