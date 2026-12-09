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
#include <wpi/math/shape/Ellipse2d.hpp>
#include <wpi/math/shape/Rectangle2d.hpp>

#include "choreo/expression/evaluation/expression.hpp"

namespace wpilib::expression::detail {

using Pose = wpi::math::Pose2d;
using Translation = wpi::math::Translation2d;
using Rotation = wpi::math::Rotation2d;
using Transform = wpi::math::Transform2d;
using Rectangle = wpi::math::Rectangle2d;
using Ellipse = wpi::math::Ellipse2d;
struct NamespaceValues;
using NamespacePtr = std::shared_ptr<const NamespaceValues>;
using Polygon = wpi::math::Polygon2d;
using VariableValue =
    std::variant<units::precise_measurement, Pose, Translation, Polygon,
                 Rotation, Transform, Rectangle, Ellipse, NamespacePtr>;
enum class VariableType {
  quantity,
  pose,
  translation,
  polygon,
  rotation,
  transform,
  rectangle,
  ellipse,
  name_space
};

struct DeclaredType {
  VariableType type;
  units::precise_unit dimension;
};

DeclaredType get_declared_type(const VariableValue& value);
void validate_geometry(const VariableValue& value);

struct VariableRecord {
  VariableValue value;
  std::shared_ptr<const DeclaredType> declared_type;
  std::string id;
  std::string expression;
};

using Variables = std::map<std::string, VariableRecord>;

struct NamespaceValues {
  Variables members;
};

void store_variable(Variables& variables, std::string name, VariableValue value,
                    const VariableRecord* existing = nullptr,
                    std::string id = {}, std::string expression = {},
                    bool allow_reserved_name = false);
void configure_engine(chaiscript::ChaiScript& engine,
                      const Variables& variables);
void configure_globals(chaiscript::ChaiScript& engine,
                       const Variables& variables);

}  // namespace wpilib::expression::detail
