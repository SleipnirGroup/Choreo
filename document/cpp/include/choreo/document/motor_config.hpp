#pragma once
#include "choreo/document/expression.hpp"
namespace choreo::document {
class MotorConfig {
 public:
  double freeSpeed = 0;
  double stallTorque = 0;
  double kT = 0;
  double kV = 0;
  double supplyLimit = 0;
  double statorLimit = 0;
  wpi::util::json ToJson() const;
  static MotorConfig FromJson(const wpi::util::json& json);
};
void to_json(wpi::util::json& json, const MotorConfig& value);
void from_json(const wpi::util::json& json, MotorConfig& value);
}  // namespace choreo::document