// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <memory>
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

struct VariableDocumentNamespace {
  std::string path;
  VariableDocumentSourceRange range;
};

struct VariableDocumentResult {
  std::vector<VariableDocumentDeclaration> declarations;
  std::vector<VariableDocumentNamespace> namespaces;
  std::vector<VariableInfo> definitions;
  EvaluationContext context;
};

/// Reuses successful initializer results between edits. Structural changes and
/// failed incremental evaluations fall back to full evaluation. Returned
/// contexts are independent snapshots. Evaluator copies share immutable cached
/// state; do not call evaluate concurrently on the same evaluator.
class VariableDocumentEvaluator {
 public:
  explicit VariableDocumentEvaluator(EvaluationContext base_context = {});
  /// Evaluates against the fixed constructor base.
  VariableDocumentResult evaluate(std::string_view source);
  /// Evaluates against the current published base. Reuse requires that it
  /// shares the exact context snapshot of the previous successful result.
  VariableDocumentResult evaluate(
      std::string_view source, const EvaluationContext& current_base_context);
  /// Number of initializer values reused by the most recent evaluation.
  std::size_t last_reused_count() const noexcept { return m_last_reused; }

 private:
  friend VariableDocumentResult evaluate_variable_document(
      std::string_view source, const EvaluationContext& base_context);
  VariableDocumentResult evaluate_impl(std::string_view source,
                                       const EvaluationContext& base_context,
                                       bool retain);
  struct Cache;
  EvaluationContext m_base_context;
  std::shared_ptr<const Cache> m_cache;
  std::size_t m_last_reused = 0;
  bool m_fixed_base_mode = true;
};

/// Parses and partially evaluates variable declarations.
///
/// Declarations use name = expression; or name: Type = expression; with a
/// scalar/geometry type or Quantity("unit-expression").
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
