// Copyright (c) Choreo contributors

#include <map>
#include <numbers>
#include <string>

#include "choreo/expression/quantity_bindings.hpp"

namespace choreo::expression {

const std::map<std::string, units::precise_unit>& unit_registry() {
  using namespace units::precise;
  static const std::map<std::string, units::precise_unit> units{
      {"m", m},
      {"meter", m},
      {"mm", mm},
      {"cm", cm},
      {"km", km},
      {"in", in},
      {"inch", in},
      {"ft", ft},
      {"yd", yd},
      {"mi", mile},
      {"s", s},
      {"ms", ms},
      {"us", {1e-6, s}},
      {"minute", minute},
      {"hr", hr},
      {"kg", kg},
      {"g", g},
      {"lb", lb},
      {"A", A},
      {"mA", electrical::mA},
      {"rad", rad},
      {"radian", rad},
      {"deg", deg},
      {"degree", deg},
      {"turn", {2.0 * std::numbers::pi, rad}},
      {"rev", {2.0 * std::numbers::pi, rad}},
      {"N", N},
      {"lbf", lbf},
      {"V", V},
      {"mV", electrical::mV},
      {"kV", electrical::kV},
      {"Hz", Hz},
      {"kHz", {1000.0, Hz}},
      {"W", W},
      {"kW", electrical::kW},
      {"J", J},
      {"kJ", {1000.0, J}},
      {"C", C},
      {"Pa", Pa},
      {"kPa", {1000.0, Pa}},
      {"psi", pressure::psi},
      {"ohm", ohm},
      {"Ohm", ohm},
      {"Nm", N * m},
      {"RPM", rpm},
      {"rpm", rpm}};
  return units;
}

const std::map<std::string, Quantity>& constant_registry() {
  static const std::map<std::string, Quantity> constants{
      {"pi", Quantity{std::numbers::pi, units::precise::one}}};
  return constants;
}

ParseOptions quantity_parse_options() {
  ParseOptions options;
  options.is_unit = [](std::string_view name) {
    return unit_registry().contains(std::string{name});
  };
  return options;
}

void configure_quantity_globals(chaiscript::ChaiScript& engine) {
  for (const auto& [name, unit] : unit_registry()) {
    engine.set_global(chaiscript::var(Quantity{1.0, unit}), name);
  }
  for (const auto& [name, value] : constant_registry()) {
    engine.set_global(chaiscript::const_var(value), name);
  }
}

}  // namespace choreo::expression
