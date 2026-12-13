// Copyright (c) Choreo contributors

#include "choreo/document/constraints/stop_point.hpp"

#include <stdexcept>

#include "choreo/document/json_validation.hpp"

namespace choreo::document::constraints {

void to_json(wpi::util::json& json, const StopPoint&) {
  json = wpi::util::json::object("type", "StopPoint");
}

void from_json(const wpi::util::json& json, StopPoint&) {
  detail::CheckProperties(json, {"type"});
  if (json.at("type").get_string() != "StopPoint") {
    throw std::invalid_argument("invalid constraint type");
  }
}

}  // namespace choreo::document::constraints
