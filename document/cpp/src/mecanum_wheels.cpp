// Copyright (c) Choreo contributors

#include "choreo/document/mecanum_wheels.hpp"

#include "choreo/document/json_validation.hpp"

namespace choreo::document {

wpi::util::json MecanumWheels::ToJson() const {
  const auto json = detail::WriteRectangle(positions);
  detail::CheckRectangle(json);
  detail::CheckPositive(positions.XWidth().value());
  detail::CheckPositive(positions.YWidth().value());
  return wpi::util::json::object("positions", json);
}

MecanumWheels MecanumWheels::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(json, {"positions"});
  MecanumWheels result{detail::ReadRectangle(json.at("positions"))};
  result.ToJson();
  return result;
}

void to_json(wpi::util::json& json, const MecanumWheels& value) {
  json = value.ToJson();
}

void from_json(const wpi::util::json& json, MecanumWheels& value) {
  value = MecanumWheels::FromJson(json);
}

}  // namespace choreo::document
