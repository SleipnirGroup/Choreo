// Copyright (c) Choreo contributors

#include <map>
#include <numbers>
#include <string>

#include "choreo/expression/quantity_bindings.hpp"

namespace choreo::expression {

const std::map<std::string, units::precise_unit>& unit_registry() {
  static const std::map<std::string, units::precise_unit> units = [] {
    const std::map<std::string, std::string> definitions{
        {"m", "m"},       {"meter", "m"},    {"mm", "mm"},   {"cm", "cm"},
        {"km", "km"},     {"in", "in"},      {"inch", "in"}, {"ft", "ft"},
        {"yd", "yd"},     {"mi", "mi"},      {"s", "s"},     {"ms", "ms"},
        {"us", "us"},     {"min", "min"},    {"hr", "hr"},   {"kg", "kg"},
        {"g", "g"},       {"lb", "lb"},      {"A", "A"},     {"mA", "mA"},
        {"rad", "rad"},   {"radian", "rad"}, {"deg", "deg"}, {"degree", "deg"},
        {"turn", "turn"}, {"rev", "turn"},   {"N", "N"},     {"lbf", "lbf"},
        {"V", "V"},       {"mV", "mV"},      {"kV", "kV"},   {"Hz", "Hz"},
        {"kHz", "kHz"},   {"W", "W"},        {"kW", "kW"},   {"J", "J"},
        {"kJ", "kJ"},     {"C", "C"},        {"Pa", "Pa"},   {"kPa", "kPa"},
        {"psi", "psi"},   {"ohm", "ohm"},    {"Ohm", "ohm"}, {"Nm", "N*m"},
        {"RPM", "rpm"},   {"rpm", "rpm"}};
    std::map<std::string, units::precise_unit> result;
    for (const auto& [name, spelling] : definitions) {
      auto unit = units::unit_from_string(spelling);
      result.emplace(name, unit);
    }
    return result;
  }();
  return units;
}

const std::map<std::string, Quantity>& constant_registry() {
  static const std::map<std::string, Quantity> constants{
      {"pi", Quantity{std::numbers::pi, units::precise::one}}};
  return constants;
}

const std::map<std::string, std::string>& quantity_function_aliases() {
  static const std::map<std::string, std::string> aliases{{"min", "minimum"},
                                                          {"max", "maximum"}};
  return aliases;
}

ParseOptions quantity_parse_options() {
  ParseOptions options;
  options.is_unit = [](std::string_view name) {
    return unit_registry().contains(std::string{name});
  };
  options.function_aliases = quantity_function_aliases();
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
