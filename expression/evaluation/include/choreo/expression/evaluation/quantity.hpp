// Copyright (c) Choreo contributors

#pragma once

#include <expected>
#include <optional>
#include <string>
#include <type_traits>

#include <choreo/expression/quantity.hpp>
#include <units/units.hpp>
#include <wpi/units/base.hpp>

#include "choreo/expression/evaluation/error.hpp"

namespace wpilib::expression {

namespace detail {

using choreo::expression::si_value;

template <typename Ratio>
constexpr bool matches_exponent(int exponent) {
  return Ratio::den == 1 && Ratio::num == exponent;
}

template <typename base_unit>
constexpr bool matches_dimension(const units::precise_unit& dimension) {
  const auto base = dimension.base_units();
  return matches_exponent<typename base_unit::meter_ratio>(base.meter()) &&
         matches_exponent<typename base_unit::kilogram_ratio>(base.kg()) &&
         matches_exponent<typename base_unit::second_ratio>(base.second()) &&
         matches_exponent<typename base_unit::ampere_ratio>(base.ampere()) &&
         matches_exponent<typename base_unit::radian_ratio>(base.radian()) &&
         matches_exponent<typename base_unit::kelvin_ratio>(0) &&
         matches_exponent<typename base_unit::mole_ratio>(0) &&
         matches_exponent<typename base_unit::candela_ratio>(0) &&
         matches_exponent<typename base_unit::byte_ratio>(0);
}

}  // namespace detail

units::precise_measurement from(double value, const units::precise_unit& unit);
std::expected<double, Error> in(const units::precise_measurement& measurement,
                                const units::precise_unit& unit);
template <typename unit_value>
std::optional<unit_value> try_as(
    const units::precise_measurement& measurement) {
  static_assert(wpi::units::traits::is_unit_t<unit_value>::value,
                "try_as requires a WPILib unit_t container type");
  if constexpr (!wpi::units::traits::has_linear_scale<unit_value>::value) {
    return std::nullopt;
  } else {
    using unit_tag =
        typename wpi::units::traits::unit_t_traits<unit_value>::unit_type;
    using base_unit = typename wpi::units::traits::base_unit_of<
        typename wpi::units::traits::unit_traits<unit_tag>::base_unit_type>;
    using si_unit = wpi::units::unit<std::ratio<1>, base_unit>;
    if (!detail::matches_dimension<base_unit>(measurement.units())) {
      return std::nullopt;
    }
    return unit_value{
        wpi::units::convert<si_unit, unit_tag>(detail::si_value(measurement))};
  }
}

template <typename unit_value>
bool try_as(const units::precise_measurement& measurement, unit_value& result) {
  auto converted = try_as<unit_value>(measurement);
  if (!converted) {
    return false;
  }
  result = *converted;
  return true;
}

}  // namespace wpilib::expression
