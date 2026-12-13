// Copyright (c) Choreo contributors

#include "choreo/document/event_marker.hpp"

#include <cctype>
#include <stdexcept>
#include <string>
#include <utility>

#include "choreo/document/json_validation.hpp"

namespace choreo::document {
namespace {

void CheckName(const std::string& name) {
  if (name.empty() || std::isspace(static_cast<unsigned char>(name.front())) ||
      std::isspace(static_cast<unsigned char>(name.back()))) {
    throw std::invalid_argument("event name must be nonempty and trimmed");
  }
}

}  // namespace

void to_json(wpi::util::json& json, const EventMarker& value) {
  detail::CheckUuid(value.uuid);
  CheckName(value.name);
  json = wpi::util::json::object("uuid", value.uuid, "name", value.name, "from",
                                 value.from, "enabled", value.enabled);
}

void from_json(const wpi::util::json& json, EventMarker& value) {
  detail::CheckProperties(json, {"uuid", "name", "from", "enabled"});
  EventMarker result{json.at("uuid").get_string(), json.at("name").get_string(),
                     json.at("from").get<EventMarkerData>(),
                     json.at("enabled").get_bool()};
  detail::CheckUuid(result.uuid);
  CheckName(result.name);
  value = std::move(result);
}

}  // namespace choreo::document
