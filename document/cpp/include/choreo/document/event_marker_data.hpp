// Copyright (c) Choreo contributors

#pragma once

#include <optional>

#include <wpi/units/time.hpp>

#include "choreo/document/expression.hpp"
#include "choreo/document/waypoint_id.hpp"

namespace choreo::document {

class EventMarkerData {
 public:
  WaypointId target;
  std::optional<wpi::units::second_t> targetTime;
  Expression<dimension::Time> offset;
};

void to_json(wpi::util::json& json, const EventMarkerData& value);
void from_json(const wpi::util::json& json, EventMarkerData& value);

}  // namespace choreo::document
