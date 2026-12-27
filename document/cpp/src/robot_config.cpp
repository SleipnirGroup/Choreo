// Copyright (c) Choreo contributors

#include "choreo/document/robot_config.hpp"

#include <algorithm>

#include "choreo/document/json_validation.hpp"

namespace choreo::document {
namespace {

bool SameTranslation(const wpi::math::Translation2d& a,
                     const wpi::math::Translation2d& b) {
  return a.X().value() == b.X().value() && a.Y().value() == b.Y().value();
}

bool SamePolygon(const wpi::math::Polygon2d& a, const wpi::math::Polygon2d& b) {
  return std::ranges::equal(a.vertices(), b.vertices(), SameTranslation);
}

bool SameRectangle(const wpi::math::Rectangle2d& a,
                   const wpi::math::Rectangle2d& b) {
  return SameTranslation(a.Center().Translation(), b.Center().Translation()) &&
         a.Center().Rotation().Radians().value() ==
             b.Center().Rotation().Radians().value() &&
         a.XWidth().value() == b.XWidth().value() &&
         a.YWidth().value() == b.YWidth().value();
}

bool SameDifferential(const std::optional<DifferentialWheels>& a,
                      const std::optional<DifferentialWheels>& b) {
  return a.has_value() == b.has_value() &&
         (!a || a->trackwidth.value() == b->trackwidth.value());
}

bool SameSwerve(const std::optional<SwerveWheels>& a,
                const std::optional<SwerveWheels>& b) {
  return a.has_value() == b.has_value() &&
         (!a || SamePolygon(a->positions, b->positions));
}

bool SameMecanum(const std::optional<MecanumWheels>& a,
                 const std::optional<MecanumWheels>& b) {
  return a.has_value() == b.has_value() &&
         (!a || SameRectangle(a->positions, b->positions));
}

}  // namespace

bool RobotConfig::operator==(const RobotConfig& other) const {
  return driveType == other.driveType && mass.value() == other.mass.value() &&
         inertia.value() == other.inertia.value() && gearing == other.gearing &&
         radius.value() == other.radius.value() && cof == other.cof &&
         SameDifferential(differential, other.differential) &&
         SameSwerve(swerve, other.swerve) &&
         SameMecanum(mecanum, other.mecanum) &&
         SamePolygon(bumpers, other.bumpers) &&
         motor.freeSpeed.value() == other.motor.freeSpeed.value() &&
         motor.stallTorque.value() == other.motor.stallTorque.value() &&
         motor.kT.value() == other.motor.kT.value() &&
         motor.kV.value() == other.motor.kV.value() &&
         motor.supplyLimit.value() == other.motor.supplyLimit.value() &&
         motor.statorLimit.value() == other.motor.statorLimit.value();
}

wpi::util::json RobotConfig::ToJson() const {
  for (const auto value :
       {mass.value(), inertia.value(), gearing, radius.value(), cof}) {
    detail::CheckPositive(value);
  }
  const int drive_configs = static_cast<int>(differential.has_value()) +
                            static_cast<int>(swerve.has_value()) +
                            static_cast<int>(mecanum.has_value());
  const bool matches = (driveType == DriveType::Swerve && swerve) ||
                       (driveType == DriveType::Differential && differential) ||
                       (driveType == DriveType::Mecanum && mecanum);
  if (drive_configs != 1 || !matches) {
    throw std::invalid_argument(
        "exactly one drive configuration matching drive type is required");
  }
  const auto polygon = wpi::util::json{bumpers};
  detail::CheckConvexPolygon(polygon);
  auto json = wpi::util::json::object(
      "driveType",
      driveType == DriveType::Swerve         ? "Swerve"
      : driveType == DriveType::Differential ? "Differential"
                                             : "Mecanum",
      "mass", mass.value(), "inertia", inertia.value(), "gearing", gearing,
      "radius", radius.value(), "cof", cof, "bumpers", polygon, "motor", motor);
  if (differential) {
    json["differential"] = *differential;
  }
  if (swerve) {
    json["swerve"] = *swerve;
  }
  if (mecanum) {
    json["mecanum"] = *mecanum;
  }
  return json;
}

RobotConfig RobotConfig::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(
      json, {"driveType", "mass", "inertia", "gearing", "radius", "cof",
             "differential", "swerve", "mecanum", "bumpers", "motor"});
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
  if (json.contains("differential")) {
    result.differential = json.at("differential").get<DifferentialWheels>();
  }
  if (json.contains("swerve")) {
    result.swerve = json.at("swerve").get<SwerveWheels>();
  }
  if (json.contains("mecanum")) {
    result.mecanum = json.at("mecanum").get<MecanumWheels>();
  }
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
