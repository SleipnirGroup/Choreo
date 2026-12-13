// Copyright (c) Choreo contributors

#include "choreo/document/wheels.hpp"

#include <stdexcept>

#include "choreo/document/json_validation.hpp"
namespace choreo::document {
wpi::util::json Wheels::ToJson() const {
  if (static_cast<int>(differential.has_value()) +
          static_cast<int>(swerve.has_value()) +
          static_cast<int>(mecanum.has_value()) !=
      1) {
    throw std::invalid_argument("exactly one wheel configuration is required");
  }
  auto json = wpi::util::json::object();
  if (differential) {
    json["differential"] = differential->ToJson();
  }
  if (swerve) {
    json["swerve"] = swerve->ToJson();
  }
  if (mecanum) {
    json["mecanum"] = mecanum->ToJson();
  }
  return json;
}
Wheels Wheels::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(json, {"differential", "swerve", "mecanum"});
  Wheels result;
  if (json.contains("differential")) {
    result.differential = DifferentialWheels::FromJson(json.at("differential"));
  }
  if (json.contains("swerve")) {
    result.swerve = SwerveWheels::FromJson(json.at("swerve"));
  }
  if (json.contains("mecanum")) {
    result.mecanum = MecanumWheels::FromJson(json.at("mecanum"));
  }
  result.ToJson();
  return result;
}
void to_json(wpi::util::json& json, const Wheels& value) {
  json = value.ToJson();
}
void from_json(const wpi::util::json& json, Wheels& value) {
  value = Wheels::FromJson(json);
}
}  // namespace choreo::document
