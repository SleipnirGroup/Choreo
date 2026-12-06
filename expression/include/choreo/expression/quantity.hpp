// Copyright (c) Choreo contributors

#pragma once

#include <map>
#include <string>

#include <units/units.hpp>

namespace choreo::expression {

using Quantity = units::precise_measurement;
using Dimension = units::precise_unit;

const std::map<std::string, Quantity>& ConstantRegistry();

inline double SiValue(const Quantity& quantity) {
  return quantity.value() * quantity.units().multiplier();
}

}  // namespace choreo::expression
