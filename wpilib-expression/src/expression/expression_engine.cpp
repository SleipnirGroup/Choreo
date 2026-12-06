// Copyright (c) Choreo contributors

#include "expression_engine.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

#include <choreo/expression/quantity_bindings.hpp>

#include "../geometry/geometry_bindings.hpp"

namespace wpilib::expression::detail {
namespace {

bool is_finite(const Translation& value) {
  return std::isfinite(value.X().value()) && std::isfinite(value.Y().value());
}

bool is_finite(const Rotation& value) {
  return std::isfinite(value.Cos()) && std::isfinite(value.Sin());
}

bool is_finite(const Pose& value) {
  return is_finite(value.Translation()) && is_finite(value.Rotation());
}

bool is_finite(const Transform& value) {
  return is_finite(value.Translation()) && is_finite(value.Rotation());
}

bool is_finite(const Rectangle& value) {
  return is_finite(value.Center()) && std::isfinite(value.XWidth().value()) &&
         std::isfinite(value.YWidth().value());
}

bool is_finite(const Ellipse& value) {
  return is_finite(value.Center()) &&
         std::isfinite(value.XSemiAxis().value()) &&
         std::isfinite(value.YSemiAxis().value());
}

bool is_finite(const Polygon& value) {
  return std::all_of(
      value.vertices().begin(), value.vertices().end(),
      [](const Translation& vertex) { return is_finite(vertex); });
}

void validate_variable_name(std::string_view name, bool allow_reserved_name) {
  if (name.empty() ||
      !(std::isalpha(static_cast<unsigned char>(name.front())) ||
        name.front() == '_')) {
    throw std::invalid_argument("variable name must be a non-empty identifier");
  }
  for (char character : name) {
    if (!(std::isalnum(static_cast<unsigned char>(character)) ||
          character == '_')) {
      throw std::invalid_argument(
          "variable name must be a non-empty identifier");
    }
  }
  static const std::set<std::string> reserved_names{"quantity",
                                                    "Pose",
                                                    "Translation",
                                                    "Polygon",
                                                    "Rotation",
                                                    "Transform",
                                                    "Rectangle",
                                                    "Ellipse",
                                                    "EllipseFocalPoints",
                                                    "Inscribed",
                                                    "Circumscribed",
                                                    "abs",
                                                    "acos",
                                                    "acosh",
                                                    "asin",
                                                    "asinh",
                                                    "atan",
                                                    "atan2",
                                                    "atanh",
                                                    "cbrt",
                                                    "ceil",
                                                    "copysign",
                                                    "cos",
                                                    "cosh",
                                                    "erf",
                                                    "erfc",
                                                    "exp",
                                                    "exp2",
                                                    "expm1",
                                                    "fabs",
                                                    "fdim",
                                                    "floor",
                                                    "fpclassify",
                                                    "fmax",
                                                    "fmin",
                                                    "fmod",
                                                    "fma",
                                                    "hypot",
                                                    "ilogb",
                                                    "isfinite",
                                                    "isgreater",
                                                    "isgreaterequal",
                                                    "isinf",
                                                    "isless",
                                                    "islessequal",
                                                    "islessgreater",
                                                    "isnan",
                                                    "isnormal",
                                                    "isunordered",
                                                    "ldexp",
                                                    "lgamma",
                                                    "llrint",
                                                    "llround",
                                                    "log",
                                                    "log10",
                                                    "log1p",
                                                    "log2",
                                                    "logb",
                                                    "lrint",
                                                    "lround",
                                                    "max",
                                                    "maximum",
                                                    "min",
                                                    "minimum",
                                                    "nearbyint",
                                                    "nextafter",
                                                    "nexttoward",
                                                    "pow",
                                                    "remainder",
                                                    "remquo",
                                                    "rint",
                                                    "round",
                                                    "scalbln",
                                                    "scalbn",
                                                    "signbit",
                                                    "sin",
                                                    "sinh",
                                                    "sqrt",
                                                    "tan",
                                                    "tanh",
                                                    "tgamma",
                                                    "trunc",
                                                    "X",
                                                    "Y",
                                                    "RotateBy",
                                                    "RelativeTo",
                                                    "TransformBy",
                                                    "Distance",
                                                    "Norm",
                                                    "Radians",
                                                    "Degrees",
                                                    "Cos",
                                                    "Sin",
                                                    "Tan",
                                                    "Inverse",
                                                    "dx",
                                                    "dy",
                                                    "dtheta",
                                                    "Exp",
                                                    "Center",
                                                    "XWidth",
                                                    "YWidth",
                                                    "XSemiAxis",
                                                    "YSemiAxis",
                                                    "FocalPoints",
                                                    "Intersects",
                                                    "Contains",
                                                    "Nearest",
                                                    "RotateAround",
                                                    "SquaredDistance",
                                                    "SquaredNorm",
                                                    "Dot",
                                                    "Cross",
                                                    "Angle",
                                                    "Size",
                                                    "true",
                                                    "false"};
  if (!allow_reserved_name &&
      (choreo::expression::unit_registry().contains(std::string(name)) ||
       choreo::expression::constant_registry().contains(std::string(name)) ||
       reserved_names.contains(std::string(name)))) {
    throw std::invalid_argument(
        "variable name is reserved by the expression language: " +
        std::string(name));
  }
}

}  // namespace

void validate_geometry(const VariableValue& value) {
  std::visit(
      [](const auto& variable) {
        using Value = std::decay_t<decltype(variable)>;
        if constexpr (!std::is_same_v<Value, units::precise_measurement> &&
                      !std::is_same_v<Value, NamespacePtr>) {
          if (!is_finite(variable)) {
            throw std::invalid_argument("geometry components must be finite");
          }
        }
      },
      value);
}

DeclaredType get_declared_type(const VariableValue& value) {
  return std::visit(
      [](const auto& variable) -> DeclaredType {
        using Value = std::decay_t<decltype(variable)>;
        if constexpr (std::is_same_v<Value, units::precise_measurement>) {
          return {VariableType::quantity, variable.units()};
        } else if constexpr (std::is_same_v<Value, Pose>) {
          return {VariableType::pose, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Translation>) {
          return {VariableType::translation, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Polygon>) {
          return {VariableType::polygon, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Rotation>) {
          return {VariableType::rotation, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Transform>) {
          return {VariableType::transform, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Rectangle>) {
          return {VariableType::rectangle, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Ellipse>) {
          return {VariableType::ellipse, units::precise::one};
        } else {
          return {VariableType::name_space, units::precise::one};
        }
      },
      value);
}

bool is_compatible(const DeclaredType& expected, const DeclaredType& actual) {
  return expected.type == actual.type &&
         (expected.type != VariableType::quantity ||
          expected.dimension.base_units() == actual.dimension.base_units());
}

chaiscript::Boxed_Value box_immutable(const VariableRecord& record) {
  const auto& value = record.value;
  return std::visit(
      [](const auto& variable) -> chaiscript::Boxed_Value {
        using Value = std::decay_t<decltype(variable)>;
        if constexpr (std::is_same_v<Value, NamespacePtr>) {
          chaiscript::Namespace object;
          object.set_explicit(true);
          for (const auto& [name, member] : variable->members) {
            object[name] = box_immutable(member);
          }
          return chaiscript::const_var(object);
        } else {
          return chaiscript::const_var(variable);
        }
      },
      value);
}

void store_variable(Variables& variables, std::string name, VariableValue value,
                    const VariableRecord* existing, std::string id,
                    std::string expression, bool allow_reserved_name) {
  validate_variable_name(name, allow_reserved_name);
  validate_geometry(value);
  auto declared_type =
      existing ? existing->declared_type
               : std::make_shared<const DeclaredType>(get_declared_type(value));
  if (existing) {
    if (id.empty()) {
      id = existing->id;
    }
    if (expression.empty()) {
      expression = existing->expression;
    }
  }
  if (!is_compatible(*declared_type, get_declared_type(value))) {
    throw std::invalid_argument(
        "variable value does not match its declared type: " + name);
  }
  variables.insert_or_assign(
      std::move(name),
      VariableRecord{std::move(value), std::move(declared_type), std::move(id),
                     std::move(expression)});
}

void configure_engine(chaiscript::ChaiScript& engine,
                      const Variables& variables) {
  choreo::expression::configure_quantity_bindings(engine);
  configure_geometry_bindings(engine);
  configure_globals(engine, variables);
}

void configure_globals(chaiscript::ChaiScript& engine,
                       const Variables& variables) {
  choreo::expression::configure_quantity_globals(engine);
  for (const auto& [name, record] : variables) {
    engine.set_global(box_immutable(record), name);
  }
}

}  // namespace wpilib::expression::detail
