// Copyright (c) Choreo contributors

#include "geometry_bindings.hpp"

#include <cmath>
#include <numbers>
#include <span>
#include <stdexcept>
#include <typeinfo>
#include <utility>
#include <vector>

#include <wpi/math/geometry/Pose2d.hpp>
#include <wpi/math/geometry/Rotation2d.hpp>
#include <wpi/math/geometry/Transform2d.hpp>
#include <wpi/math/geometry/Translation2d.hpp>
#include <wpi/math/shape/Ellipse2d.hpp>
#include <wpi/math/shape/Rectangle2d.hpp>

#include "choreo/expression/evaluation/expression.hpp"

namespace wpilib::expression::detail {
namespace {

using Pose = wpi::math::Pose2d;
using Translation = wpi::math::Translation2d;
using Rotation = wpi::math::Rotation2d;
using Transform = wpi::math::Transform2d;
using Ellipse = wpi::math::Ellipse2d;
using Rectangle = wpi::math::Rectangle2d;
using Polygon = wpi::math::Polygon2d;
using wpi::units::meter_t;
using wpi::units::radian_t;

template <typename unit_value>
void register_measurement_conversion(chaiscript::ChaiScript& engine,
                                     const units::precise_unit& unit) {
  engine.add(
      chaiscript::type_conversion<units::precise_measurement, unit_value>(
          [](const units::precise_measurement& value) {
            if (!std::isfinite(si_value(value))) {
              throw chaiscript::exception::bad_boxed_cast(
                  chaiscript::user_type<units::precise_measurement>(),
                  typeid(unit_value), "geometry quantity must be finite");
            }
            auto converted = try_as<unit_value>(value);
            if (!converted) {
              throw chaiscript::exception::bad_boxed_cast(
                  chaiscript::user_type<units::precise_measurement>(),
                  typeid(unit_value), "quantity has an incompatible dimension");
            }
            return *converted;
          }));
  engine.add(
      chaiscript::type_conversion<unit_value, units::precise_measurement>(
          [unit](const unit_value& value) {
            if (!std::isfinite(value.value())) {
              throw chaiscript::exception::bad_boxed_cast(
                  chaiscript::user_type<unit_value>(),
                  typeid(units::precise_measurement),
                  "geometry result must be finite");
            }
            try {
              return from(value.value(), unit);
            } catch (const std::domain_error&) {
              throw chaiscript::exception::bad_boxed_cast(
                  chaiscript::user_type<unit_value>(),
                  typeid(units::precise_measurement),
                  "unit value cannot be converted to a quantity");
            }
          }));
}

double geometry_scalar(double value) {
  if (!std::isfinite(value)) {
    throw std::domain_error("geometry scalar must be finite");
  }
  return value;
}

double geometry_scalar(const units::precise_measurement& value) {
  if (value.units().base_units() != units::precise::one.base_units()) {
    throw std::invalid_argument("geometry scalar must be dimensionless");
  }
  return geometry_scalar(wpilib::expression::detail::si_value(value));
}

double geometry_divisor(double value) {
  if (geometry_scalar(value) == 0.0) {
    throw std::domain_error("division by zero");
  }
  return value;
}

double geometry_divisor(const units::precise_measurement& value) {
  return geometry_divisor(geometry_scalar(value));
}

template <typename Geometry>
Geometry nearest_geometry(const Geometry& origin,
                          const std::vector<chaiscript::Boxed_Value>& values) {
  if (values.empty()) {
    throw std::invalid_argument("nearest requires a non-empty collection");
  }
  std::vector<Geometry> candidates;
  candidates.reserve(values.size());
  for (const auto& value : values) {
    candidates.push_back(chaiscript::boxed_cast<Geometry>(value));
  }
  return origin.Nearest(std::span<const Geometry>{candidates});
}

Translation nearest_polygon(const Translation& origin, const Polygon& polygon) {
  return polygon.nearest(origin);
}

Polygon regular_polygon(const Pose& center, meter_t radius,
                        const units::precise_measurement& count,
                        bool inscribed_circle) {
  const auto vertices = geometry_scalar(count);
  if (vertices < 3 || vertices > 4096 || std::floor(vertices) != vertices) {
    throw std::invalid_argument(
        "regular polygon vertex count must be an integer from 3 to 4096");
  }
  if (!std::isfinite(radius.value()) || radius.value() <= 0) {
    throw std::invalid_argument(
        "regular polygon radius must be positive and finite");
  }
  const auto half_angle = std::numbers::pi / vertices;
  const auto circumradius =
      inscribed_circle ? radius.value() / std::cos(half_angle) : radius.value();
  if (!std::isfinite(center.X().value()) ||
      !std::isfinite(center.Y().value()) ||
      !std::isfinite(center.Rotation().Radians().value()) ||
      !std::isfinite(circumradius)) {
    throw std::invalid_argument("regular polygon geometry must be finite");
  }
  std::vector<Translation> points;
  points.reserve(static_cast<std::size_t>(vertices));
  for (int i = 0; i < static_cast<int>(vertices); ++i) {
    const auto angle = center.Rotation().Radians().value() +
                       (inscribed_circle ? half_angle : 0) +
                       2 * std::numbers::pi * i / vertices;
    const auto x = center.X() + meter_t{circumradius * std::cos(angle)};
    const auto y = center.Y() + meter_t{circumradius * std::sin(angle)};
    if (!std::isfinite(x.value()) || !std::isfinite(y.value())) {
      throw std::invalid_argument("regular polygon vertices must be finite");
    }
    points.emplace_back(x, y);
  }
  return Polygon{std::move(points)};
}

}  // namespace

void configure_geometry_bindings(chaiscript::ChaiScript& engine) {
#define BIND_METHOD(type, method) \
  engine.add(chaiscript::fun(&type::method), #method)
#define BIND_CONSTRUCTOR(type, ...) \
  engine.add(chaiscript::constructor<type(__VA_ARGS__)>(), #type)
#define BIND_LAMBDA(name, ...) engine.add(chaiscript::fun(__VA_ARGS__), #name)
// Implicitly copies are used for methods and accessors that return objects by
// value rather than by reference. This ensures that ChaiScript receives a copy
// of the object, preventing dangling references and maintaining value semantics
// within the scripting environment.
#define BIND_COPY_METHOD(type, method) \
  BIND_LAMBDA(method, [](const type& object) { return object.method(); })
#define BIND_COPY_ACCESS(type, member) \
  BIND_LAMBDA(member, [](const type& object) { return object.member; })
#define BIND_EQUALITY(type)                                                   \
  BIND_LAMBDA(                                                                \
      ==, [](const type& left, const type& right) { return left == right; }); \
  BIND_LAMBDA(                                                                \
      !=, [](const type& left, const type& right) { return left != right; })
#define BIND_SCALING(type)                                                  \
  BIND_LAMBDA(*, [](const type& object, double scalar) {                    \
    return object * geometry_scalar(scalar);                                \
  });                                                                       \
  BIND_LAMBDA(*, [](const type& object,                                     \
                    const units::precise_measurement& scalar) {             \
    return object * geometry_scalar(scalar);                                \
  });                                                                       \
  BIND_LAMBDA(/, [](const type& object, double scalar) {                    \
    return object / geometry_divisor(scalar);                               \
  });                                                                       \
  BIND_LAMBDA(                                                              \
      /, [](const type& object, const units::precise_measurement& scalar) { \
          return object / geometry_divisor(scalar);                         \
        })

  engine.add(chaiscript::user_type<Pose>(), "Pose");
  engine.add(chaiscript::user_type<Translation>(), "Translation");
  engine.add(chaiscript::user_type<Rotation>(), "Rotation");
  engine.add(chaiscript::user_type<Transform>(), "Transform");
  engine.add(chaiscript::user_type<Rectangle>(), "Rectangle");
  engine.add(chaiscript::user_type<Ellipse>(), "Ellipse");
  engine.add(chaiscript::user_type<wpi::util::array<Translation, 2>>(),
             "EllipseFocalPoints");
  engine.add(chaiscript::user_type<Polygon>(), "Polygon");
  BIND_LAMBDA(Polygon, [](const Rectangle& rectangle) {
    const auto x = rectangle.XWidth() / 2;
    const auto y = rectangle.YWidth() / 2;
    const auto rotation = rectangle.Center().Rotation();
    const auto center = rectangle.Center().Translation();
    return Polygon{std::vector<Translation>{
        center + Translation{x, y}.RotateBy(rotation),
        center + Translation{x, -y}.RotateBy(rotation),
        center + Translation{-x, -y}.RotateBy(rotation),
        center + Translation{-x, y}.RotateBy(rotation)}};
  });
  BIND_LAMBDA(Inscribed, [](const Pose& center, meter_t radius,
                            const units::precise_measurement& vertices) {
    return regular_polygon(center, radius, vertices, true);
  });
  BIND_LAMBDA(Circumscribed, [](const Pose& center, meter_t radius,
                                const units::precise_measurement& vertices) {
    return regular_polygon(center, radius, vertices, false);
  });
  BIND_LAMBDA(Inscribed,
              [](meter_t x, meter_t y, radian_t heading, meter_t radius,
                 const units::precise_measurement& vertices) {
                return regular_polygon(Pose{x, y, Rotation{heading}}, radius,
                                       vertices, true);
              });
  BIND_LAMBDA(Circumscribed,
              [](meter_t x, meter_t y, radian_t heading, meter_t radius,
                 const units::precise_measurement& vertices) {
                return regular_polygon(Pose{x, y, Rotation{heading}}, radius,
                                       vertices, false);
              });
  BIND_LAMBDA(Nearest, [](const Polygon& polygon, const Translation& point) {
    return polygon.nearest(point);
  });
  BIND_LAMBDA(Size, [](const Polygon& polygon) {
    return static_cast<int>(polygon.size());
  });
  BIND_LAMBDA([], [](const Polygon& polygon, int index) {
    if (index < 0) {
      throw std::out_of_range("polygon vertex index is out of range");
    }
    return polygon.at(static_cast<std::size_t>(index));
  });

  register_measurement_conversion<wpi::units::meter_t>(engine,
                                                       units::precise::m);
  register_measurement_conversion<wpi::units::radian_t>(engine,
                                                        units::precise::rad);
  register_measurement_conversion<wpi::units::degree_t>(
      engine,
      units::precise_unit(std::numbers::pi / 180.0, units::precise::rad));
  register_measurement_conversion<wpi::units::square_meter_t>(
      engine, units::precise::m.pow(2));

  BIND_LAMBDA(Pose, [](radian_t angle) {
    return Pose{Translation{}, Rotation{angle}};
  });
  BIND_LAMBDA(Pose, [](const Rotation& rotation) {
    return Pose{Translation{}, rotation};
  });
  BIND_LAMBDA(Pose, [](const Translation& translation) {
    return Pose{translation, Rotation{}};
  });
  BIND_LAMBDA(Pose,
              [](meter_t x, meter_t y) { return Pose{x, y, Rotation{}}; });
  BIND_LAMBDA(Pose, [](const Translation& translation, radian_t angle) {
    return Pose{translation, Rotation{angle}};
  });
  BIND_LAMBDA(Pose, [](meter_t x, meter_t y, radian_t angle) {
    return Pose{x, y, Rotation{angle}};
  });
  BIND_CONSTRUCTOR(Pose, meter_t, meter_t, Rotation);
  BIND_CONSTRUCTOR(Pose, Translation, Rotation);
  BIND_CONSTRUCTOR(Pose);
  BIND_METHOD(Pose, X);
  BIND_METHOD(Pose, Y);
  // These make copies instead of references.
  BIND_COPY_METHOD(Pose, Translation);
  BIND_COPY_METHOD(Pose, Rotation);
  BIND_LAMBDA(Distance, [](const Pose& pose, const Pose& other) {
    return pose.Translation().Distance(other.Translation());
  });
  BIND_METHOD(Pose, RotateBy);
  BIND_METHOD(Pose, RotateAround);
  BIND_METHOD(Pose, RelativeTo);
  BIND_METHOD(Pose, TransformBy);
  BIND_LAMBDA(Nearest, &nearest_geometry<Pose>);
  BIND_LAMBDA(+, [](const Pose& pose, const Transform& transform) {
    return pose + transform;
  });
  BIND_LAMBDA(-,
              [](const Pose& left, const Pose& right) { return left - right; });
  BIND_EQUALITY(Pose);
  BIND_SCALING(Pose);

  BIND_CONSTRUCTOR(Translation, meter_t, meter_t);
  BIND_CONSTRUCTOR(Translation, meter_t, const Rotation&);
  BIND_LAMBDA(Translation, [](meter_t radius, radian_t angle) {
    return Translation{radius, Rotation{angle}};
  });
  BIND_CONSTRUCTOR(Translation);
  BIND_METHOD(Translation, X);
  BIND_METHOD(Translation, Y);
  BIND_METHOD(Translation, Distance);
  BIND_METHOD(Translation, SquaredDistance);
  BIND_METHOD(Translation, RotateBy);
  BIND_METHOD(Translation, RotateAround);
  BIND_METHOD(Translation, Norm);
  BIND_METHOD(Translation, SquaredNorm);
  BIND_METHOD(Translation, Dot);
  BIND_METHOD(Translation, Cross);
  BIND_LAMBDA(Nearest, &nearest_geometry<Translation>);
  BIND_LAMBDA(Nearest, &nearest_polygon);
  BIND_LAMBDA([], [](const std::vector<Translation>& values, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= values.size()) {
      throw std::out_of_range("translation array index is out of range");
    }
    return values[static_cast<std::size_t>(index)];
  });
  BIND_LAMBDA(Angle, [](const Translation& translation) {
    auto angle = translation.Angle();
    if (!angle) {
      throw std::domain_error("translation angle is undefined");
    }
    return *angle;
  });
  BIND_LAMBDA(+, [](const Translation& left, const Translation& right) {
    return left + right;
  });
  BIND_LAMBDA(-, [](const Translation& left, const Translation& right) {
    return left - right;
  });
  BIND_LAMBDA(-, [](const Translation& value) { return -value; });
  BIND_EQUALITY(Translation);
  BIND_SCALING(Translation);

  BIND_CONSTRUCTOR(Rotation, radian_t);
  BIND_CONSTRUCTOR(Rotation, double, double);
  BIND_CONSTRUCTOR(Rotation);
  BIND_METHOD(Rotation, Radians);
  BIND_METHOD(Rotation, Degrees);
  BIND_METHOD(Rotation, RotateBy);
  BIND_METHOD(Rotation, RelativeTo);
  BIND_METHOD(Rotation, Cos);
  BIND_METHOD(Rotation, Sin);
  BIND_METHOD(Rotation, Tan);
  BIND_LAMBDA(+, [](const Rotation& left, const Rotation& right) {
    return left + right;
  });
  BIND_LAMBDA(-, [](const Rotation& left, const Rotation& right) {
    return left - right;
  });
  BIND_LAMBDA(-, [](const Rotation& value) { return -value; });
  BIND_EQUALITY(Rotation);
  BIND_SCALING(Rotation);

  BIND_LAMBDA(Transform, [](radian_t angle) {
    return Transform{Translation{}, Rotation{angle}};
  });
  BIND_LAMBDA(Transform, [](const Rotation& rotation) {
    return Transform{Translation{}, rotation};
  });
  BIND_LAMBDA(Transform, [](const Translation& translation) {
    return Transform{translation, Rotation{}};
  });
  BIND_LAMBDA(Transform,
              [](meter_t x, meter_t y) { return Transform{x, y, Rotation{}}; });
  BIND_LAMBDA(Transform, [](const Translation& translation, radian_t angle) {
    return Transform{translation, Rotation{angle}};
  });
  BIND_LAMBDA(Transform, [](meter_t x, meter_t y, radian_t angle) {
    return Transform{x, y, Rotation{angle}};
  });
  BIND_CONSTRUCTOR(Transform, meter_t, meter_t, Rotation);
  BIND_CONSTRUCTOR(Transform, Translation, Rotation);
  BIND_CONSTRUCTOR(Transform, const Pose&, const Pose&);
  BIND_CONSTRUCTOR(Transform);
  BIND_METHOD(Transform, X);
  BIND_METHOD(Transform, Y);
  BIND_COPY_METHOD(Transform, Translation);
  BIND_COPY_METHOD(Transform, Rotation);
  BIND_METHOD(Transform, Inverse);
  BIND_LAMBDA(+, [](const Transform& left, const Transform& right) {
    return left + right;
  });
  BIND_EQUALITY(Transform);
  BIND_SCALING(Transform);

  BIND_CONSTRUCTOR(Rectangle, const Pose&, meter_t, meter_t);
  BIND_LAMBDA(Rectangle, [](meter_t width, meter_t height) {
    return Rectangle{Pose{}, width, height};
  });
  // The corner pose heading aligns the rectangle's local x axis; the opposite
  // corner is in the same frame as the corner pose.
  BIND_LAMBDA(Rectangle, [](const Pose& corner, const Translation& opposite) {
    const auto local =
        (opposite - corner.Translation()).RotateBy(-corner.Rotation());
    return Rectangle{
        Pose{(corner.Translation() + opposite) / 2.0, corner.Rotation()},
        meter_t{std::abs(local.X().value())},
        meter_t{std::abs(local.Y().value())}};
  });
  BIND_LAMBDA(Rectangle,
              [](meter_t x, meter_t y, meter_t width, meter_t height) {
                return Rectangle{Pose{x, y, Rotation{}}, width, height};
              });
  BIND_LAMBDA(Rectangle, [](meter_t x, meter_t y, radian_t heading,
                            meter_t width, meter_t height) {
    return Rectangle{Pose{x, y, Rotation{heading}}, width, height};
  });
  BIND_COPY_METHOD(Rectangle, Center);
  BIND_COPY_METHOD(Rectangle, Rotation);
  BIND_METHOD(Rectangle, XWidth);
  BIND_METHOD(Rectangle, YWidth);
  BIND_METHOD(Rectangle, TransformBy);
  BIND_METHOD(Rectangle, RotateBy);
  BIND_METHOD(Rectangle, Intersects);
  BIND_METHOD(Rectangle, Contains);
  BIND_METHOD(Rectangle, Distance);
  BIND_METHOD(Rectangle, Nearest);
  BIND_LAMBDA(==, [](const Rectangle& left, const Rectangle& right) {
    return left == right;
  });
  BIND_LAMBDA(!=, [](const Rectangle& left, const Rectangle& right) {
    return left != right;
  });

  BIND_CONSTRUCTOR(Ellipse, const Pose&, meter_t, meter_t);
  BIND_CONSTRUCTOR(Ellipse, const Translation&, double);
  BIND_LAMBDA(Ellipse, [](const Translation& center, meter_t radius) {
    return Ellipse{center, radius.value()};
  });
  BIND_LAMBDA(Ellipse, [](meter_t x, meter_t y, meter_t radius) {
    return Ellipse{Translation{x, y}, radius.value()};
  });
  BIND_LAMBDA(Ellipse, [](meter_t x, meter_t y, meter_t x_semi_axis,
                          meter_t y_semi_axis) {
    return Ellipse{Pose{x, y, Rotation{}}, x_semi_axis, y_semi_axis};
  });
  BIND_LAMBDA(Ellipse, [](meter_t x, meter_t y, radian_t heading,
                          meter_t x_semi_axis, meter_t y_semi_axis) {
    return Ellipse{Pose{x, y, Rotation{heading}}, x_semi_axis, y_semi_axis};
  });
  BIND_COPY_METHOD(Ellipse, Center);
  BIND_COPY_METHOD(Ellipse, Rotation);
  BIND_METHOD(Ellipse, XSemiAxis);
  BIND_METHOD(Ellipse, YSemiAxis);
  BIND_METHOD(Ellipse, FocalPoints);
  BIND_LAMBDA(
      [], [](const wpi::util::array<Translation, 2>& points, int index) {
        if (index < 0 || index >= 2) {
          throw std::out_of_range("ellipse focal point index must be 0 or 1");
        }
        return points[static_cast<std::size_t>(index)];
      });
  BIND_METHOD(Ellipse, TransformBy);
  BIND_METHOD(Ellipse, RotateBy);
  BIND_METHOD(Ellipse, Intersects);
  BIND_METHOD(Ellipse, Contains);
  BIND_METHOD(Ellipse, Distance);
  BIND_METHOD(Ellipse, Nearest);
  BIND_LAMBDA(==, [](const Ellipse& left, const Ellipse& right) {
    return left == right;
  });
  BIND_LAMBDA(!=, [](const Ellipse& left, const Ellipse& right) {
    return left != right;
  });

#undef BIND_METHOD
#undef BIND_CONSTRUCTOR
#undef BIND_LAMBDA
#undef BIND_COPY_METHOD
#undef BIND_COPY_ACCESS
#undef BIND_EQUALITY
#undef BIND_SCALING
}

}  // namespace wpilib::expression::detail
