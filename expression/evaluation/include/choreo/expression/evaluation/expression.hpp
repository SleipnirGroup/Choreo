// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <wpi/math/geometry/Pose2d.hpp>
#include <wpi/math/geometry/Rotation2d.hpp>
#include <wpi/math/geometry/Transform2d.hpp>
#include <wpi/math/geometry/Translation2d.hpp>
#include <wpi/math/geometry/polygon2d.hpp>
#include <wpi/math/shape/Ellipse2d.hpp>
#include <wpi/math/shape/Rectangle2d.hpp>

#include "choreo/expression/evaluation/quantity.hpp"

namespace wpilib::expression {

std::string rename_variable_references(std::string_view source,
                                       std::string_view old_name,
                                       std::string_view new_name);
std::string rename_qualified_variable_references(
    std::string_view source, std::string_view qualified_name,
    std::string_view new_name);

class VariableEvaluationError : public std::invalid_argument {
 public:
  VariableEvaluationError(std::string id, std::string message)
      : std::invalid_argument(std::move(message)), m_id(std::move(id)) {}
  const std::string& id() const noexcept { return m_id; }

 private:
  std::string m_id;
};

enum class VariableType {
  quantity,
  pose,
  translation,
  polygon,
  rotation,
  transform,
  rectangle,
  ellipse
};

using VariableValue =
    std::variant<units::precise_measurement, wpi::math::Pose2d,
                 wpi::math::Translation2d, wpi::math::Polygon2d,
                 wpi::math::Rotation2d, wpi::math::Transform2d,
                 wpi::math::Rectangle2d, wpi::math::Ellipse2d>;

struct VariableDefinition {
  std::string id;
  std::string namespace_path;
  std::string name;
  std::string expression;
  std::optional<VariableType> expected_type;
  std::optional<units::precise_unit> expected_dimension;
};

struct VariableInfo {
  VariableDefinition definition;
  VariableType type;
  std::optional<units::precise_unit> dimension;
  VariableValue value;
};

struct ExpressionDiagnostic {
  enum class Kind { incomplete, syntax, evaluation };
  Kind kind;
  std::string message;
  std::optional<std::size_t> offset;
  std::optional<std::size_t> end_offset;
};

struct ExpressionAnalysis {
  std::optional<std::variant<bool, VariableValue>> value;
  std::optional<VariableType> type;
  std::optional<units::precise_unit> dimension;
  std::vector<std::string> dependencies;
  std::optional<ExpressionDiagnostic> diagnostic;
};

struct FunctionSignature {
  std::string name;
  std::string return_type;
  std::vector<std::string> parameter_types;
  bool variadic;
  // Optional names for human-readable signature help and constructor snippets.
  std::vector<std::string> parameter_names;
  bool is_method = false;
};

struct ExpressionMetadata {
  std::vector<VariableInfo> variables;
  std::vector<std::string> units;
  std::map<std::string, units::precise_unit> unit_dimensions;
  std::vector<FunctionSignature> functions;
};

struct GeometryComponent {
  std::string id;
  double value;
  bool editable;
  std::string reason;
};

enum class GeometryRepresentation {
  standard,
  rectangle_corners,
  polygon_rectangle,
  circle,
  regular_polygon_inscribed_circle,
  regular_polygon_circumscribed_circle
};

struct GeometryHandles {
  VariableType type;
  std::vector<GeometryComponent> components;
  bool can_insert_vertex = false;
  GeometryRepresentation representation = GeometryRepresentation::standard;
};

struct GeometryComponentEdit {
  std::string id;
  double value;
  bool format_degrees = false;
};

struct VariableDocumentResult;
class VariableDocumentEvaluator;

class EvaluationContext {
 public:
  EvaluationContext();
  EvaluationContext(const EvaluationContext&) = default;
  EvaluationContext& operator=(const EvaluationContext&) = default;
  EvaluationContext(EvaluationContext&& other) noexcept;
  EvaluationContext& operator=(EvaluationContext&& other) noexcept;
  void set_variables(std::vector<VariableDefinition> variables);
  std::vector<VariableInfo> get_variables() const;
  std::vector<std::string> find_references(std::string_view variable_id) const;
  ExpressionAnalysis analyze(std::string_view source) const;
  ExpressionMetadata get_expression_metadata() const;
  void rename_variable(std::string_view variable_id, std::string new_name);
  void set_variable(std::string name, units::precise_measurement value);
  void set_variable(std::string name, wpi::math::Pose2d value);
  void set_variable(std::string name, wpi::math::Translation2d value);
  void set_variable(std::string name, wpi::math::Polygon2d value);
  void set_variable(std::string name, wpi::math::Rotation2d value);
  void set_variable(std::string name, wpi::math::Transform2d value);
  void set_variable(std::string name, wpi::math::Rectangle2d value);
  void set_variable(std::string name, wpi::math::Ellipse2d value);
  units::precise_measurement evaluate(
      std::string_view source,
      std::optional<units::precise_unit> expected_dimension =
          std::nullopt) const;
  bool evaluate_boolean(std::string_view source) const;
  wpi::math::Pose2d evaluate_pose(std::string_view source) const;
  wpi::math::Translation2d evaluate_translation(std::string_view source) const;
  wpi::math::Polygon2d evaluate_polygon(std::string_view source) const;
  wpi::math::Rotation2d evaluate_rotation(std::string_view source) const;
  wpi::math::Transform2d evaluate_transform(std::string_view source) const;
  wpi::math::Rectangle2d evaluate_rectangle(std::string_view source) const;
  wpi::math::Ellipse2d evaluate_ellipse(std::string_view source) const;

