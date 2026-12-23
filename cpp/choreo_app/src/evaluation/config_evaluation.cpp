// Copyright (c) Choreo contributors

#include "choreo/document/config_evaluation.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <string>
#include <variant>

#include "choreo/document/evaluation.hpp"

namespace choreo::document::evaluation {
namespace {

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

}  // namespace choreo::document::evaluation
