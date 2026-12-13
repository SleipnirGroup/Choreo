// Copyright (c) Choreo contributors

#pragma once

#include <wpi/units/length.hpp>
#include <wpi/util/json.hpp>
namespace choreo::document {
class DifferentialWheels {
 public:
  wpi::units::meter_t trackwidth{0};
  wpi::util::json ToJson() const;
  static DifferentialWheels FromJson(const wpi::util::json& json);
};
void to_json(wpi::util::json& json, const DifferentialWheels& value);
void from_json(const wpi::util::json& json, DifferentialWheels& value);
}  // namespace choreo::document
