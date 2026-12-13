// Copyright (c) Choreo contributors

#pragma once

#include <wpi/util/json.hpp>

namespace choreo::document::constraints {

struct StopPoint {};

void to_json(wpi::util::json& json, const StopPoint& value);
void from_json(const wpi::util::json& json, StopPoint& value);

}  // namespace choreo::document::constraints
