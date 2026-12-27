// Copyright (c) Choreo contributors

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>

#include <choreo/expression/evaluation/expression.hpp>
#include <choreo/expression/service/catalog.hpp>
#include <wpi/util/json.hpp>

namespace wpilib::expression {

using DeclaredVariables = std::map<std::string, CatalogType>;

// Declared variables do not need to be evaluated for completion.
ExpressionCatalog MakeCompletionCatalog(const ExpressionMetadata& metadata,
                                        const DeclaredVariables& variables);
DeclaredVariables DeclaredVariablesFromMetadata(
    const ExpressionMetadata& metadata);
wpi::util::json SerializeAnalysis(const ExpressionAnalysis& analysis);

// Each service owns one JSON-RPC session and its evaluation context.
class ExpressionService {
 public:
  using Sender = std::function<void(const wpi::util::json&)>;
  explicit ExpressionService(EvaluationContext context = {});
  void SetContext(EvaluationContext context);
  void SetDeclaredVariables(DeclaredVariables variables);
  // Returns an independent snapshot after initialization and before shutdown.
  EvaluationContext SnapshotContext() const;
  ExpressionAnalysis Analyze(std::string_view expression) const;
  void Receive(std::string_view message, const Sender& send);

 private:
  EvaluationContext m_context;
  DeclaredVariables m_variables;
  std::map<std::uint64_t, std::string> m_geometryHandles;
  std::uint64_t m_nextGeometryHandle = 0;
  bool m_initialized = false;
  bool m_shutdown = false;
};

}  // namespace wpilib::expression
