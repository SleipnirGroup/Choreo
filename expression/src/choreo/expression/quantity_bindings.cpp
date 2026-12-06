// Copyright (c) Choreo contributors

#include "choreo/expression/quantity_bindings.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>
#include <string>

#include <chaiscript/chaiscript.hpp>
#include <chaiscript/extras/math.hpp>

namespace choreo::expression {
namespace {

using Measurement = units::precise_measurement;
using Dimension = units::precise_unit;

Dimension measurement_dimension(const Measurement& value) {
  return Dimension{value.units().base_units()};
}

bool is_dimensionless(const Measurement& value) {
  return value.units().base_units() == units::precise::one.base_units();
}

Dimension combine(const Dimension& left, const Dimension& right, int sign) {
  auto combined = sign > 0 ? left * right : left / right;
  return Dimension{combined.base_units()};
}

Dimension angle_dimension() {
  return units::precise::rad;
}

template <auto Function, bool Inverse>
Measurement bind_trig(const Measurement& value) {
  const auto dimension = value.units().base_units();
  if constexpr (Inverse) {
    if (dimension != units::precise::one.base_units()) {
      throw std::invalid_argument(
          "inverse trigonometric functions require a dimensionless value");
    }
  } else if (dimension != units::precise::rad.base_units() &&
             dimension != units::precise::one.base_units()) {
    throw std::invalid_argument(
        "trigonometric functions require an angle or dimensionless value");
  }
  const auto result_unit = Inverse ? units::precise::rad : units::precise::one;
  return Measurement{Function(si_value(value)), result_unit};
}

Measurement power(const Measurement& value, double exponent) {
  if (!std::isfinite(exponent) || std::trunc(exponent) != exponent ||
      std::abs(exponent) > 16.0) {
    throw std::invalid_argument(
        "quantity powers must be integers with magnitude at most 16");
  }
  return pow(value, static_cast<int>(exponent));
}

Measurement add(const Measurement& left, const Measurement& right) {
  if (measurement_dimension(left) != measurement_dimension(right)) {
    throw std::invalid_argument("addition requires matching dimensions");
  }
  return left + right;
}

Measurement subtract(const Measurement& left, const Measurement& right) {
  if (measurement_dimension(left) != measurement_dimension(right)) {
    throw std::invalid_argument("subtraction requires matching dimensions");
  }
  return left - right;
}

Measurement negate(const Measurement& value) {
  return -value;
}
Measurement multiply(const Measurement& left, const Measurement& right) {
  return left * right;
}

Measurement divide(const Measurement& left, const Measurement& right) {
  if (si_value(right) == 0.0) {
    throw std::domain_error("division by zero");
  }
  return left / right;
}

void require_comparable(const Measurement& left, const Measurement& right) {
  if (measurement_dimension(left) != measurement_dimension(right)) {
    throw std::invalid_argument("comparison requires matching dimensions");
  }
}

bool equal(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return si_value(left) == si_value(right);
}
bool less(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return si_value(left) < si_value(right);
}
bool less_equal(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return si_value(left) <= si_value(right);
}
bool greater(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return si_value(left) > si_value(right);
}
bool greater_equal(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return si_value(left) >= si_value(right);
}

Measurement absolute(const Measurement& value) {
  return Measurement{std::abs(si_value(value)), measurement_dimension(value)};
}
Measurement minimum(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return Measurement{std::min(si_value(left), si_value(right)),
                     measurement_dimension(left)};
}
Measurement maximum(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return Measurement{std::max(si_value(left), si_value(right)),
                     measurement_dimension(left)};
}

Measurement dimensionless_math(const Measurement& value,
                               double (*function)(double)) {
  if (!is_dimensionless(value)) {
    throw std::invalid_argument(
        "math function requires a dimensionless quantity");
  }
  return Measurement{function(si_value(value)), units::precise::one};
}
Measurement preserve_dimension_math(const Measurement& value,
                                    double (*function)(double)) {
  return Measurement{function(si_value(value)), measurement_dimension(value)};
}
Measurement integer_dimensionless_math(const Measurement& value,
                                       int (*function)(double)) {
  if (!is_dimensionless(value)) {
    throw std::invalid_argument(
        "math function requires a dimensionless quantity");
  }
  return Measurement{static_cast<double>(function(si_value(value))),
                     units::precise::one};
}

Dimension root_dimension(const Dimension& dimension, int degree) {
  const auto base_units = dimension.base_units();
  const auto root_units = base_units.root(degree);
  if (root_units == units::detail::unit_data(nullptr)) {
    throw std::invalid_argument(
        "quantity dimension is not divisible by the root degree");
  }
  return Dimension{std::pow(dimension.multiplier(), 1.0 / degree), root_units};
}
Measurement square_root(const Measurement& value) {
  return Measurement{std::sqrt(si_value(value)),
                     root_dimension(measurement_dimension(value), 2)};
}
Measurement cube_root(const Measurement& value) {
  return Measurement{std::cbrt(si_value(value)),
                     root_dimension(measurement_dimension(value), 3)};
}
Measurement hypotenuse(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return Measurement{std::hypot(si_value(left), si_value(right)),
                     measurement_dimension(left)};
}
Measurement atan2(const Measurement& y, const Measurement& x) {
  require_comparable(y, x);
  return Measurement{std::atan2(si_value(y), si_value(x)), angle_dimension()};
}
Measurement math_power(const Measurement& value, const Measurement& exponent) {
  if (!is_dimensionless(exponent)) {
    throw std::invalid_argument("power exponent must be dimensionless");
  }
  if (!is_dimensionless(value)) {
    return power(value, si_value(exponent));
  }
  return Measurement{std::pow(si_value(value), si_value(exponent)),
                     units::precise::one};
}
Measurement math_fma(const Measurement& left, const Measurement& right,
                     const Measurement& addend) {
  auto dimension =
      combine(measurement_dimension(left), measurement_dimension(right), 1);
  if (dimension != measurement_dimension(addend)) {
    throw std::invalid_argument("fma product and addend dimensions must match");
  }
  return Measurement{
      std::fma(si_value(left), si_value(right), si_value(addend)), dimension};
}
Measurement copy_sign(const Measurement& value, const Measurement& sign) {
  require_comparable(value, sign);
  return Measurement{std::copysign(si_value(value), si_value(sign)),
                     measurement_dimension(value)};
}
Measurement scale_power_of_two(const Measurement& value, int exponent) {
  return Measurement{std::scalbn(si_value(value), exponent),
                     measurement_dimension(value)};
}
// The standard math functions and ChaiScript conversions require native types.
// NOLINTNEXTLINE(runtime/int)
Measurement scale_power_of_two_long(const Measurement& value, long exponent) {
  return Measurement{std::scalbln(si_value(value), exponent),
                     measurement_dimension(value)};
}
Measurement next_toward(const Measurement& value,
                        const Measurement& direction) {
  require_comparable(value, direction);
  return Measurement{std::nexttoward(si_value(value), static_cast<long double>(
                                                          si_value(direction))),
                     measurement_dimension(value)};
}
Measurement same_dimension_math(const Measurement& left,
                                const Measurement& right,
                                double (*function)(double, double)) {
  require_comparable(left, right);
  return Measurement{function(si_value(left), si_value(right)),
                     measurement_dimension(left)};
}
Measurement integer_rounding(const Measurement& value,
                             // NOLINTNEXTLINE(runtime/int)
                             long long (*function)(double)) {
  if (!is_dimensionless(value)) {
    throw std::invalid_argument(
        "integer rounding requires a dimensionless quantity");
  }
  return Measurement{static_cast<double>(function(si_value(value))),
                     units::precise::one};
}
// NOLINTNEXTLINE(runtime/int)
Measurement long_rounding(const Measurement& value, long (*function)(double)) {
  if (!is_dimensionless(value)) {
    throw std::invalid_argument(
        "integer rounding requires a dimensionless quantity");
  }
  return Measurement{static_cast<double>(function(si_value(value))),
                     units::precise::one};
}
Measurement classify(const Measurement& value) {
  return Measurement{static_cast<double>(std::fpclassify(si_value(value))),
                     units::precise::one};
}

bool is_finite(const Measurement& value) {
  return std::isfinite(si_value(value));
}
bool is_inf(const Measurement& value) {
  return std::isinf(si_value(value));
}
bool is_nan(const Measurement& value) {
  return std::isnan(si_value(value));
}
bool is_normal(const Measurement& value) {
  return std::isnormal(si_value(value));
}
bool sign_bit(const Measurement& value) {
  return std::signbit(si_value(value));
}
bool is_greater(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return std::isgreater(si_value(left), si_value(right));
}
bool is_greater_equal(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return std::isgreaterequal(si_value(left), si_value(right));
}
bool is_less(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return std::isless(si_value(left), si_value(right));
}
bool is_less_equal(const Measurement& left, const Measurement& right) {
  require_comparable(left, right);
  return std::islessequal(si_value(left), si_value(right));
}

}  // namespace

void configure_quantity_bindings(chaiscript::ChaiScript& engine) {
  engine.add(chaiscript::extras::math::bootstrap());
  engine.add(chaiscript::user_type<Measurement>(), "precise_measurement");
  engine.add(chaiscript::type_conversion<double, Measurement>(
      [](double value) { return Measurement{value, units::precise::one}; }));
  engine.add(chaiscript::type_conversion<int, Measurement>([](int value) {
    return Measurement{static_cast<double>(value), units::precise::one};
  }));
  // NOLINTNEXTLINE(runtime/int)
  engine.add(chaiscript::type_conversion<long, Measurement>([](long value) {
    return Measurement{static_cast<double>(value), units::precise::one};
  }));
  engine.add(
      // NOLINTNEXTLINE(runtime/int)
      chaiscript::type_conversion<long long, Measurement>([](long long value) {
        return Measurement{static_cast<double>(value), units::precise::one};
      }));
  engine.add(chaiscript::type_conversion<float, Measurement>([](float value) {
    return Measurement{static_cast<double>(value), units::precise::one};
  }));
  engine.add(chaiscript::fun([](double value, const std::string& unit) {
               auto parsed = units::unit_from_string(unit);
               if (units::is_error(parsed)) {
                 throw chaiscript::exception::eval_error(
                     "unknown or malformed unit: " + unit);
               }
               return Measurement{value, parsed};
             }),
             "quantity");
  engine.add(chaiscript::fun(&add), "+");
  engine.add(chaiscript::fun(&subtract), "-");
  engine.add(chaiscript::fun(&negate), "-");
  engine.add(chaiscript::fun(&multiply), "*");
  engine.add(chaiscript::fun(&divide), "/");
  engine.add(chaiscript::fun(&power), "^");
  engine.add(chaiscript::fun(&equal), "==");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        return !equal(left, right);
      }),
      "!=");
  engine.add(chaiscript::fun(&less), "<");
  engine.add(chaiscript::fun(&less_equal), "<=");
  engine.add(chaiscript::fun(&greater), ">");
  engine.add(chaiscript::fun(&greater_equal), ">=");
  engine.add(chaiscript::fun(&absolute), "abs");
  engine.add(chaiscript::fun(&absolute), "fabs");
  engine.add(chaiscript::fun(&minimum), "min");
  engine.add(chaiscript::fun(&minimum), "minimum");
  engine.add(chaiscript::fun(&maximum), "max");
  engine.add(chaiscript::fun(&maximum), "maximum");
