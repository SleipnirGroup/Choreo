// Copyright (c) Choreo contributors

#include "choreo/document/constraints/point_at.hpp"

#include <stdexcept>

#include "choreo/document/json_validation.hpp"

namespace choreo::document::constraints {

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

}  // namespace choreo::document::constraints
