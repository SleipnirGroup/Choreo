// Copyright (c) Choreo contributors

#include "choreo/document/constraints/max_linear_acceleration.hpp"

#include <stdexcept>

#include "choreo/document/json_validation.hpp"

namespace choreo::document::constraints {

void to_json(wpi::util::json& json, const MaxLinearAcceleration& value) {
  json = wpi::util::json::object("type", "MaxLinearAcceleration", "max",
                                 value.max);
}

void from_json(const wpi::util::json& json, MaxLinearAcceleration& value) {
  detail::CheckProperties(json, {"type", "max"});
  if (json.at("type").get_string() != "MaxLinearAcceleration") {
    throw std::invalid_argument("invalid constraint type");
  }
  value = {json.at("max").get<Expression<dimension::LinearAcceleration>>()};
}

}  // namespace choreo::document::constraints
