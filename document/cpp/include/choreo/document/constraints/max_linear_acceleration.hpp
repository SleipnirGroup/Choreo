// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/expression.hpp"

namespace choreo::document::constraints {

class MaxLinearAcceleration {
 public:
  Expression<dimension::LinearAcceleration> max;
};

void to_json(wpi::util::json& json, const MaxLinearAcceleration& value);
void from_json(const wpi::util::json& json, MaxLinearAcceleration& value);

}  // namespace choreo::document::constraints