#define ADD_DIMENSIONLESS_MATH(name)                                   \
  engine.add(chaiscript::fun([](const Measurement& value) {            \
               return dimensionless_math(                              \
                   value, static_cast<double (*)(double)>(std::name)); \
             }),                                                       \
             #name)
#define ADD_PRESERVING_MATH(name)                                      \
  engine.add(chaiscript::fun([](const Measurement& value) {            \
               return preserve_dimension_math(                         \
                   value, static_cast<double (*)(double)>(std::name)); \
             }),                                                       \
             #name)
  ADD_DIMENSIONLESS_MATH(sinh);
  ADD_DIMENSIONLESS_MATH(cosh);
  ADD_DIMENSIONLESS_MATH(tanh);
  ADD_DIMENSIONLESS_MATH(asinh);
  ADD_DIMENSIONLESS_MATH(acosh);
  ADD_DIMENSIONLESS_MATH(atanh);
  ADD_DIMENSIONLESS_MATH(exp);
  ADD_DIMENSIONLESS_MATH(expm1);
  ADD_DIMENSIONLESS_MATH(log);
  ADD_DIMENSIONLESS_MATH(log10);
  ADD_DIMENSIONLESS_MATH(log1p);
  ADD_DIMENSIONLESS_MATH(log2);
  ADD_DIMENSIONLESS_MATH(logb);
  ADD_DIMENSIONLESS_MATH(erf);
  ADD_DIMENSIONLESS_MATH(erfc);
  ADD_DIMENSIONLESS_MATH(tgamma);
  ADD_DIMENSIONLESS_MATH(lgamma);
  ADD_PRESERVING_MATH(floor);
  ADD_PRESERVING_MATH(ceil);
  ADD_PRESERVING_MATH(round);
  ADD_PRESERVING_MATH(trunc);
  ADD_PRESERVING_MATH(rint);
  ADD_PRESERVING_MATH(nearbyint);
#undef ADD_DIMENSIONLESS_MATH
#undef ADD_PRESERVING_MATH
  engine.add(chaiscript::fun([](const Measurement& value) {
               return integer_dimensionless_math(
                   value, static_cast<int (*)(double)>(std::ilogb));
             }),
             "ilogb");
  engine.add(chaiscript::fun(&square_root), "sqrt");
  engine.add(chaiscript::fun(&cube_root), "cbrt");
  engine.add(chaiscript::fun(&hypotenuse), "hypot");
  engine.add(chaiscript::fun(&atan2), "atan2");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        return same_dimension_math(
            left, right, static_cast<double (*)(double, double)>(std::fmod));
      }),
      "fmod");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        return same_dimension_math(
            left, right,
            static_cast<double (*)(double, double)>(std::remainder));
      }),
      "remainder");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        return same_dimension_math(
            left, right, static_cast<double (*)(double, double)>(std::fmin));
      }),
      "fmin");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        return same_dimension_math(
            left, right, static_cast<double (*)(double, double)>(std::fmax));
      }),
      "fmax");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        return same_dimension_math(
            left, right, static_cast<double (*)(double, double)>(std::fdim));
      }),
      "fdim");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        return same_dimension_math(
            left, right,
            static_cast<double (*)(double, double)>(std::nextafter));
      }),
      "nextafter");
  engine.add(chaiscript::fun(&next_toward), "nexttoward");
  engine.add(chaiscript::fun([](const Measurement& value, int exponent) {
               return scale_power_of_two(value, exponent);
             }),
             "ldexp");
  engine.add(chaiscript::fun([](const Measurement& value, int exponent) {
               return scale_power_of_two(value, exponent);
             }),
             "scalbn");
  // NOLINTNEXTLINE(runtime/int)
  engine.add(chaiscript::fun([](const Measurement& value, long exponent) {
               return scale_power_of_two_long(value, exponent);
             }),
             "scalbln");
  engine.add(chaiscript::fun(&copy_sign), "copysign");
  engine.add(chaiscript::fun(&math_fma), "fma");
  engine.add(chaiscript::fun(&math_power), "pow");
  engine.add(chaiscript::fun([](const Measurement& value, double exponent) {
               return math_power(value,
                                 Measurement{exponent, units::precise::one});
             }),
             "pow");
  engine.add(chaiscript::fun(&is_finite), "isfinite");
  engine.add(chaiscript::fun(&is_inf), "isinf");
  engine.add(chaiscript::fun(&is_nan), "isnan");
  engine.add(chaiscript::fun(&is_normal), "isnormal");
  engine.add(chaiscript::fun(&sign_bit), "signbit");
  engine.add(chaiscript::fun(&is_greater), "isgreater");
  engine.add(chaiscript::fun(&is_greater_equal), "isgreaterequal");
  engine.add(chaiscript::fun(&is_less), "isless");
  engine.add(chaiscript::fun(&is_less_equal), "islessequal");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        require_comparable(left, right);
        return std::islessgreater(si_value(left), si_value(right));
      }),
      "islessgreater");
  engine.add(
      chaiscript::fun([](const Measurement& left, const Measurement& right) {
        require_comparable(left, right);
        return std::isunordered(si_value(left), si_value(right));
      }),
      "isunordered");
  engine.add(chaiscript::fun(&classify), "fpclassify");
  engine.add(chaiscript::fun([](const Measurement& value) {
               return long_rounding(value,
                                    // NOLINTNEXTLINE(runtime/int)
                                    static_cast<long (*)(double)>(std::lrint));
             }),
             "lrint");
  engine.add(chaiscript::fun([](const Measurement& value) {
               return long_rounding(value,
                                    // NOLINTNEXTLINE(runtime/int)
                                    static_cast<long (*)(double)>(std::lround));
             }),
             "lround");
  engine.add(chaiscript::fun([](const Measurement& value) {
               return integer_rounding(
                   // NOLINTNEXTLINE(runtime/int)
                   value, static_cast<long long (*)(double)>(std::llrint));
             }),
             "llrint");
  engine.add(chaiscript::fun([](const Measurement& value) {
               return integer_rounding(
                   // NOLINTNEXTLINE(runtime/int)
                   value, static_cast<long long (*)(double)>(std::llround));
             }),
             "llround");
  engine.add(chaiscript::fun(
                 &bind_trig<static_cast<double (*)(double)>(std::sin), false>),
             "sin");
  engine.add(chaiscript::fun(
                 &bind_trig<static_cast<double (*)(double)>(std::cos), false>),
             "cos");
  engine.add(chaiscript::fun(
                 &bind_trig<static_cast<double (*)(double)>(std::tan), false>),
             "tan");
  engine.add(chaiscript::fun(
                 &bind_trig<static_cast<double (*)(double)>(std::asin), true>),
             "asin");
  engine.add(chaiscript::fun(
                 &bind_trig<static_cast<double (*)(double)>(std::acos), true>),
             "acos");
  engine.add(chaiscript::fun(
                 &bind_trig<static_cast<double (*)(double)>(std::atan), true>),
             "atan");
  engine.add(chaiscript::fun([](double value, const Measurement& quantity) {
               return quantity * value;
             }),
             "*");
  engine.add(chaiscript::fun([](const Measurement& quantity, double value) {
               return quantity * value;
             }),
             "*");
  engine.add(chaiscript::fun([](const Measurement& quantity, double value) {
               if (value == 0.0) {
                 throw std::domain_error("division by zero");
               }
               return quantity / value;
             }),
             "/");
#undef BIND_MEASUREMENT_OPERATOR
}

}  // namespace choreo::expression
