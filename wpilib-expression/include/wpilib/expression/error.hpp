// Copyright (c) Choreo contributors

#pragma once

#include <string>
#include <type_traits>
#include <variant>

namespace wpilib::expression {

struct incompatible_dimension_error {};
struct invalid_unit_error {
  std::string expression;
};

using Error = std::variant<incompatible_dimension_error, invalid_unit_error>;

inline std::string error_message(const Error& error) {
  return std::visit(
      [](const auto& value) -> std::string {
        using Value = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Value, incompatible_dimension_error>) {
          return "incompatible unit dimension";
        } else {
          return "unknown or malformed unit: " + value.expression;
        }
      },
      error);
}

}  // namespace wpilib::expression
