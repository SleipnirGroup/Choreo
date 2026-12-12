#pragma once
#include "choreo/document/motor_config.hpp"
#include "choreo/document/wheels.hpp"
namespace choreo::document {
enum class DriveType { Swerve, Differential, Mecanum };
class RobotConfig {
 public:
  DriveType driveType = DriveType::Swerve;
  double mass = 0;
  double inertia = 0;
  double gearing = 0;
  double radius = 0;
  double cof = 0;
  Wheels wheels;
  wpi::math::Polygon2d bumpers;
  MotorConfig motor;
  wpi::util::json ToJson() const;
  static RobotConfig FromJson(const wpi::util::json& json);
};
void to_json(wpi::util::json& json, const RobotConfig& value);
void from_json(const wpi::util::json& json, RobotConfig& value);
}  // namespace choreo::document