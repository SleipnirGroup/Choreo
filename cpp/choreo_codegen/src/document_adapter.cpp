// Copyright (c) Choreo contributors

#include "document_adapter.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "choreo/document/expression.hpp"

namespace choreo::document::codegen::detail {

using Json = wpi::util::json;

SerializedDocument SerializeDocument(const EvaluatedDocument& document) {
  Json project = document.project;
  Json entries = Json::object();
  std::vector<const wpilib::expression::VariableInfo*> variables;
  variables.reserve(document.variables.size());
  for (const auto& variable : document.variables) {
    variables.push_back(&variable);
  }
  std::sort(variables.begin(), variables.end(),
            [](const auto* a, const auto* b) {
              return std::tie(a->definition.namespace_path, a->definition.name,
                              a->definition.id) <
                     std::tie(b->definition.namespace_path, b->definition.name,
                              b->definition.id);
            });
  for (const auto* variablePointer : variables) {
    const auto& variable = *variablePointer;
    if (entries.contains(variable.definition.id)) {
      throw std::invalid_argument("Duplicate variable ID: " +
                                  variable.definition.id);
    }
    Json entry = Json::object("name", variable.definition.name, "namespacePath",
                              variable.definition.namespace_path);
    std::visit(
        [&](const auto& value) {
          using Value = std::remove_cvref_t<decltype(value)>;
          if constexpr (std::is_same_v<Value, units::precise_measurement>) {
            entry["type"] = "Quantity";
            entry["value"] = value.value() * value.units().multiplier();
            const auto base = value.units().base_units();
            entry["dimension"] = Json::object(
                "meter", base.meter(), "kilogram", base.kg(), "second",
                base.second(), "ampere", base.ampere(), "kelvin", base.kelvin(),
                "mole", base.mole(), "candela", base.candela(), "radian",
                base.radian());
          } else {
            if constexpr (std::is_same_v<Value, wpi::math::Pose2d>) {
              entry["type"] = "Pose2d";
            } else if constexpr (std::is_same_v<Value,
                                                wpi::math::Translation2d>) {
              entry["type"] = "Translation2d";
            } else if constexpr (std::is_same_v<Value, wpi::math::Rotation2d>) {
              entry["type"] = "Rotation2d";
            } else if constexpr (std::is_same_v<Value,
                                                wpi::math::Transform2d>) {
              entry["type"] = "Transform2d";
            } else if constexpr (std::is_same_v<Value, wpi::math::Polygon2d>) {
              entry["type"] = "Polygon2d";
            } else if constexpr (std::is_same_v<Value,
                                                wpi::math::Rectangle2d>) {
              entry["type"] = "Rectangle2d";
            } else {
              entry["type"] = "Ellipse2d";
            }
            if constexpr (std::is_same_v<Value, wpi::math::Transform2d>) {
              entry["value"] = Json::object("translation", value.Translation(),
                                            "rotation", value.Rotation());
            } else {
              entry["value"] = ::choreo::document::detail::WriteGeometry(value);
            }
          }
        },
        variable.value);
    entries[variable.definition.id] = std::move(entry);
  }
  project["variables"] = Json::object("variables", std::move(entries));

  std::vector<const Trajectory*> ordered{document.trajectories.begin(),
                                         document.trajectories.end()};
  if (std::ranges::find(ordered, nullptr) != ordered.end()) {
    throw std::invalid_argument("Code generation trajectory must not be null");
  }
  std::sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) {
    return std::tie(a->name, a->uuid) < std::tie(b->name, b->uuid);
  });
  Json trajectories = Json::array();
  for (const auto* trajectory : ordered) {
    trajectories.get_array().push_back(Json{*trajectory});
  }
  return {std::move(project), std::move(trajectories)};
}

}  // namespace choreo::document::codegen::detail
