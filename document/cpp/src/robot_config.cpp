// Copyright (c) Choreo contributors

#include "choreo/document/robot_config.hpp"

#include "choreo/document/json_validation.hpp"

namespace choreo::document {

wpi::util::json RobotConfig::ToJson() const {
  for (const auto value :
       {mass.value(), inertia.value(), gearing, radius.value(), cof}) {
    detail::CheckPositive(value);
  }
  const bool matches =
      (driveType == DriveType::Swerve && wheels.swerve) ||
      (driveType == DriveType::Differential && wheels.differential) ||
      (driveType == DriveType::Mecanum && wheels.mecanum);
  if (!matches) {
    throw std::invalid_argument(
        "drive type does not match wheel configuration");
  }
  const auto polygon = wpi::util::json{bumpers};
  detail::CheckConvexPolygon(polygon);
  return wpi::util::json::object(
      "driveType",
      driveType == DriveType::Swerve         ? "Swerve"
      : driveType == DriveType::Differential ? "Differential"
                                             : "Mecanum",
      "mass", mass.value(), "inertia", inertia.value(), "gearing", gearing,
      "radius", radius.value(), "cof", cof, "wheels", wheels, "bumpers",
      polygon, "motor", motor);
}

RobotConfig RobotConfig::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(
      json, {"driveType", "mass", "inertia", "gearing", "radius", "cof",
             "wheels", "bumpers", "motor"});
  const auto type = json.at("driveType").get_string();
  RobotConfig result;
  if (type == "Swerve") {
    result.driveType = DriveType::Swerve;
  } else if (type == "Differential") {
    result.driveType = DriveType::Differential;
  } else if (type == "Mecanum") {
    result.driveType = DriveType::Mecanum;
  } else {
    throw std::invalid_argument("unsupported drive type");
  }
  result.mass = wpi::units::kilogram_t{json.at("mass").get_number()};
  result.inertia =
      wpi::units::kilogram_square_meter_t{json.at("inertia").get_number()};
  result.gearing = json.at("gearing").get_number();
  result.radius = wpi::units::meter_t{json.at("radius").get_number()};
  result.cof = json.at("cof").get_number();
  result.wheels = json.at("wheels").get<Wheels>();
  detail::CheckConvexPolygon(json.at("bumpers"));
  result.bumpers = json.at("bumpers").get<wpi::math::Polygon2d>();
  result.motor = json.at("motor").get<MotorConfig>();
  result.ToJson();
  return result;
}

void to_json(wpi::util::json& json, const RobotConfig& value) {
  json = value.ToJson();
}

void from_json(const wpi::util::json& json, RobotConfig& value) {
  value = RobotConfig::FromJson(json);
}

}  // namespace choreo::document
