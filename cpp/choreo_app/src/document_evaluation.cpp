// Copyright (c) Choreo contributors

#include <algorithm>
#include <numbers>
#include <set>
#include <string>
#include <type_traits>
#include <utility>

#include "choreo/document/config_evaluation.hpp"
#include "choreo/document/evaluation.hpp"
#include "choreo/document/json_validation.hpp"

namespace choreo::document {

namespace evaluation {
namespace {

using Context = wpilib::expression::EvaluationContext;

template <typename Function>
void Diagnose(Document& document, const std::string& id,
              const std::string& field, Function&& function) {
  try {
    function();
  } catch (const std::exception& error) {
    document.diagnostics.push_back({id, field, error.what()});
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

void EvaluateParameters(Document& document, Trajectory& trajectory) {
  auto& parameters = trajectory.params;
  const auto& context = document.context;
  Diagnose(document, trajectory.uuid, "params.targetDt", [&] {
    Evaluate(parameters.targetDt, context);
    if (parameters.targetDt.value->value() <= 0) {
      throw std::invalid_argument("target interval must be positive");
    }
  });
  for (auto& waypoint : parameters.waypoints) {
    Diagnose(document, waypoint.uuid, "pose", [&] {
      waypoint.pose.value = context.evaluate_pose(waypoint.pose.source);
    });
    if (&waypoint != &parameters.waypoints.back() &&
        waypoint.overrideIntervals && waypoint.intervals < 1) {
      document.diagnostics.push_back(
          {waypoint.uuid, "intervals",
           "manual interval count must be positive"});
    }
  }
  for (auto& constraint : parameters.constraints) {
    if (!constraint.enabled) {
      continue;
    }
    Diagnose(document, constraint.uuid, "constraint", [&] {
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
            if constexpr (std::is_same_v<Data,
                                         constraints::MaxLinearVelocity> ||
                          std::is_same_v<Data,
                                         constraints::MaxLinearAcceleration> ||
                          std::is_same_v<Data,
                                         constraints::MaxAngularVelocity>) {
              Evaluate(data.max, context);
              if (data.max.value->value() < 0) {
                throw std::invalid_argument("maximum must be nonnegative");
              }
            } else if constexpr (std::is_same_v<
                                     Data, constraints::HeadingConstraint>) {
              data.heading.value =
                  context.evaluate_rotation(data.heading.source);
              Evaluate(data.tolerance, context);
              Tolerance(data.tolerance);
            } else if constexpr (std::is_same_v<Data, constraints::PointAt>) {
              data.target.value =
                  context.evaluate_translation(data.target.source);
              data.heading.value =
                  context.evaluate_rotation(data.heading.source);
              Evaluate(data.tolerance, context);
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
      Evaluate(event.from.offset, context);
    });
  }
}

}  // namespace

Document EvaluateDocument(const Document& document) {
  Document result = document;
  result.diagnostics.clear();
  result.variablesValid = false;
  result.configValid = false;
  std::set<std::string> ids;
  auto identity = [&](const std::string& id) {
    detail::CheckUuid(id);
    if (!ids.insert(id).second) {
      throw std::invalid_argument("UUID is duplicated throughout project: " +
                                  id);
    }
  };
  identity(result.project.uuid);
  auto variables = wpilib::expression::evaluate_variable_document(
      result.variablesSource, result.context);
  result.variables = variables.definitions;
  for (const auto& declaration : variables.declarations) {
    if (declaration.diagnostic) {
      result.diagnostics.push_back(
          {result.project.uuid, "variables", declaration.diagnostic->message});
    }
  }
  result.variablesValid = result.diagnostics.empty();
  if (result.variablesValid) {
    result.context = variables.context;
    Diagnose(result, result.project.uuid, "config", [&] {
      result.project.config = MaterializeConfig(variables);
      result.configValid = true;
    });
  }
  for (const auto& [id, original] : document.trajectories) {
    identity(id);
    if (id != original.uuid) {
      throw std::invalid_argument("trajectory key does not match UUID");
    }
    auto trajectory = original;
    for (const auto& waypoint : trajectory.params.waypoints) {
      identity(waypoint.uuid);
    }
    for (const auto& constraint : trajectory.params.constraints) {
      identity(constraint.uuid);
    }
    for (const auto& event : trajectory.events) {
      identity(event.uuid);
    }
    if (result.variablesValid) {
      EvaluateParameters(result, trajectory);
    }
    result.trajectories = result.trajectories.set(id, std::move(trajectory));
  }
  return result;
}

}  // namespace evaluation
}  // namespace choreo::document
