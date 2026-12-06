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

#include "geometry_bindings.hpp"

namespace wpilib::expression::detail {
namespace {

bool IsFinite(const Translation& value) {
  return std::isfinite(value.X().value()) && std::isfinite(value.Y().value());
}

bool IsFinite(const Rotation& value) {
  return std::isfinite(value.Cos()) && std::isfinite(value.Sin());
}

bool IsFinite(const Pose& value) {
  return IsFinite(value.Translation()) && IsFinite(value.Rotation());
}

bool IsFinite(const Transform& value) {
  return IsFinite(value.Translation()) && IsFinite(value.Rotation());
}

bool IsFinite(const Twist& value) {
  return std::isfinite(value.dx.value()) && std::isfinite(value.dy.value()) &&
         std::isfinite(value.dtheta.value());
}

bool IsFinite(const Rectangle& value) {
  return IsFinite(value.Center()) && std::isfinite(value.XWidth().value()) &&
         std::isfinite(value.YWidth().value());
}

bool IsFinite(const Ellipse& value) {
  return IsFinite(value.Center()) && std::isfinite(value.XSemiAxis().value()) &&
         std::isfinite(value.YSemiAxis().value());
}

bool IsFinite(const Polygon& value) {
  return std::all_of(
      value.Vertices().begin(), value.Vertices().end(),
      [](const Translation& vertex) { return IsFinite(vertex); });
}

void ValidateVariableName(std::string_view name, bool allowReservedName) {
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
  static const std::set<std::string> reservedNames{"quantity",
                                                   "Pose",
                                                   "Translation",
                                                   "Polygon",
                                                   "Rotation",
                                                   "Transform",
                                                   "Twist",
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
                                                   "Log",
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
  if (!allowReservedName &&
      (choreo::expression::UnitRegistry().contains(std::string(name)) ||
       choreo::expression::ConstantRegistry().contains(std::string(name)) ||
       reservedNames.contains(std::string(name)))) {
    throw std::invalid_argument(
        "variable name is reserved by the expression language: " +
        std::string(name));
  }
}

}  // namespace

void ValidateGeometry(const VariableValue& value) {
  std::visit(
      [](const auto& variable) {
        using Value = std::decay_t<decltype(variable)>;
        if constexpr (!std::is_same_v<Value, units::precise_measurement> &&
                      !std::is_same_v<Value, NamespacePtr>) {
          if (!IsFinite(variable)) {
            throw std::invalid_argument("geometry components must be finite");
          }
        }
      },
      value);
}

DeclaredType GetDeclaredType(const VariableValue& value) {
  return std::visit(
      [](const auto& variable) -> DeclaredType {
        using Value = std::decay_t<decltype(variable)>;
        if constexpr (std::is_same_v<Value, units::precise_measurement>) {
          return {VariableType::Quantity, variable.units()};
        } else if constexpr (std::is_same_v<Value, Pose>) {
          return {VariableType::Pose, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Translation>) {
          return {VariableType::Translation, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Polygon>) {
          return {VariableType::Polygon, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Rotation>) {
          return {VariableType::Rotation, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Transform>) {
          return {VariableType::Transform, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Twist>) {
          return {VariableType::Twist, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Rectangle>) {
          return {VariableType::Rectangle, units::precise::one};
        } else if constexpr (std::is_same_v<Value, Ellipse>) {
          return {VariableType::Ellipse, units::precise::one};
        } else {
          return {VariableType::Namespace, units::precise::one};
        }
      },
      value);
}

bool IsCompatible(const DeclaredType& expected, const DeclaredType& actual) {
  return expected.type == actual.type &&
         (expected.type != VariableType::Quantity ||
          expected.dimension.base_units() == actual.dimension.base_units());
}

chaiscript::Boxed_Value BoxImmutable(const VariableRecord& record) {
  const auto& value = record.value;
  return std::visit(
      [](const auto& variable) -> chaiscript::Boxed_Value {
        using Value = std::decay_t<decltype(variable)>;
        if constexpr (std::is_same_v<Value, NamespacePtr>) {
          chaiscript::Namespace object;
          object.set_explicit(true);
          for (const auto& [name, member] : variable->members) {
            object[name] = BoxImmutable(member);
          }
          return chaiscript::const_var(object);
        } else {
          return chaiscript::const_var(variable);
        }
      },
      value);
}

void StoreVariable(Variables& variables, std::string name, VariableValue value,
                   const VariableRecord* existing, std::string id,
                   std::string expression, bool allowReservedName) {
  ValidateVariableName(name, allowReservedName);
  ValidateGeometry(value);
  auto declaredType =
      existing ? existing->declaredType
               : std::make_shared<const DeclaredType>(GetDeclaredType(value));
  if (existing) {
    if (id.empty()) {
      id = existing->id;
    }
    if (expression.empty()) {
      expression = existing->expression;
    }
  }
  if (!IsCompatible(*declaredType, GetDeclaredType(value))) {
    throw std::invalid_argument(
        "variable value does not match its declared type: " + name);
  }
  variables.insert_or_assign(
      std::move(name), VariableRecord{std::move(value), std::move(declaredType),
                                      std::move(id), std::move(expression)});
}

void ConfigureEngine(chaiscript::ChaiScript& engine,
                     const Variables& variables) {
  choreo::expression::ConfigureQuantityBindings(engine);
  ConfigureGeometryBindings(engine);
  ConfigureGlobals(engine, variables);
}

void ConfigureGlobals(chaiscript::ChaiScript& engine,
                      const Variables& variables) {
  choreo::expression::ConfigureQuantityGlobals(engine);
  for (const auto& [name, record] : variables) {
    engine.set_global(BoxImmutable(record), name);
  }
}

}  // namespace wpilib::expression::detail
