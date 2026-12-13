// Copyright (c) Choreo contributors

#include "choreo/document/differential_wheels.hpp"

#include "choreo/document/json_validation.hpp"
namespace choreo::document {
wpi::util::json DifferentialWheels::ToJson() const {
  detail::CheckPositive(trackwidth.value());
  return wpi::util::json::object("trackwidth", trackwidth.value());
}
DifferentialWheels DifferentialWheels::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(json, {"trackwidth"});
  DifferentialWheels result{
      wpi::units::meter_t{json.at("trackwidth").get_number()}};
  result.ToJson();
  return result;
}
void to_json(wpi::util::json& json, const DifferentialWheels& value) {
  json = value.ToJson();
}
void from_json(const wpi::util::json& json, DifferentialWheels& value) {
  value = DifferentialWheels::FromJson(json);
}
}  // namespace choreo::document
