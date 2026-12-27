// Copyright (c) Choreo contributors

#pragma once

#include <optional>

#include <wpi/units/length.hpp>
#include <wpi/units/mass.hpp>
#include <wpi/units/moment_of_inertia.hpp>
#include <wpi/util/json.hpp>

#include "choreo/document/differential_wheels.hpp"
#include "choreo/document/mecanum_wheels.hpp"
#include "choreo/document/motor_config.hpp"
#include "choreo/document/swerve_wheels.hpp"
namespace choreo::document {
enum class DriveType { Swerve, Differential, Mecanum };
class RobotConfig {
 public:
  DriveType driveType = DriveType::Swerve;
  wpi::units::kilogram_t mass{0};
  wpi::units::kilogram_square_meter_t inertia{0};
  double gearing = 0;
  wpi::units::meter_t radius{0};
  double cof = 0;
  std::optional<DifferentialWheels> differential;
  std::optional<SwerveWheels> swerve;
  std::optional<MecanumWheels> mecanum;
  wpi::math::Polygon2d bumpers;
  MotorConfig motor;
  bool operator==(const RobotConfig& other) const;
  wpi::util::json ToJson() const;
  static RobotConfig FromJson(const wpi::util::json& json);
};
void to_json(wpi::util::json& json, const RobotConfig& value);
void from_json(const wpi::util::json& json, RobotConfig& value);
}  // namespace choreo::document
