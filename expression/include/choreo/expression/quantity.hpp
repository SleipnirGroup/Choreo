// Copyright (c) Choreo contributors

#pragma once

#include <map>
#include <string>

#include <units/units.hpp>

namespace choreo::expression {

using Quantity = units::precise_measurement;
using Dimension = units::precise_unit;

const std::map<std::string, Quantity>& constant_registry();

inline double si_value(const Quantity& quantity) {
  return quantity.value() * quantity.units().multiplier();
}

}  // namespace choreo::expression
