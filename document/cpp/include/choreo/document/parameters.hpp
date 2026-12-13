// Copyright (c) Choreo contributors

#pragma once

#include <vector>

#include "choreo/document/constraints/constraint.hpp"
#include "choreo/document/waypoint.hpp"

namespace choreo::document {

class Parameters {
 public:
  std::vector<Waypoint> waypoints;
  std::vector<constraints::Constraint> constraints;
  Expression<dimension::Time> targetDt;
};

void to_json(wpi::util::json& json, const Parameters& value);
void from_json(const wpi::util::json& json, Parameters& value);

}  // namespace choreo::document
