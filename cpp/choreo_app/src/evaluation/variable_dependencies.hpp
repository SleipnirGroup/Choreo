// Copyright (c) Choreo contributors

#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>

#include "choreo/document/store.hpp"

namespace choreo::document::evaluation::detail {

class VariableDependencies {
 public:
  static std::optional<VariableDependencies> Create(
      const Document& previous, const std::string& source,
      const wpilib::expression::VariableDocumentResult& current);

  bool CanReuseConfig(const Document& previous) const;
  bool CanReuse(const Trajectory& trajectory);

 private:
  VariableDependencies(const wpilib::expression::EvaluationContext& context,
                       std::set<std::string> changedIds);
  bool Unchanged(const std::string& expression);

  const wpilib::expression::EvaluationContext& context_;
  std::set<std::string> changedIds_;
  std::map<std::string, bool> expressions_;
};

}  // namespace choreo::document::evaluation::detail
