// Copyright (c) Choreo contributors

#pragma once

#include <optional>
#include <string>
#include <type_traits>
#include <utility>

#include <wpi/math/geometry/Pose2d.hpp>
#include <wpi/math/geometry/polygon2d.hpp>
#include <wpi/math/shape/Ellipse2d.hpp>
#include <wpi/math/shape/Rectangle2d.hpp>
#include <wpi/util/json.hpp>

#include "choreo/document/dimension.hpp"
#include "choreo/document/json_validation.hpp"

namespace choreo::document {
namespace detail {

inline wpi::util::json WriteRectangle(const wpi::math::Rectangle2d& value) {
  return wpi::util::json::object("center", value.Center(), "xWidth",
                                 value.XWidth().value(), "yWidth",
                                 value.YWidth().value());
}

inline wpi::math::Rectangle2d ReadRectangle(const wpi::util::json& json) {
  CheckRectangle(json);
  return {json.at("center").get<wpi::math::Pose2d>(),
          wpi::units::meter_t{json.at("xWidth").get_number()},
          wpi::units::meter_t{json.at("yWidth").get_number()}};
}

template <typename Value>
void CheckGeometry(const wpi::util::json& json) {
  if constexpr (std::is_same_v<Value, wpi::math::Pose2d>) {
    CheckPose(json);
  } else if constexpr (std::is_same_v<Value, wpi::math::Translation2d>) {
    CheckTranslation(json);
  } else if constexpr (std::is_same_v<Value, wpi::math::Rotation2d>) {
    CheckRotation(json);
  } else if constexpr (std::is_same_v<Value, wpi::math::Polygon2d>) {
    CheckPolygon(json);
  } else if constexpr (std::is_same_v<Value, wpi::math::Rectangle2d>) {
    CheckRectangle(json);
  } else if constexpr (std::is_same_v<Value, wpi::math::Ellipse2d>) {
    CheckEllipse(json);
  }
}

template <typename Value>
wpi::util::json WriteGeometry(const Value& value) {
  if constexpr (std::is_same_v<Value, wpi::math::Rectangle2d>) {
    return WriteRectangle(value);
  } else if constexpr (std::is_same_v<Value, wpi::math::Ellipse2d>) {
    return wpi::util::json::object("center", value.Center(), "xSemiAxis",
                                   value.XSemiAxis().value(), "ySemiAxis",
                                   value.YSemiAxis().value());
  } else {
    return wpi::util::json{value};
  }
}

template <typename Value>
Value ReadGeometry(const wpi::util::json& json) {
  if constexpr (std::is_same_v<Value, wpi::math::Rectangle2d>) {
    return ReadRectangle(json);
  } else if constexpr (std::is_same_v<Value, wpi::math::Ellipse2d>) {
    return {json.at("center").get<wpi::math::Pose2d>(),
            wpi::units::meter_t{json.at("xSemiAxis").get_number()},
            wpi::units::meter_t{json.at("ySemiAxis").get_number()}};
  } else {
    return json.get<Value>();
  }
}

}  // namespace detail

template <typename Value>
class Expression {
 public:
  std::string source;
  std::optional<Value> value;

  wpi::util::json ToJson() const {
    auto cached = value ? detail::WriteGeometry(*value) : wpi::util::json{};
    if (value) {
      detail::CheckGeometry<Value>(cached);
    }
    return wpi::util::json::object("exp", source, "val", std::move(cached));
  }

  static Expression FromJson(const wpi::util::json& json) {
    detail::CheckProperties(json, {"exp", "val"});
    Expression result{json.at("exp").get_string(), std::nullopt};
    if (!json.at("val").is_null()) {
      detail::CheckGeometry<Value>(json.at("val"));
      result.value = detail::ReadGeometry<Value>(json.at("val"));
    }
    return result;
  }
};

template <int Meter, int Kilogram, int Second, int Ampere, int Kelvin, int Mole,
          int Candela, int Radian>
class Expression<dimension::Dimension<Meter, Kilogram, Second, Ampere, Kelvin,
                                      Mole, Candela, Radian>> {
 public:
  using DimensionType = dimension::Dimension<Meter, Kilogram, Second, Ampere,
                                             Kelvin, Mole, Candela, Radian>;
  using Value = typename DimensionType::Value;
  std::string source;
  std::optional<Value> value;

  wpi::util::json ToJson() const {
    if (value && !std::isfinite(value->value())) {
      throw std::invalid_argument("expression value must be finite");
    }
    return wpi::util::json::object(
        "exp", source, "val",
        value ? wpi::util::json{value->value()} : wpi::util::json{});
  }

  static Expression FromJson(const wpi::util::json& json) {
    detail::CheckProperties(json, {"exp", "val"});
    Expression result{json.at("exp").get_string(), std::nullopt};
    if (!json.at("val").is_null()) {
      detail::CheckNumber(json.at("val"));
      result.value = Value{json.at("val").get_number()};
    }
    return result;
  }
};

template <typename Value>
void to_json(wpi::util::json& json, const Expression<Value>& expression) {
  json = expression.ToJson();
}

template <typename Value>
void from_json(const wpi::util::json& json, Expression<Value>& expression) {
  expression = Expression<Value>::FromJson(json);
}

using TranslationExpression = Expression<wpi::math::Translation2d>;
using PoseExpression = Expression<wpi::math::Pose2d>;
using RotationExpression = Expression<wpi::math::Rotation2d>;
using PolygonExpression = Expression<wpi::math::Polygon2d>;
using EllipseExpression = Expression<wpi::math::Ellipse2d>;

}  // namespace choreo::document
