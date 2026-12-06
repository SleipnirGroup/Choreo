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

#include <wpi/math/geometry/Polygon2d.hpp>
#include <wpi/math/geometry/Pose2d.hpp>
#include <wpi/math/geometry/Rotation2d.hpp>
#include <wpi/math/geometry/Transform2d.hpp>
#include <wpi/math/geometry/Translation2d.hpp>
#include <wpi/math/geometry/Twist2d.hpp>
#include <wpi/math/shape/Ellipse2d.hpp>
#include <wpi/math/shape/Rectangle2d.hpp>

#include "wpilib-expression/quantity.hpp"

namespace wpilib::expression {

struct SetupVariable {
  std::string id;
  std::string name;
  std::string initializer;
};

std::string RenameVariableReferences(std::string_view source,
                                     std::string_view oldName,
                                     std::string_view newName);
std::string RenameQualifiedVariableReferences(std::string_view source,
                                              std::string_view qualifiedName,
                                              std::string_view newName);
std::vector<SetupVariable> RenameSetupVariable(
    std::span<const SetupVariable> variables, std::string_view id,
    std::string_view newName);

class SetupVariableError : public std::invalid_argument {
 public:
  SetupVariableError(std::string id, std::string message)
      : std::invalid_argument("setup variable '" + id + "': " + message),
        id_(std::move(id)) {}
  const std::string& Id() const noexcept { return id_; }

 private:
  std::string id_;
};

class VariableEvaluationError : public std::invalid_argument {
 public:
  VariableEvaluationError(std::string id, std::string message)
      : std::invalid_argument(std::move(message)), id_(std::move(id)) {}
  const std::string& Id() const noexcept { return id_; }

 private:
  std::string id_;
};

enum class VariableType {
  Quantity,
  Pose,
  Translation,
  Polygon,
  Rotation,
  Transform,
  Twist,
  Rectangle,
  Ellipse
};

using VariableValue = std::variant<
    units::precise_measurement, wpi::math::Pose2d, wpi::math::Translation2d,
    wpi::math::Polygon2d, wpi::math::Rotation2d, wpi::math::Transform2d,
    wpi::math::Twist2d, wpi::math::Rectangle2d, wpi::math::Ellipse2d>;

struct VariableDefinition {
  std::string id;
  std::string namespacePath;
  std::string name;
  std::string expression;
  std::optional<VariableType> expectedType;
  std::optional<units::precise_unit> expectedDimension;
};

struct VariableInfo {
  VariableDefinition definition;
  VariableType type;
  std::optional<units::precise_unit> dimension;
  VariableValue value;
};

struct ExpressionDiagnostic {
  enum class Kind { Incomplete, Syntax, Evaluation };
  Kind kind;
  std::string message;
  std::optional<std::size_t> offset;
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
  std::string returnType;
  std::vector<std::string> parameterTypes;
  bool variadic;
  // Optional names for human-readable signature help and constructor snippets.
  std::vector<std::string> parameterNames;
  bool isMethod = false;
};

struct ExpressionMetadata {
  std::vector<VariableInfo> variables;
  std::vector<std::string> units;
  std::map<std::string, units::precise_unit> unitDimensions;
  std::vector<FunctionSignature> functions;
};

struct WaypointPoseEdit {
  std::optional<double> x;
  std::optional<double> y;
  std::optional<double> heading;
};

struct WaypointPoseEditability {
  bool x;
  bool y;
  bool heading;
};

struct WaypointPoseEditError {
  enum class Code { InvalidExpression, NotLiteral, NonFinite };
  Code code;
  std::string message;
};

struct GeometryComponent {
  std::string id;
  double value;
  bool editable;
  std::string reason;
};

enum class GeometryRepresentation {
  Standard,
  RectangleCorners,
  Circle,
  RegularPolygonInscribedCircle,
  RegularPolygonCircumscribedCircle
};

struct GeometryHandles {
  VariableType type;
  std::vector<GeometryComponent> components;
  bool canInsertVertex = false;
  GeometryRepresentation representation = GeometryRepresentation::Standard;
};

struct GeometryComponentEdit {
  std::string id;
  double value;
};

class EvaluationContext {
 public:
  EvaluationContext();
  EvaluationContext(const EvaluationContext&) = default;
  EvaluationContext& operator=(const EvaluationContext&) = default;
  EvaluationContext(EvaluationContext&& other) noexcept;
  EvaluationContext& operator=(EvaluationContext&& other) noexcept;
  void SetSetupVariables(std::span<const SetupVariable> variables);
  void SetVariables(std::vector<VariableDefinition> variables);
  std::vector<VariableInfo> GetVariables() const;
  std::vector<std::string> FindReferences(std::string_view variableId) const;
  ExpressionAnalysis Analyze(std::string_view source) const;
  ExpressionMetadata GetExpressionMetadata() const;
  void RenameVariable(std::string_view variableId, std::string newName);
  void SetVariable(std::string name, units::precise_measurement value);
  void SetVariable(std::string name, wpi::math::Pose2d value);
  void SetVariable(std::string name, wpi::math::Translation2d value);
  void SetVariable(std::string name, wpi::math::Polygon2d value);
  void SetVariable(std::string name, wpi::math::Rotation2d value);
  void SetVariable(std::string name, wpi::math::Transform2d value);
  void SetVariable(std::string name, wpi::math::Twist2d value);
  void SetVariable(std::string name, wpi::math::Rectangle2d value);
  void SetVariable(std::string name, wpi::math::Ellipse2d value);
  units::precise_measurement Evaluate(
      std::string_view source,
      std::optional<units::precise_unit> expectedDimension =
          std::nullopt) const;
  bool EvaluateBoolean(std::string_view source) const;
  wpi::math::Pose2d EvaluatePose(std::string_view source) const;
  wpi::math::Translation2d EvaluateTranslation(std::string_view source) const;
  wpi::math::Polygon2d EvaluatePolygon(std::string_view source) const;
  wpi::math::Rotation2d EvaluateRotation(std::string_view source) const;
  wpi::math::Transform2d EvaluateTransform(std::string_view source) const;
  wpi::math::Twist2d EvaluateTwist(std::string_view source) const;
  wpi::math::Rectangle2d EvaluateRectangle(std::string_view source) const;
  wpi::math::Ellipse2d EvaluateEllipse(std::string_view source) const;

