// Copyright (c) Choreo contributors

#include "choreo/expression/evaluation/quantity.hpp"

namespace wpilib::expression {
units::precise_measurement from(double value, const units::precise_unit& unit) {
  return units::precise_measurement{value, unit};
}

std::expected<double, Error> in(const units::precise_measurement& measurement,
                                const units::precise_unit& unit) {
  if (measurement.units().base_units() != unit.base_units()) {
    return std::unexpected(incompatible_dimension_error{});
  }
  return measurement.value_as(unit);
}

}  // namespace wpilib::expression
