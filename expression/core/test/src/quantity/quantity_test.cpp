// Copyright (c) Choreo contributors

#include <cmath>
#include <iostream>
#include <numbers>
#include <string_view>

#include <choreo/expression/quantity_bindings.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  if (argc != 2) {
    std::cerr << "Expected a test case name\n";
    return 1;
  }
  chaiscript::ChaiScript engine{{},
                                {},
                                {chaiscript::Options::No_Load_Modules,
                                 chaiscript::Options::No_External_Scripts},
                                {chaiscript::Library_Options::No_IO}};
  choreo::expression::configure_quantity_bindings(engine);
  choreo::expression::configure_quantity_globals(engine);
  const auto options = choreo::expression::quantity_parse_options();
  const std::string_view test{argv[1]};
  if (test == "pi-angle") {
    auto tree = choreo::expression::SyntaxTree::parse("pi rad", options);
    auto value =
        engine.boxed_cast<choreo::expression::Quantity>(tree.evaluate(engine));
    if (value.units().base_units() != units::precise::rad.base_units() ||
        std::abs(value.value_as(units::precise::rad) - std::numbers::pi) >
            1e-10) {
      std::cerr << "The default pi value did not produce a half-turn angle\n";
      return 1;
    }
    return 0;
  }
  if (test == "unit-arithmetic") {
    auto tree = choreo::expression::SyntaxTree::parse("2 m + 3 ft", options);
    auto value =
        engine.boxed_cast<choreo::expression::Quantity>(tree.evaluate(engine));
    if (std::abs(value.value_as(units::precise::m) - 2.9144) > 1e-10) {
      std::cerr << "Unit arithmetic did not preserve the converted value\n";
      return 1;
    }
    return 0;
  }
  if (test == "dimension-error") {
    auto tree = choreo::expression::SyntaxTree::parse("1 m + 1 s", options);
    try {
      tree.evaluate(engine);
    } catch (const chaiscript::Boxed_Value&) {
      return 0;
    } catch (const std::invalid_argument&) {
      return 0;
    }
    std::cerr << "Adding incompatible dimensions was accepted\n";
    return 1;
  }
  if (test == "unit-power") {
    auto tree = choreo::expression::SyntaxTree::parse("2 m/s^2", options);
    auto value =
        engine.boxed_cast<choreo::expression::Quantity>(tree.evaluate(engine));
    const auto acceleration =
        units::precise::m / (units::precise::s * units::precise::s);
    if (value.units().base_units() != acceleration.base_units() ||
        std::abs(value.value_as(acceleration) - 2.0) > 1e-10) {
      std::cerr << "Compound unit power lost its dimension or value\n";
      return 1;
    }
    return 0;
  }
  if (test == "remquo-binding") {
    int expected_quotient = 0;
    const auto expected = std::remquo(6.0, 2.5, &expected_quotient);
    const auto actual =
        engine.eval<double>("var quotient = 0; remquo(6.0, 2.5, quotient)");
    const auto actual_quotient = engine.eval<int>("quotient");
    if (actual != expected || actual_quotient != expected_quotient) {
      std::cerr
          << "remquo binding returned an incorrect remainder or quotient\n";
      return 1;
    }
    return 0;
  }
  std::cerr << "Unknown test case\n";
  return 1;
}
