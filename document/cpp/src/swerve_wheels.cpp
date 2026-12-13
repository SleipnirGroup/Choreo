// Copyright (c) Choreo contributors

#include "choreo/document/swerve_wheels.hpp"

#include "choreo/document/json_validation.hpp"

namespace choreo::document {

wpi::util::json SwerveWheels::ToJson() const {
  const auto json = wpi::util::json{positions};
  detail::CheckDistinctPolygon(json);
  return wpi::util::json::object("positions", json);
}

SwerveWheels SwerveWheels::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(json, {"positions"});
  detail::CheckDistinctPolygon(json.at("positions"));
  return {json.at("positions").get<wpi::math::Polygon2d>()};
}

void to_json(wpi::util::json& json, const SwerveWheels& value) {
  json = value.ToJson();
}

void from_json(const wpi::util::json& json, SwerveWheels& value) {
  value = SwerveWheels::FromJson(json);
}

}  // namespace choreo::document
