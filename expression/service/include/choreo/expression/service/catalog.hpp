// Copyright (c) Choreo contributors

#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wpilib::expression {

inline constexpr std::array<std::string_view, 10> kDimensionBaseUnits{
    "meter", "kilogram", "second",   "ampere", "kelvin",
    "mole",  "candela",  "currency", "count",  "radian"};

constexpr bool IsDimensionBaseUnit(std::string_view name) {
  for (const auto unit : kDimensionBaseUnits) {
    if (unit == name) {
      return true;
    }
  }
  return false;
}

using CatalogDimension = std::map<std::string, int>;

struct CatalogType {
  std::string name;
  std::optional<CatalogDimension> dimension;
  bool operator==(const CatalogType&) const = default;
};

struct CatalogFunction {
  std::string name;
  std::string return_type;
  std::vector<std::string> parameter_types;
  bool variadic = false;
  std::vector<std::string> parameter_names;
  bool is_method = false;
};

struct ExpressionCatalog {
  std::map<std::string, CatalogType> variables;
  std::map<std::string, CatalogType> units;
  std::map<std::string, CatalogType> types;
  std::vector<CatalogFunction> functions;
};

}  // namespace wpilib::expression
