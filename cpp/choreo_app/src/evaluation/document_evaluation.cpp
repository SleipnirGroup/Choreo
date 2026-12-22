// Copyright (c) Choreo contributors

#include <algorithm>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "choreo/document/config_evaluation.hpp"
#include "choreo/document/evaluation.hpp"
#include "choreo/document/json_validation.hpp"
#include "trajectory_values.hpp"
#include "variable_dependencies.hpp"

namespace choreo::document::evaluation {

namespace detail {

struct DocumentEvaluationCache {
  immer::map<std::string, std::string> owners;
  std::shared_ptr<const wpilib::expression::VariableDocumentEvaluator>
      variableEvaluator;
};

}  // namespace detail

namespace {

using Context = wpilib::expression::EvaluationContext;

template <typename Function>
void ForEachTrajectoryIdentity(const std::string& id,
                               const Trajectory& trajectory,
                               Function&& function) {
  function(id);
  for (const auto& waypoint : trajectory.params.waypoints) {
    function(waypoint.uuid);
  }
  for (const auto& constraint : trajectory.params.constraints) {
    function(constraint.uuid);
  }
  for (const auto& event : trajectory.events) {
    function(event.uuid);
  }
}

bool SameTrajectoryIdentities(const Trajectory& a, const Trajectory& b) {
  const auto sameIds = [](const auto& left, const auto& right) {
    return std::ranges::equal(left, right, [](const auto& x, const auto& y) {
      return x.uuid == y.uuid;
    });
  };
  return a.uuid == b.uuid && sameIds(a.params.waypoints, b.params.waypoints) &&
         sameIds(a.params.constraints, b.params.constraints) &&
         sameIds(a.events, b.events);
}

std::shared_ptr<detail::DocumentEvaluationCache> ValidateIdentities(
    const DocumentContent& document, const Document* previous) {
  auto index = std::make_shared<detail::DocumentEvaluationCache>();
  const bool incremental = previous && previous->evaluation.cache;
  if (incremental) {
    index->owners = previous->evaluation.cache->owners;
    index->variableEvaluator = previous->evaluation.cache->variableEvaluator;
    if (previous->project.uuid != document.project.uuid) {
      index->owners = index->owners.erase(previous->project.uuid);
    }
    for (const auto& [id, trajectory] : previous->trajectories) {
      const auto* next = document.trajectories.find(id);
      if (!next || (next != &trajectory &&
                    !SameTrajectoryIdentities(trajectory, *next))) {
        ForEachTrajectoryIdentity(id, trajectory, [&](const auto& objectId) {
          index->owners = index->owners.erase(objectId);
        });
      }
    }
  }
  auto add = [&](const std::string& id, const std::string& owner) {
    ::choreo::document::detail::CheckUuid(id);
    if (index->owners.find(id)) {
      throw std::invalid_argument("UUID is duplicated throughout project: " +
                                  id);
    }
    index->owners = index->owners.set(id, owner);
  };
  if (!incremental || previous->project.uuid != document.project.uuid) {
    add(document.project.uuid, {});
  }
  for (const auto& [id, trajectory] : document.trajectories) {
    if (incremental) {
      const auto* old = previous->trajectories.find(id);
      if (old &&
          (old == &trajectory || SameTrajectoryIdentities(*old, trajectory))) {
        continue;
      }
    }
    if (id != trajectory.uuid) {
      throw std::invalid_argument("trajectory key does not match UUID");
    }
    ForEachTrajectoryIdentity(id, trajectory,
                              [&](const auto& objectId) { add(objectId, id); });
  }
  return index;
}

template <typename Function>
void Diagnose(Document& document, const std::string& id,
              const std::string& field, Function&& function) {
  try {
    function();
  } catch (const std::exception& error) {
    document.evaluation.diagnostics.push_back({id, field, error.what()});
  }
}

template <typename Dimension>
void Evaluate(Expression<Dimension>& expression, const Context& context) {
  const auto value = FromMeasurement<Dimension>(
      context.evaluate(expression.source, RuntimeDimension<Dimension>::unit));
  if (!value) {
    throw std::invalid_argument("expression has incorrect dimension or value");
  }
  expression.value = value;
}

template <typename Value, typename Function>
void EvaluateOrReuse(Expression<Value>& expression,
                     const Expression<Value>* previous, Function&& evaluate) {
  if (previous && previous->value && expression.source == previous->source) {
    expression.value = previous->value;
  } else {
    evaluate();
  }
}

void Tolerance(const Expression<dimension::Angle>& expression) {
  if (!expression.value || expression.value->value() < 0 ||
      expression.value->value() > std::numbers::pi) {
    throw std::invalid_argument("tolerance must be between zero and pi");
  }
}

void Reference(const WaypointId& reference, const Parameters& parameters) {
  if (const auto* id = std::get_if<std::string>(&reference)) {
    if (std::none_of(
            parameters.waypoints.begin(), parameters.waypoints.end(),
            [&](const auto& waypoint) { return waypoint.uuid == *id; })) {
      throw std::invalid_argument("unknown waypoint UUID: " + *id);
    }
  } else if (parameters.waypoints.empty()) {
    throw std::invalid_argument("waypoint boundary requires a waypoint");
  }
}

void EvaluateParameters(
    Document& document, Trajectory& trajectory, const Trajectory* previous,
    const std::unordered_map<
        std::string, std::vector<const EvaluationDiagnostic*>>& diagnostics) {
  auto& parameters = trajectory.params;
  const auto& context = document.evaluation.context;
  const auto reusable = [&](const std::string& id, const char* field) {
    const auto found = diagnostics.find(id);
    return found == diagnostics.end() ||
           std::none_of(found->second.begin(), found->second.end(),
                        [&](const auto* d) { return d->field == field; });
  };
  std::unordered_map<std::string, const Waypoint*> previousWaypoints;
  std::unordered_map<std::string, const constraints::Constraint*>
      previousConstraints;
  std::unordered_map<std::string, const EventMarker*> previousEvents;
  if (previous) {
    for (const auto& waypoint : previous->params.waypoints) {
      previousWaypoints.emplace(waypoint.uuid, &waypoint);
    }
    for (const auto& constraint : previous->params.constraints) {
      previousConstraints.emplace(constraint.uuid, &constraint);
    }
    for (const auto& event : previous->events) {
      previousEvents.emplace(event.uuid, &event);
    }
  }
  Diagnose(document, trajectory.uuid, "params.targetDt", [&] {
    const auto* old = previous && reusable(trajectory.uuid, "params.targetDt")
                          ? &previous->params.targetDt
                          : nullptr;
    EvaluateOrReuse(parameters.targetDt, old,
                    [&] { Evaluate(parameters.targetDt, context); });
    if (parameters.targetDt.value->value() <= 0) {
      throw std::invalid_argument("target interval must be positive");
    }
  });
  for (auto& waypoint : parameters.waypoints) {
    Diagnose(document, waypoint.uuid, "pose", [&] {
      const auto found = previousWaypoints.find(waypoint.uuid);
      const auto* old =
          found != previousWaypoints.end() && reusable(waypoint.uuid, "pose")
              ? &found->second->pose
              : nullptr;
      EvaluateOrReuse(waypoint.pose, old, [&] {
        waypoint.pose.value = context.evaluate_pose(waypoint.pose.source);
      });
    });
    if (&waypoint != &parameters.waypoints.back() &&
        waypoint.overrideIntervals && waypoint.intervals < 1) {
      document.evaluation.diagnostics.push_back(
          {waypoint.uuid, "intervals",
           "manual interval count must be positive"});
    }
  }
  for (auto& constraint : parameters.constraints) {
    if (!constraint.enabled) {
      continue;
    }
    Diagnose(document, constraint.uuid, "constraint", [&] {
      const auto found = previousConstraints.find(constraint.uuid);
      const auto* old = found != previousConstraints.end() &&
                                found->second->enabled &&
                                reusable(constraint.uuid, "constraint")
                            ? found->second
                            : nullptr;
      Reference(constraint.from, parameters);
      if (constraint.to) {
        Reference(*constraint.to, parameters);
        if (std::holds_alternative<constraints::StopPoint>(constraint.data)) {
          throw std::invalid_argument("stop point cannot apply to a range");
        }
      }
      std::visit(
          [&](auto& data) {
            using Data = std::remove_cvref_t<decltype(data)>;
            const auto* oldData = old ? std::get_if<Data>(&old->data) : nullptr;
            if constexpr (std::is_same_v<Data,
                                         constraints::MaxLinearVelocity> ||
                          std::is_same_v<Data,
                                         constraints::MaxLinearAcceleration> ||
                          std::is_same_v<Data,
                                         constraints::MaxAngularVelocity>) {
              EvaluateOrReuse(data.max, oldData ? &oldData->max : nullptr,
                              [&] { Evaluate(data.max, context); });
              if (data.max.value->value() < 0) {
                throw std::invalid_argument("maximum must be nonnegative");
              }
            } else if constexpr (std::is_same_v<
                                     Data, constraints::HeadingConstraint>) {
              EvaluateOrReuse(
                  data.heading, oldData ? &oldData->heading : nullptr, [&] {
                    data.heading.value =
                        context.evaluate_rotation(data.heading.source);
                  });
              EvaluateOrReuse(data.tolerance,
                              oldData ? &oldData->tolerance : nullptr,
                              [&] { Evaluate(data.tolerance, context); });
              Tolerance(data.tolerance);
            } else if constexpr (std::is_same_v<Data, constraints::PointAt>) {
              EvaluateOrReuse(
                  data.target, oldData ? &oldData->target : nullptr, [&] {
                    data.target.value =
                        context.evaluate_translation(data.target.source);
                  });
              EvaluateOrReuse(
                  data.heading, oldData ? &oldData->heading : nullptr, [&] {
                    data.heading.value =
                        context.evaluate_rotation(data.heading.source);
                  });
              EvaluateOrReuse(data.tolerance,
                              oldData ? &oldData->tolerance : nullptr,
                              [&] { Evaluate(data.tolerance, context); });
              Tolerance(data.tolerance);
            }
          },
          constraint.data);
    });
  }
  for (auto& event : trajectory.events) {
    if (!event.enabled) {
      continue;
    }
    Diagnose(document, event.uuid, "from", [&] {
      Reference(event.from.target, parameters);
      const auto found = previousEvents.find(event.uuid);
      const auto* old = found != previousEvents.end() &&
                                found->second->enabled &&
                                reusable(event.uuid, "from")
                            ? &found->second->from.offset
                            : nullptr;
      EvaluateOrReuse(event.from.offset, old,
                      [&] { Evaluate(event.from.offset, context); });
    });
  }
}

}  // namespace

namespace {

Document EvaluateDocumentImpl(const DocumentContent& document,
                              const State& initial, const Document* previous) {
  Document result{document};
  result.evaluation = initial;
  if (!previous && !result.evaluation.config) {
    result.evaluation.config = document.project.config;
  }
  result.project.config.reset();
  for (const auto& [id, values] : initial.trajectoryValues) {
    if (!document.trajectories.find(id)) {
      result.evaluation.trajectoryValues =
          result.evaluation.trajectoryValues.erase(id);
    }
  }
  result.evaluation.diagnostics.clear();
  result.evaluation.variablesValid = false;
  result.evaluation.configValid = false;
  const auto evaluationCache = ValidateIdentities(document, previous);
  result.evaluation.cache = evaluationCache;
  std::unordered_map<std::string, std::vector<const EvaluationDiagnostic*>>
      previousDiagnostics;
  std::unordered_map<std::string, std::vector<const EvaluationDiagnostic*>>
      previousDiagnosticsByObject;
  if (previous && previous->evaluation.cache) {
    for (const auto& diagnostic : previous->evaluation.diagnostics) {
      previousDiagnosticsByObject[diagnostic.objectId].push_back(&diagnostic);
      const auto* owner =
          previous->evaluation.cache->owners.find(diagnostic.objectId);
      if (owner && !owner->empty()) {
        previousDiagnostics[*owner].push_back(&diagnostic);
      }
    }
  }
  const bool reuseVariables =
      previous && previous->evaluation.variablesValid &&
      previous->evaluation.configValid &&
      result.variablesSource == previous->variablesSource;
  std::optional<detail::VariableDependencies> dependencies;
  if (reuseVariables) {
    result.evaluation.variables = previous->evaluation.variables;
    result.evaluation.variableDeclarations =
        previous->evaluation.variableDeclarations;
    result.evaluation.context = previous->evaluation.context;
    result.evaluation.variablesValid = true;
    result.evaluation.configValid = true;
    result.evaluation.config = previous->evaluation.config;
  } else {
    auto evaluator = evaluationCache->variableEvaluator
                         ? *evaluationCache->variableEvaluator
                         : wpilib::expression::VariableDocumentEvaluator{
                               result.evaluation.context};
    auto variables =
        evaluator.evaluate(result.variablesSource, result.evaluation.context);
    evaluationCache->variableEvaluator =
        std::make_shared<const wpilib::expression::VariableDocumentEvaluator>(
            std::move(evaluator));
    result.evaluation.variables = variables.definitions;
    result.evaluation.variableDeclarations = variables.declarations;
    for (const auto& declaration : variables.declarations) {
      if (declaration.diagnostic) {
        result.evaluation.diagnostics.push_back(
            {result.project.uuid, "variables",
             declaration.diagnostic->message});
      }
    }
    result.evaluation.variablesValid = result.evaluation.diagnostics.empty();
    if (result.evaluation.variablesValid) {
      result.evaluation.context = variables.context;
      if (previous && previous->evaluation.variablesValid &&
          previous->evaluation.configValid) {
        auto tracked = detail::VariableDependencies::Create(
            *previous, result.variablesSource, variables);
        if (tracked) {
          dependencies.emplace(std::move(*tracked));
        }
      }
      if (dependencies && dependencies->CanReuseConfig(*previous)) {
        result.evaluation.config = previous->evaluation.config;
        result.evaluation.configValid = true;
      } else {
        Diagnose(result, result.project.uuid, "config", [&] {
          result.evaluation.config = MaterializeConfig(variables);
          result.evaluation.configValid = true;
        });
      }
      if (!result.evaluation.configValid) {
        dependencies.reset();
      }
    }
  }
  for (const auto& [id, original] : document.trajectories) {
    if (previous &&
        (previous->evaluation.diagnostics.empty() ||
         previous->evaluation.cache) &&
        previous->trajectories.find(id) == &original &&
        (reuseVariables ||
         (dependencies && dependencies->CanReuse(original)))) {
      if (const auto found = previousDiagnostics.find(id);
          found != previousDiagnostics.end()) {
        for (const auto* diagnostic : found->second) {
          result.evaluation.diagnostics.push_back(*diagnostic);
        }
      }
      continue;
    }
    auto trajectory = original;
    const bool containedValues = detail::TrajectoryValues::Clear(trajectory);
    const auto* oldValues = initial.trajectoryValues.find(id);
    if (oldValues && *oldValues) {
      (*oldValues)->RestoreMatching(trajectory);
    } else if (!previous) {
      trajectory = original;
    }
    if (initial.cache) {
      std::set<std::string> owners;
      ForEachTrajectoryIdentity(id, trajectory, [&](const auto& objectId) {
        const auto* owner = initial.cache->owners.find(objectId);
        if (owner && !owner->empty() && *owner != id) {
          owners.insert(*owner);
        }
      });
      for (const auto& owner : owners) {
        const auto* values = initial.trajectoryValues.find(owner);
        if (values && *values) {
          (*values)->RestoreMatching(trajectory, false);
        }
      }
    }
    std::optional<Trajectory> previousTrajectory;
    if (reuseVariables && previous && oldValues && *oldValues) {
      if (const auto* old = previous->trajectories.find(id)) {
        previousTrajectory.emplace();
        previousTrajectory->params = old->params;
        previousTrajectory->events = old->events;
        (*oldValues)->RestoreMatching(*previousTrajectory);
      }
    }
    if (result.evaluation.variablesValid) {
      EvaluateParameters(result, trajectory,
                         previousTrajectory ? &*previousTrajectory : nullptr,
                         previousDiagnosticsByObject);
    }
    result.evaluation.trajectoryValues = result.evaluation.trajectoryValues.set(
        id,
        std::make_shared<const detail::TrajectoryValues>(
            trajectory, oldValues && *oldValues ? oldValues->get() : nullptr));
    if (containedValues) {
      detail::TrajectoryValues::Clear(trajectory);
      result.trajectories = result.trajectories.set(id, std::move(trajectory));
    }
  }
  return result;
}

}  // namespace

Document EvaluateDocument(const Document& document) {
  return EvaluateDocumentImpl(document, document.evaluation, nullptr);
}

Document EvaluateDocument(const DocumentContent& document) {
  return EvaluateDocumentImpl(document, State{}, nullptr);
}

Document EvaluateDocumentIncremental(const DocumentContent& document,
                                     const Document& previous) {
  return EvaluateDocumentImpl(document, previous.evaluation, &previous);
}

Project MaterializeProject(const Document& document) {
  auto project = document.project;
  if (!project.config) {
    project.config = document.evaluation.config;
  }
  return project;
}

Trajectory MaterializeTrajectory(const Document& document,
                                 const std::string& trajectoryId) {
  const auto* source = document.trajectories.find(trajectoryId);
  if (!source) {
    throw std::invalid_argument("trajectory not found: " + trajectoryId);
  }
  auto result = *source;
  if (const auto* values =
          document.evaluation.trajectoryValues.find(trajectoryId);
      values && *values) {
    (*values)->RestoreMatching(result);
  }
  return result;
}

Parameters MaterializeParameters(const Document& document,
                                 const std::string& trajectoryId) {
  const auto* source = document.trajectories.find(trajectoryId);
  if (!source) {
    throw std::invalid_argument("trajectory not found: " + trajectoryId);
  }
  Trajectory result;
  result.params = source->params;
  result.events = source->events;
  if (const auto* values =
          document.evaluation.trajectoryValues.find(trajectoryId);
      values && *values) {
    (*values)->RestoreMatching(result);
  }
  return std::move(result.params);
}

DocumentContent MaterializeContent(const Document& document) {
  DocumentContent result = document;
  result.project = MaterializeProject(document);
  for (const auto& [id, trajectory] : document.trajectories) {
    result.trajectories =
        result.trajectories.set(id, MaterializeTrajectory(document, id));
  }
  return result;
}

}  // namespace choreo::document::evaluation
