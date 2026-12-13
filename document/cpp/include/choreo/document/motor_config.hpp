// Copyright (c) Choreo contributors

#pragma once

#include <wpi/units/angular_velocity.hpp>
#include <wpi/units/current.hpp>
#include <wpi/units/torque.hpp>
#include <wpi/util/json.hpp>

#include "choreo/document/dimension.hpp"
namespace choreo::document {
class MotorConfig {
 public:
  wpi::units::radians_per_second_t freeSpeed{0};
  wpi::units::newton_meter_t stallTorque{0};
  dimension::TorqueConstant::Value kT{0};
  dimension::BackEmfConstant::Value kV{0};
  wpi::units::ampere_t supplyLimit{0};
  wpi::units::ampere_t statorLimit{0};
  wpi::util::json ToJson() const;
  static MotorConfig FromJson(const wpi::util::json& json);
};
void to_json(wpi::util::json& json, const MotorConfig& value);
void from_json(const wpi::util::json& json, MotorConfig& value);
}  // namespace choreo::document
