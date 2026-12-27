// Copyright (c) Choreo contributors

#include "choreo/document/service.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <choreo/document/dimension.hpp>
#include <choreo/document/robot_config.hpp>
#include <choreo/document/trajectory.hpp>
#include <choreo/expression/evaluation/variable_document.hpp>
#include <units/units.hpp>

namespace choreo::document {
namespace {

using Json = wpi::util::json;
using wpilib::expression::EvaluationContext;
using wpilib::expression::VariableValue;

template <typename Dimension>
struct RuntimeDimension;

template <int Meter, int Kilogram, int Second, int Ampere, int Kelvin, int Mole,
          int Candela, int Radian>
struct RuntimeDimension<dimension::Dimension<Meter, Kilogram, Second, Ampere,
                                             Kelvin, Mole, Candela, Radian>> {
  static constexpr units::precise_unit unit{
      units::detail::unit_data{Meter, Kilogram, Second, Ampere, Kelvin, Mole,
                               Candela, 0, 0, Radian, 0, 0, 0, 0}};
};

VariableValue Evaluate(const EvaluationContext& context,
                       const std::string& path) {
  auto analysis = context.analyze(path);
  if (analysis.diagnostic || !analysis.value) {
    throw std::invalid_argument("missing or invalid declaration: " + path);
  }
  auto* value = std::get_if<VariableValue>(&*analysis.value);
  if (!value) {
    throw std::invalid_argument("incorrect declaration type: " + path);
  }
  return std::move(*value);
}

template <typename Dimension>
typename Dimension::Value Quantity(const EvaluationContext& context,
                                   const std::string& path) {
  const auto value = Evaluate(context, path);
  const auto* measurement = std::get_if<units::precise_measurement>(&value);
  if (!measurement || measurement->units().base_units() !=
                          RuntimeDimension<Dimension>::unit.base_units()) {
    throw std::invalid_argument("incorrect declaration dimension: " + path);
  }
  const auto si = measurement->value() * measurement->units().multiplier();
  if (!std::isfinite(si)) {
    throw std::invalid_argument(path + " must be finite");
  }
  return typename Dimension::Value{si};
}

template <typename Dimension>
typename Dimension::Value Scalar(const EvaluationContext& context,
                                 const std::string& path) {
  const auto value = Quantity<Dimension>(context, path);
  if (value.value() <= 0) {
    throw std::invalid_argument(path + " must be strictly positive");
  }
  return value;
}

template <typename Geometry>
Geometry GeometryValue(const EvaluationContext& context,
                       const std::string& path) {
  const auto value = Evaluate(context, path);
  const auto* geometry = std::get_if<Geometry>(&value);
  if (!geometry) {
    throw std::invalid_argument("incorrect declaration type: " + path);
  }
  return *geometry;
}

RobotConfig MaterializeConfig(const EvaluationContext& context) {
  RobotConfig config;
  config.mass = Scalar<dimension::Mass>(context, "config.mass");
  config.inertia =
      Scalar<dimension::MomentOfInertia>(context, "config.inertia");
  config.gearing =
      Scalar<dimension::Dimensionless>(context, "config.gearing").value();
  config.radius = Scalar<dimension::Length>(context, "config.radius");
  config.cof = Scalar<dimension::Dimensionless>(context, "config.cof").value();
  config.bumpers =
      GeometryValue<wpi::math::Polygon2d>(context, "config.bumpers");
  config.motor.freeSpeed =
      Scalar<dimension::AngularVelocity>(context, "config.motor.freeSpeed");
  config.motor.stallTorque =
      Scalar<dimension::Torque>(context, "config.motor.stallTorque");
  config.motor.kT =
      Scalar<dimension::TorqueConstant>(context, "config.motor.kT");
  config.motor.kV =
      Scalar<dimension::BackEmfConstant>(context, "config.motor.k_V");
  config.motor.supplyLimit =
      Scalar<dimension::Current>(context, "config.motor.supplyLimit");
  config.motor.statorLimit =
      Scalar<dimension::Current>(context, "config.motor.statorLimit");

  std::set<std::string> kinds;
  for (const auto& variable : context.get_variables()) {
    const auto& definition = variable.definition;
    const auto name = definition.namespace_path + "." + definition.name;
    for (const auto* kind : {"differential", "swerve", "mecanum"}) {
      const auto prefix = std::string{"config."} + kind + ".";
      if (name.starts_with(prefix)) {
        kinds.insert(kind);
      }
    }
  }
  if (kinds.size() != 1) {
    throw std::invalid_argument("config must define exactly one drive kind");
  }
  if (kinds.contains("mecanum")) {
    throw std::invalid_argument("mecanum config is not supported");
  }
  if (kinds.contains("differential")) {
    config.driveType = DriveType::Differential;
    config.differential = DifferentialWheels{
        Scalar<dimension::Length>(context, "config.differential.trackwidth")};
  } else {
    config.driveType = DriveType::Swerve;
    config.swerve = SwerveWheels{GeometryValue<wpi::math::Polygon2d>(
        context, "config.swerve.positions")};
  }
  config.ToJson();
  return config;
}

template <typename Dimension>
void EvaluateQuantity(const EvaluationContext& context,
                      Expression<Dimension>& expression) {
  expression.value = Quantity<Dimension>(context, expression.source);
}

template <typename Geometry>
void EvaluateGeometry(const EvaluationContext& context,
                      Expression<Geometry>& expression) {
  expression.value = GeometryValue<Geometry>(context, expression.source);
}

Trajectory MaterializeTrajectory(const EvaluationContext& context,
                                 Trajectory trajectory) {
  EvaluateQuantity(context, trajectory.params.targetDt);
  for (auto& waypoint : trajectory.params.waypoints) {
    EvaluateGeometry(context, waypoint.pose);
  }
  for (auto& constraint : trajectory.params.constraints) {
    if (!constraint.enabled) {
      continue;
    }
    std::visit(
        [&](auto& data) {
          using Type = std::remove_cvref_t<decltype(data)>;
          if constexpr (std::is_same_v<Type, constraints::PointAt>) {
            EvaluateGeometry(context, data.target);
            EvaluateGeometry(context, data.heading);
            EvaluateQuantity(context, data.tolerance);
          } else if constexpr (std::is_same_v<Type,
                                              constraints::HeadingConstraint>) {
            EvaluateGeometry(context, data.heading);
            EvaluateQuantity(context, data.tolerance);
          } else if constexpr (!std::is_same_v<Type, constraints::StopPoint>) {
            EvaluateQuantity(context, data.max);
          }
        },
        constraint.data);
  }
  for (auto& event : trajectory.events) {
    if (event.enabled) {
      EvaluateQuantity(context, event.from.offset);
    }
  }
  return trajectory;
}

}  // namespace

void DocumentService::Receive(std::string_view message, const Sender& send) {
  Json request;
  try {
    request = Json::parse_or_throw(message);
  } catch (const std::exception&) {
    expression_.Receive(message, send);
    return;
  }
  const bool custom_method =
      request.is_object() && request.contains("method") &&
      request.at("method").is_string() &&
      (request.at("method").get_string() == "choreo/evaluateConfig" ||
       request.at("method").get_string() == "choreo/evaluateGeneration" ||
       request.at("method").get_string() == "choreo/codegenDeclarations");
  if (!custom_method) {
    const bool updates_document =
        request.is_object() && request.contains("method") &&
        request.at("method").is_string() &&
        request.at("method").get_string() == "expression/setVariableDocument";
    const bool resets_context =
        request.is_object() && request.contains("method") &&
        request.at("method").is_string() &&
        (request.at("method").get_string() == "expression/setVariables" ||
         request.at("method").get_string() == "shutdown" ||
         request.at("method").get_string() == "exit");
    if (updates_document || resets_context) {
      current_variables_valid_ = false;
      current_variables_source_.clear();
    }
    expression_.Receive(message, [&](const Json& response) {
      if (updates_document && response.contains("result") &&
          response.at("result").contains("diagnostics") &&
          response.at("result").at("diagnostics").get_array().empty()) {
        current_variables_valid_ = true;
        current_variables_source_ =
            request.at("params").at("source").get_string();
      }
      send(response);
    });
    return;
  }

  const bool has_id = request.contains("id");
  const auto id = has_id ? request.at("id") : Json{nullptr};
  const auto fail = [&](int code, std::string_view text) {
    if (has_id) {
      send(Json::object("jsonrpc", "2.0", "id", id, "error",
                        Json::object("code", code, "message", text)));
    } else {
      send(Json::object("jsonrpc", "2.0", "method", "window/logMessage",
                        "params", Json::object("type", 1, "message", text)));
    }
  };
  if (!request.contains("jsonrpc") || !request.at("jsonrpc").is_string() ||
      request.at("jsonrpc").get_string() != "2.0" ||
      (has_id && !id.is_string() && !id.is_number() && !id.is_null())) {
    expression_.Receive(message, send);
    return;
  }
  try {
    request.at("params").get_object();
    const auto context = expression_.SnapshotContext();
    if (!current_variables_valid_) {
      throw std::invalid_argument("current variables document is invalid");
    }
    {
      Json result;
      if (request.at("method").get_string() == "choreo/codegenDeclarations") {
        const auto document = wpilib::expression::evaluate_variable_document(
            current_variables_source_);
        std::vector<std::pair<std::size_t, Json>> entries;
        for (const auto& entry : document.namespaces) {
          entries.emplace_back(
              entry.range.start,
              Json::object("kind", "namespace", "path", entry.path));
        }
        for (const auto& entry : document.declarations) {
          if (entry.diagnostic) {
            throw std::invalid_argument("variables document is invalid");
          }
          entries.emplace_back(
              entry.range.start,
              Json::object("kind", "variable", "name", entry.name, "namespace",
                           entry.namespace_path));
        }
        std::sort(entries.begin(), entries.end(),
                  [](const auto& left, const auto& right) {
                    return left.first < right.first;
                  });
        result = Json::array();
        for (auto& [_, entry] : entries) {
          result.get_array().push_back(std::move(entry));
        }
      } else {
        const auto config = MaterializeConfig(context);
        result = Json{config};
        if (request.at("method").get_string() == "choreo/evaluateGeneration") {
          auto original = request.at("params").at("trajectory");
          auto trajectory = original.get<Trajectory>();
          const Json evaluated{
              MaterializeTrajectory(context, std::move(trajectory))};
          original["params"] = evaluated.at("params");
          for (std::size_t i = 0; i < original.at("events").get_array().size();
               ++i) {
            if (original["events"][i]["enabled"].get_bool()) {
              original["events"][i]["from"]["offset"] =
                  evaluated.at("events").at(i).at("from").at("offset");
            }
          }
          result =
              Json::object("config", config, "trajectory", std::move(original));
        }
      }
      if (has_id) {
        send(Json::object("jsonrpc", "2.0", "id", id, "result",
                          std::move(result)));
      }
    }
  } catch (const std::exception& error) {
    fail(-32602, error.what());
  }
}

}  // namespace choreo::document