  /// Evaluates geometry source and reports component IDs, SI values (meters and
  /// radians), editability, representation, and polygon insertion availability.
  /// Literal components and supported variable-plus/minus-literal offsets are
  /// editable; unsupported or computed components remain visible but locked.
  /// Returns an error message for invalid, non-finite, or non-geometry source.
  std::expected<GeometryHandles, std::string> analyze_geometry_handles(
      std::string_view source) const;

  /// Applies component ID/value edits to geometry source. Values are in meters
  /// or radians; variable offsets are adjusted without replacing the variable.
  /// Untouched source and surrounding parentheses are preserved.
  /// Returns rewritten, revalidated source or an error message for invalid
  /// source, duplicate/unknown/locked components, or invalid edit values.
  std::expected<std::string, std::string> edit_geometry_handles(
      std::string_view source,
      std::span<const GeometryComponentEdit> edits) const;

  /// Inserts a literal vertex at the evaluated midpoint of a zero-based edge
  /// in an inline polygon source; the last edge closes the polygon. Preserves
  /// existing vertex expressions and returns rewritten source or an error
  /// message for unsupported geometry, an invalid index, or invalid results.
  std::expected<std::string, std::string> insert_polygon_vertex(
      std::string_view source, std::size_t edge_index) const;

  /// Removes the zero-based vertex from an inline polygon source, preserving
  /// other vertex expressions. Returns rewritten source or an error message
  /// for unsupported geometry, an invalid index, or fewer than three vertices.
  std::expected<std::string, std::string> remove_polygon_vertex(
      std::string_view source, std::size_t vertex_index) const;

 private:
  friend class VariableDocumentEvaluator;
  friend VariableDocumentResult evaluate_variable_document(
      std::string_view source, const EvaluationContext& base_context);
  std::size_t set_variables_reusing(std::vector<VariableDefinition> variables,
                                    const EvaluationContext& previous,
                                    std::span<const unsigned char> changed);
  std::size_t set_variables_impl(std::vector<VariableDefinition> variables,
                                 const EvaluationContext* previous,
                                 std::span<const unsigned char> changed);
  EvaluationContext variable_document_base(
      std::span<const std::string> owned_roots) const;
  bool has_geometry_variable(std::string_view path) const;
  struct Impl;
  struct EngineCache;
  Impl& mutable_impl();
  std::shared_ptr<Impl> m_impl;
  std::shared_ptr<EngineCache> m_engine_cache;
};

}  // namespace wpilib::expression
