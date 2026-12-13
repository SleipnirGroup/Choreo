// Copyright (c) Choreo contributors

#pragma once
#include "choreo/document/expression.hpp"
namespace choreo::document {
class MecanumWheels {
 public:
  wpi::math::Rectangle2d positions{wpi::math::Pose2d{}, wpi::units::meter_t{0},
                                   wpi::units::meter_t{0}};
  wpi::util::json ToJson() const;
  static MecanumWheels FromJson(const wpi::util::json& json);
};
void to_json(wpi::util::json& json, const MecanumWheels& value);
void from_json(const wpi::util::json& json, MecanumWheels& value);
}  // namespace choreo::document
