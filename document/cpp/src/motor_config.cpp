#include "choreo/document/motor_config.hpp"

#include "choreo/document/json_validation.hpp"

namespace choreo::document {

wpi::util::json MotorConfig::ToJson() const {
  for (const auto value :
       {freeSpeed, stallTorque, kT, kV, supplyLimit, statorLimit}) {
    detail::CheckPositive(value);
  }
  return wpi::util::json::object("freeSpeed", freeSpeed, "stallTorque",
                                 stallTorque, "kT", kT, "kV", kV, "supplyLimit",
                                 supplyLimit, "statorLimit", statorLimit);
}

MotorConfig MotorConfig::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(json, {"freeSpeed", "stallTorque", "kT", "kV",
                                 "supplyLimit", "statorLimit"});
  MotorConfig result{
      json.at("freeSpeed").get_number(),   json.at("stallTorque").get_number(),
      json.at("kT").get_number(),          json.at("kV").get_number(),
      json.at("supplyLimit").get_number(), json.at("statorLimit").get_number()};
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
