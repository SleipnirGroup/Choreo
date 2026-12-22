// Copyright (c) Choreo contributors

#include "variable_dependencies.hpp"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace choreo::document::evaluation::detail {
namespace {

using VariableDocument = wpilib::expression::VariableDocumentResult;
using Declaration = wpilib::expression::VariableDocumentDeclaration;

std::string Path(const Declaration& declaration) {
  return declaration.namespace_path.empty()
             ? declaration.name
             : declaration.namespace_path + "." + declaration.name;
}

std::optional<std::string> MaskExpressions(
    std::string source, const std::vector<Declaration>& declarations) {
  // Only initializer edits are eligible; namespace and declaration changes
  // can alter name resolution even when existing definitions are unchanged.
  for (auto it = declarations.rbegin(); it != declarations.rend(); ++it) {
    if (it->diagnostic || it->expression.empty() ||
        it->range.end > source.size()) {
      return std::nullopt;
    }
    const auto start = source.find(it->expression, it->range.start);
    if (start == std::string::npos ||
        start + it->expression.size() > it->range.end ||
        source.find(it->expression, start + 1) < it->range.end) {
      return std::nullopt;
    }
    source.replace(start, it->expression.size(), "$");
  }
  return source;
}

}  // namespace

VariableDependencies::VariableDependencies(
    const wpilib::expression::EvaluationContext& context,
    std::set<std::string> changedIds)
    : context_{context}, changedIds_{std::move(changedIds)} {}

std::optional<VariableDependencies> VariableDependencies::Create(
    const Document& previous, const std::string& source,
    const VariableDocument& current) {
  const auto& old = previous.evaluation.variableDeclarations;
  const auto oldMask = MaskExpressions(previous.variablesSource, old);
  const auto newMask = MaskExpressions(source, current.declarations);
  if (!oldMask || !newMask || *oldMask != *newMask ||
      old.size() != current.declarations.size()) {
    return std::nullopt;
  }

  std::map<std::string, std::string> oldIds;
  std::map<std::string, std::string> newIds;
  std::map<std::string, std::string> oldPaths;
  std::map<std::string, std::string> newPaths;
  std::set<std::string> changed;
  std::deque<std::string> pending;
  for (std::size_t i = 0; i < old.size(); ++i) {
    const auto& before = old[i];
    const auto& after = current.declarations[i];
    const auto path = Path(before);
    if (path != Path(after)) {
      return std::nullopt;
    }
    oldIds.emplace(path, before.id);
    newIds.emplace(path, after.id);
    oldPaths.emplace(before.id, path);
    newPaths.emplace(after.id, path);
    if (before.expression != after.expression && changed.insert(path).second) {
      pending.push_back(path);
    }
  }

  while (!pending.empty()) {
    const auto path = std::move(pending.front());
    pending.pop_front();
    const auto addDependents = [&](const auto& context, const auto& ids,
                                   const auto& paths) {
      for (const auto& id : context.find_references(ids.at(path))) {
        const auto& dependent = paths.at(id);
        if (changed.insert(dependent).second) {
          pending.push_back(dependent);
        }
      }
    };
    addDependents(previous.evaluation.context, oldIds, oldPaths);
    addDependents(current.context, newIds, newPaths);
  }

  std::set<std::string> changedIds;
  for (const auto& path : changed) {
    changedIds.insert(oldIds.at(path));
  }
  return VariableDependencies{previous.evaluation.context,
                              std::move(changedIds)};
}

bool VariableDependencies::CanReuseConfig(const Document& previous) const {
  return std::ranges::none_of(
      previous.evaluation.variableDeclarations, [&](const auto& d) {
        return (d.namespace_path == "config" ||
                d.namespace_path.starts_with("config.")) &&
               changedIds_.contains(d.id);
      });
}

bool VariableDependencies::Unchanged(const std::string& expression) {
  if (changedIds_.empty()) {
    return true;
  }
  if (const auto found = expressions_.find(expression);
      found != expressions_.end()) {
    return found->second;
  }
  const auto analysis = context_.analyze(expression);
  const bool unchanged =
      !analysis.diagnostic &&
      std::ranges::none_of(analysis.dependencies, [&](const auto& id) {
        return changedIds_.contains(id);
      });
  expressions_.emplace(expression, unchanged);
  return unchanged;
}

bool VariableDependencies::CanReuse(const Trajectory& trajectory) {
  const auto& parameters = trajectory.params;
  if (!Unchanged(parameters.targetDt.source)) {
    return false;
  }
  for (const auto& waypoint : parameters.waypoints) {
    if (!Unchanged(waypoint.pose.source)) {
      return false;
    }
  }
  for (const auto& constraint : parameters.constraints) {
    if (!constraint.enabled) {
      continue;
    }
    const bool unchanged = std::visit(
        [&](const auto& data) {
          using Data = std::remove_cvref_t<decltype(data)>;
          if constexpr (std::is_same_v<Data, constraints::MaxLinearVelocity> ||
                        std::is_same_v<Data,
                                       constraints::MaxLinearAcceleration> ||
                        std::is_same_v<Data, constraints::MaxAngularVelocity>) {
            return Unchanged(data.max.source);
          } else if constexpr (std::is_same_v<Data,
                                              constraints::HeadingConstraint>) {
            return Unchanged(data.heading.source) &&
                   Unchanged(data.tolerance.source);
          } else if constexpr (std::is_same_v<Data, constraints::PointAt>) {
            return Unchanged(data.target.source) &&
                   Unchanged(data.heading.source) &&
                   Unchanged(data.tolerance.source);
          } else {
            static_assert(std::is_same_v<Data, constraints::StopPoint>,
                          "Update variable dependency tracking");
            return true;
          }
        },
        constraint.data);
    if (!unchanged) {
      return false;
    }
  }
  for (const auto& event : trajectory.events) {
    if (event.enabled && !Unchanged(event.from.offset.source)) {
      return false;
    }
  }
  return true;
}

}  // namespace choreo::document::evaluation::detail
