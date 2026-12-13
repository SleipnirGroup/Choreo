// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/expression.hpp"

namespace choreo::document::constraints {

struct PointAt {
  TranslationExpression target;
  Expression<dimension::Angle> tolerance;
  RotationExpression heading;
};

void to_json(wpi::util::json& json, const PointAt& value);
void from_json(const wpi::util::json& json, PointAt& value);

}  // namespace choreo::document::constraints
