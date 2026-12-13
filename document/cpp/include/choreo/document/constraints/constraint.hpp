// Copyright (c) Choreo contributors

#pragma once

#include <optional>
#include <string>
#include <variant>

#include "choreo/document/constraints/heading_constraint.hpp"
#include "choreo/document/constraints/max_angular_velocity.hpp"
#include "choreo/document/constraints/max_linear_acceleration.hpp"
#include "choreo/document/constraints/max_linear_velocity.hpp"
#include "choreo/document/constraints/point_at.hpp"
#include "choreo/document/constraints/stop_point.hpp"
#include "choreo/document/waypoint_id.hpp"

namespace choreo::document::constraints {

using ConstraintData =
    std::variant<MaxLinearVelocity, MaxAngularVelocity, HeadingConstraint,
                 MaxLinearAcceleration, StopPoint, PointAt>;

class Constraint {
 public:
  std::string uuid;
  WaypointId from;
  std::optional<WaypointId> to;
  ConstraintData data;
  bool enabled = true;
};

void to_json(wpi::util::json& json, const Constraint& value);
void from_json(const wpi::util::json& json, Constraint& value);

}  // namespace choreo::document::constraints
