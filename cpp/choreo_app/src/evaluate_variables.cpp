// Copyright (c) Choreo contributors

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <type_traits>

#include "choreo/document/evaluation.hpp"
#include "choreo/document/json_validation.hpp"

namespace choreo::document {

bool Document::CanGenerate(const std::string& trajectoryId) const {
  const auto* trajectory = trajectories.find(trajectoryId);
  if (!variablesValid || !configValid || !trajectory ||
      trajectory->params.waypoints.size() < 2) {
    return false;
  }
  std::set<std::string> objects{project.uuid, trajectoryId};
  for (const auto& waypoint : trajectory->params.waypoints) {
    objects.insert(waypoint.uuid);
  }
  for (const auto& constraint : trajectory->params.constraints) {
    if (constraint.enabled) {
      objects.insert(constraint.uuid);
    }
  }
  for (const auto& event : trajectory->events) {
    if (event.enabled) {
      objects.insert(event.uuid);
    }
  }
  return std::none_of(diagnostics.begin(), diagnostics.end(),
                      [&](const auto& diagnostic) {
                        return objects.contains(diagnostic.objectId);
                      });
}

namespace evaluation {
namespace {

using Context = wpilib::expression::EvaluationContext;
using Variables = wpilib::expression::VariableDocumentResult;

const wpilib::expression::VariableInfo& Required(
    const Variables& variables, const std::string& path,
    wpilib::expression::VariableType type) {
  const auto found = std::find_if(
      variables.definitions.begin(), variables.definitions.end(),
      [&](const auto& variable) {
        const auto& definition = variable.definition;
        return definition.namespace_path + "." + definition.name == path;
      });
  if (found == variables.definitions.end() || found->type != type) {
    throw std::invalid_argument("missing or incorrectly typed declaration: " +
                                path);
  }
  return *found;
}

template <typename Dimension>
typename Dimension::Value Scalar(const Variables& variables,
                                 const std::string& path) {
  Required(variables, path, wpilib::expression::VariableType::quantity);
  const auto measurement =
      variables.context.evaluate(path, RuntimeDimension<Dimension>::unit);
  const auto value = FromMeasurement<Dimension>(measurement);
  if (!value || value->value() <= 0) {
    throw std::invalid_argument(path + " must be finite and strictly positive");
  }
  return *value;
}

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

RobotConfig MaterializeConfig(const Variables& variables) {
  RobotConfig config;
  config.mass = Scalar<dimension::Mass>(variables, "config.mass");
  config.inertia =
      Scalar<dimension::MomentOfInertia>(variables, "config.inertia");
  config.gearing =
      Scalar<dimension::Dimensionless>(variables, "config.gearing").value();
  config.radius = Scalar<dimension::Length>(variables, "config.radius");
  config.cof =
      Scalar<dimension::Dimensionless>(variables, "config.cof").value();
  config.bumpers = std::get<wpi::math::Polygon2d>(
      Required(variables, "config.bumpers",
               wpilib::expression::VariableType::polygon)
          .value);
  config.motor.freeSpeed =
      Scalar<dimension::AngularVelocity>(variables, "config.motor.freeSpeed");
  config.motor.stallTorque =
      Scalar<dimension::Torque>(variables, "config.motor.stallTorque");
  config.motor.kT =
      Scalar<dimension::TorqueConstant>(variables, "config.motor.kT");
  config.motor.kV =
      Scalar<dimension::BackEmfConstant>(variables, "config.motor.k_V");
  config.motor.supplyLimit =
      Scalar<dimension::Current>(variables, "config.motor.supplyLimit");
  config.motor.statorLimit =
      Scalar<dimension::Current>(variables, "config.motor.statorLimit");
  std::set<std::string> kinds;
  for (const auto& declaration : variables.declarations) {
    for (const auto* kind : {"differential", "swerve", "mecanum"}) {
      const auto path = std::string{"config.wheels."} + kind;
      if (declaration.namespace_path == path ||
          declaration.namespace_path.starts_with(path + ".")) {
        kinds.insert(kind);
      }
    }
  }
  if (kinds.size() != 1) {
    throw std::invalid_argument("config must define exactly one wheel kind");
  }
  if (kinds.contains("differential")) {
    config.driveType = DriveType::Differential;
    config.wheels.differential = DifferentialWheels{Scalar<dimension::Length>(
        variables, "config.wheels.differential.trackwidth")};
  } else if (kinds.contains("swerve")) {
    config.driveType = DriveType::Swerve;
    config.wheels.swerve = SwerveWheels{std::get<wpi::math::Polygon2d>(
        Required(variables, "config.wheels.swerve.positions",
                 wpilib::expression::VariableType::polygon)
            .value)};
  } else {
    config.driveType = DriveType::Mecanum;
    config.wheels.mecanum = MecanumWheels{std::get<wpi::math::Rectangle2d>(
        Required(variables, "config.wheels.mecanum.positions",
                 wpilib::expression::VariableType::rectangle)
            .value)};
  }
  return wpi::util::json{config}.get<RobotConfig>();
}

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

RobotMetrics EvaluateRobotMetrics(const Project& project) {
  if (!project.config) {
    throw std::invalid_argument("robot config is unavailable");
  }
  const auto config = wpi::util::json{*project.config}.get<RobotConfig>();
  double radius = 0;
  std::size_t motors = 4;
  if (config.wheels.differential) {
    radius = config.wheels.differential->trackwidth.value() / 2;
  } else {
    auto observe = [&](const auto& positions) {
      motors = positions.size();
      for (const auto& position : positions) {
        radius = std::max(
            radius, std::hypot(position.X().value(), position.Y().value()));
      }
    };
    if (config.wheels.swerve) {
      observe(config.wheels.swerve->positions.vertices());
    } else {
      const auto& rectangle = config.wheels.mecanum->positions;
      for (const int x : {-1, 1}) {
        for (const int y : {-1, 1}) {
          const auto position =
              wpi::math::Translation2d{rectangle.XWidth() / 2 * x,
                                       rectangle.YWidth() / 2 * y}
                  .RotateBy(rectangle.Center().Rotation()) +
              rectangle.Center().Translation();
          radius = std::max(
              radius, std::hypot(position.X().value(), position.Y().value()));
        }
      }
    }
  }
  if (radius <= 0) {
    throw std::invalid_argument("robot drive radius must be positive");
  }
  const double traction = 9.81 * config.cof;
  const double force = motors * config.motor.stallTorque.value() *
                       config.gearing / config.radius.value();
  const double speed =
      config.motor.freeSpeed.value() / config.gearing * config.radius.value();
  return {traction,
          force / config.mass.value(),
          speed,
          std::min(force / config.mass.value(), traction),
          speed / radius,
          std::min(force, config.mass.value() * traction) * radius /
              config.inertia.value()};
}

}  // namespace evaluation
}  // namespace choreo::document
