// Copyright (c) Choreo contributors

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include <choreo/expression/evaluation/expression.hpp>
#include <choreo/expression/language_server.hpp>

namespace wpilib::expression {

using DeclaredVariables =
    std::map<std::string, choreo::expression::completion::Type>;

// Declared variables do not need to be evaluated for completion.
choreo::expression::completion::Catalog MakeCompletionCatalog(
    const ExpressionMetadata& metadata, const DeclaredVariables& variables);
DeclaredVariables DeclaredVariablesFromMetadata(
    const ExpressionMetadata& metadata);
wpi::util::json SerializeAnalysis(const ExpressionAnalysis& analysis);

// Each service owns one LSP session and its evaluation context. Receive accepts
// LSP JSON-RPC and the expression/analyze, expression/setVariables, and
// expression/setDeclarations and geometry handle extensions.
class ExpressionService {
 public:
  explicit ExpressionService(EvaluationContext context = {});
  void SetContext(EvaluationContext context);
  void SetDeclaredVariables(DeclaredVariables variables);
  ExpressionAnalysis Analyze(std::string_view expression) const;
  void Receive(std::string_view message,
               const choreo::expression::LanguageServer::Sender& send);

 private:
  EvaluationContext m_context;
  DeclaredVariables m_variables;
  std::map<std::uint64_t, std::string> m_geometryHandles;
  std::uint64_t m_nextGeometryHandle = 0;
  choreo::expression::LanguageServer m_server;
};

}  // namespace wpilib::expression
