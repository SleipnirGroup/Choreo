// Copyright (c) Choreo contributors

#include "choreo/document/motor_config.hpp"

#include "choreo/document/json_validation.hpp"

namespace choreo::document {

wpi::util::json MotorConfig::ToJson() const {
  for (const auto value :
       {freeSpeed.value(), stallTorque.value(), kT.value(), kV.value(),
        supplyLimit.value(), statorLimit.value()}) {
    detail::CheckPositive(value);
  }
  return wpi::util::json::object("freeSpeed", freeSpeed.value(), "stallTorque",
                                 stallTorque.value(), "kT", kT.value(), "kV",
                                 kV.value(), "supplyLimit", supplyLimit.value(),
                                 "statorLimit", statorLimit.value());
}

MotorConfig MotorConfig::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(json, {"freeSpeed", "stallTorque", "kT", "kV",
                                 "supplyLimit", "statorLimit"});
  MotorConfig result{
      wpi::units::radians_per_second_t{json.at("freeSpeed").get_number()},
      wpi::units::newton_meter_t{json.at("stallTorque").get_number()},
      dimension::TorqueConstant::Value{json.at("kT").get_number()},
      dimension::BackEmfConstant::Value{json.at("kV").get_number()},
      wpi::units::ampere_t{json.at("supplyLimit").get_number()},
      wpi::units::ampere_t{json.at("statorLimit").get_number()}};
  result.ToJson();
  return result;
}

void to_json(wpi::util::json& json, const MotorConfig& value) {
  json = value.ToJson();
}

void from_json(const wpi::util::json& json, MotorConfig& value) {
  value = MotorConfig::FromJson(json);
}

}  // namespace choreo::document