  /// Evaluates a three-argument Pose source and reports which components are
  /// literal unit expressions. Variable-dependent components are not editable.
  /// Returns a structured error for unsupported, invalid, or non-finite poses.
  std::expected<WaypointPoseEditability, WaypointPoseEditError>
  AnalyzeWaypointPose(std::string_view source) const;

  /// Replaces the selected literal components of a three-argument Pose source.
  /// Edit values are meters for x/y and radians for heading; omitted values are
  /// unchanged. Untouched source, including variable references, is preserved.
  /// Returns rewritten source or a structured error for invalid/non-finite
  /// input or a requested component that is not editable.
  std::expected<std::string, WaypointPoseEditError> EditWaypointPose(
      std::string_view source, const WaypointPoseEdit& edit = {}) const;

  /// Evaluates geometry source and reports component IDs, SI values (meters and
  /// radians), editability, representation, and polygon insertion availability.
  /// Literal components and supported variable-plus/minus-literal offsets are
  /// editable; unsupported or computed components remain visible but locked.
  /// Returns an error message for invalid, non-finite, or non-geometry source.
  std::expected<GeometryHandles, std::string> AnalyzeGeometryHandles(
      std::string_view source) const;

  /// Applies component ID/value edits to geometry source. Values are in meters
  /// or radians; variable offsets are adjusted without replacing the variable.
  /// Untouched source and surrounding parentheses are preserved.
  /// Returns rewritten, revalidated source or an error message for invalid
  /// source, duplicate/unknown/locked components, or invalid edit values.
  std::expected<std::string, std::string> EditGeometryHandles(
      std::string_view source,
      std::span<const GeometryComponentEdit> edits) const;

  /// Inserts a literal vertex at the evaluated midpoint of a zero-based edge
  /// in an inline polygon source; the last edge closes the polygon. Preserves
  /// existing vertex expressions and returns rewritten source or an error
  /// message for unsupported geometry, an invalid index, or invalid results.
  std::expected<std::string, std::string> InsertPolygonVertex(
      std::string_view source, std::size_t edgeIndex) const;

  /// Removes the zero-based vertex from an inline polygon source, preserving
  /// other vertex expressions. Returns rewritten source or an error message
  /// for unsupported geometry, an invalid index, or fewer than three vertices.
  std::expected<std::string, std::string> RemovePolygonVertex(
      std::string_view source, std::size_t vertexIndex) const;

 private:
  bool HasGeometryVariable(std::string_view path) const;
  struct Impl;
  struct EngineCache;
  Impl& MutableImpl();
  void SetSetupVariablesImpl(std::span<const SetupVariable> ordered);
  std::shared_ptr<Impl> impl_;
  std::shared_ptr<EngineCache> engineCache_;
};

}  // namespace wpilib::expression
