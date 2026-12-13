// Copyright (c) Choreo contributors

#include "choreo/document/constraints/constraint.hpp"

#include <stdexcept>
#include <utility>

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

void to_json(wpi::util::json& json, const PointAt& value) {
  json = wpi::util::json::object("type", "PointAt", "target", value.target,
                                 "tolerance", value.tolerance, "heading",
                                 value.heading);
}

void from_json(const wpi::util::json& json, PointAt& value) {
  detail::CheckProperties(json, {"type", "target", "tolerance", "heading"});
  if (json.at("type").get_string() != "PointAt") {
    throw std::invalid_argument("invalid constraint type");
  }
  value = {json.at("target").get<TranslationExpression>(),
           json.at("tolerance").get<Expression<dimension::Angle>>(),
           json.at("heading").get<RotationExpression>()};
}

void to_json(wpi::util::json& json, const Constraint& value) {
  detail::CheckUuid(value.uuid);
  if (value.to && std::holds_alternative<StopPoint>(value.data)) {
    throw std::invalid_argument("stop point must apply to a single waypoint");
  }
  auto data = std::visit(
      [](const auto& variant) { return wpi::util::json{variant}; }, value.data);
  json = wpi::util::json::object("uuid", value.uuid, "from",
                                 WriteWaypointId(value.from), "data",
                                 std::move(data), "enabled", value.enabled);
  if (value.to) {
    json["to"] = WriteWaypointId(*value.to);
  }
}

void from_json(const wpi::util::json& json, Constraint& value) {
  detail::CheckProperties(json, {"uuid", "from", "to", "data", "enabled"});
  Constraint result;
  result.uuid = json.at("uuid").get_string();
  detail::CheckUuid(result.uuid);
  result.from = ReadWaypointId(json.at("from"));
  if (json.contains("to")) {
    result.to = ReadWaypointId(json.at("to"));
  }
  result.enabled = json.at("enabled").get_bool();
  const auto& data = json.at("data");
  const auto& type = data.at("type").get_string();
  if (type == "MaxLinearVelocity") {
    result.data = data.get<MaxLinearVelocity>();
  } else if (type == "MaxLinearAcceleration") {
    result.data = data.get<MaxLinearAcceleration>();
  } else if (type == "MaxAngularVelocity") {
    result.data = data.get<MaxAngularVelocity>();
  } else if (type == "Heading") {
    result.data = data.get<HeadingConstraint>();
  } else if (type == "StopPoint") {
    result.data = data.get<StopPoint>();
    if (result.to) {
      throw std::invalid_argument("stop point must apply to a single waypoint");
    }
  } else if (type == "PointAt") {
    result.data = data.get<PointAt>();
  } else {
    throw std::invalid_argument("unsupported constraint type: " + type);
  }
  value = std::move(result);
}

}  // namespace choreo::document::constraints
