// Copyright (c) Choreo contributors

#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <chaiscript/chaiscript.hpp>
#include <wpi/math/geometry/Pose2d.hpp>
#include <wpi/math/geometry/Rotation2d.hpp>
#include <wpi/math/geometry/Transform2d.hpp>
#include <wpi/math/geometry/Translation2d.hpp>
#include <wpi/math/geometry/Twist2d.hpp>
#include <wpi/math/shape/Ellipse2d.hpp>
#include <wpi/math/shape/Rectangle2d.hpp>

#include "wpilib-expression/expression.hpp"

namespace wpilib::expression::detail {

using Pose = wpi::math::Pose2d;
using Translation = wpi::math::Translation2d;
using Rotation = wpi::math::Rotation2d;
using Transform = wpi::math::Transform2d;
using Twist = wpi::math::Twist2d;
using Rectangle = wpi::math::Rectangle2d;
using Ellipse = wpi::math::Ellipse2d;
struct NamespaceValues;
using NamespacePtr = std::shared_ptr<const NamespaceValues>;
using Polygon = wpi::math::Polygon2d;
using VariableValue =
    std::variant<units::precise_measurement, Pose, Translation, Polygon,
                 Rotation, Transform, Twist, Rectangle, Ellipse, NamespacePtr>;
enum class VariableType {
  Quantity,
  Pose,
  Translation,
  Polygon,
  Rotation,
  Transform,
  Twist,
  Rectangle,
  Ellipse,
  Namespace
};

struct DeclaredType {
  VariableType type;
  units::precise_unit dimension;
};

DeclaredType GetDeclaredType(const VariableValue& value);
void ValidateGeometry(const VariableValue& value);

struct VariableRecord {
  VariableValue value;
  std::shared_ptr<const DeclaredType> declaredType;
  std::string id;
  std::string expression;
};

using Variables = std::map<std::string, VariableRecord>;

struct NamespaceValues {
  Variables members;
};

void StoreVariable(Variables& variables, std::string name, VariableValue value,
                   const VariableRecord* existing = nullptr,
                   std::string id = {}, std::string expression = {},
                   bool allowReservedName = false);
void ConfigureEngine(chaiscript::ChaiScript& engine,
                     const Variables& variables);
void ConfigureGlobals(chaiscript::ChaiScript& engine,
                      const Variables& variables);

}  // namespace wpilib::expression::detail
