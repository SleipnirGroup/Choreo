// Copyright (c) Choreo contributors

#include "wpilib-expression/expression.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <exception>
#include <functional>
#include <limits>
#include <numbers>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <wpi/units/angle.hpp>
#include <wpi/units/length.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

using wpilib::expression::Error;
using wpilib::expression::ErrorMessage;
using wpilib::expression::EvaluationContext;
using wpilib::expression::From;
using wpilib::expression::In;
using wpilib::expression::TryAs;
using wpilib::expression::VariableDefinition;
using wpilib::expression::VariableType;
using Pose = wpi::math::Pose2d;

namespace {

bool EvaluatesTo(const EvaluationContext& context, std::string_view expression,
                 double expected, std::string_view unit,
                 double tolerance = 1e-10) {
  auto parsedUnit = unit.empty() ? units::precise::one
                                 : units::unit_from_string(std::string(unit));
  auto result = context.Evaluate(expression, parsedUnit);
  auto converted =
      unit.empty() ? std::expected<double, Error>{result.value() *
                                                  result.units().multiplier()}
                   : In(result, parsedUnit);
  if (!converted) {
    std::println(stderr, "Conversion failed: {}",
                 ErrorMessage(converted.error()));
    return false;
  }
  auto value = *converted;
  if (std::abs(value - expected) <= tolerance) {
    return true;
  }
  std::println(stderr, "Expression '{}' returned {} {}; expected {} within {}",
               expression, value, unit, expected, tolerance);
  return false;
}

VariableDefinition Variable(std::string id, std::string namespacePath,
                            std::string name, std::string expression) {
  return {std::move(id), std::move(namespacePath), std::move(name),
          std::move(expression)};
}

std::vector<VariableDefinition> Definitions(const EvaluationContext& context) {
  std::vector<VariableDefinition> result;
  for (const auto& variable : context.GetVariables()) {
    result.push_back(variable.definition);
  }
  return result;
}

std::vector<wpilib::expression::SetupVariable> DependencySetupVariables() {
  return {{"total-id", "total", "base + offset"},
          {"offset-id", "offset", "pose.X()"},
          {"pose-id", "pose", "Pose(base, 0 m, 0 deg)"},
          {"base-id", "base", "2 m "}};
}

EvaluationContext MakeDependencySetupContext() {
  EvaluationContext context;
  context.SetSetupVariables(DependencySetupVariables());
  return context;
}

EvaluationContext MakeNamespaceContext() {
  EvaluationContext setup;
  setup.SetVariable("target",
                    Pose{wpi::units::meter_t{4.0}, wpi::units::meter_t{4.0},
                         wpi::math::Rotation2d{}});
  setup.SetVariables({
      Variable("origin-id", "field", "origin", "Pose(1 m, 0 m, 0 deg)"),
      Variable("distance-id", "field", "distance", "2 m"),
      Variable("length-id", "field.deep.more", "length", "2 ft"),
      Variable("goal-id", "field.deep", "goal",
               "Pose(field.deep.more.length, 0 m, 0 deg)"),
      Variable("x-id", "field.deep", "X", "field.deep.more.length * 2"),
      Variable("region-id", "field.deep", "region",
               "Rectangle(Pose(), 4 m, 2 m)"),
      Variable("legacy-id", "field.deep.legacy", "m", "3 m"),
      Variable("result-id", "", "result", "field.origin.X()"),
  });
  return setup;
}

int TestNamespaceValuesEvaluate() {
  auto setup = MakeNamespaceContext();

  if (!EvaluatesTo(setup, "field.origin.X() + field.distance", 3.0, "m") ||
      !EvaluatesTo(setup, "result", 1.0, "m") ||
      !EvaluatesTo(setup, "field.deep.goal.X()", 2.0, "ft") ||
      !EvaluatesTo(setup, "field.deep.more.length", 2.0, "ft") ||
      !EvaluatesTo(setup, "field.deep.legacy.m", 3.0, "m") ||
      !EvaluatesTo(setup, "field.deep.X", 4.0, "ft") ||
      std::abs(setup.EvaluatePose("field.origin").X().value() - 1.0) > 1e-10 ||
      !setup.EvaluateBoolean(
          "field.deep.region.Contains(Translation(1 m, 0 m))")) {
    std::println(stderr, "namespace values returned the wrong result");
    return 1;
  }
  if (!EvaluatesTo(setup, "field.origin.Translation().Norm()", 1.0, "m") ||
      !EvaluatesTo(setup, "field.origin.Translation().SquaredNorm()", 1.0,
                   "m^2") ||
      !EvaluatesTo(setup, "field.origin.Distance(Pose(4 m, 4 m, 90 deg))", 5.0,
                   "m") ||
      !EvaluatesTo(setup, "field.origin.Distance(target)", 5.0, "m") ||
      !EvaluatesTo(setup, "field.origin.Distance(Pose(1 m, 0 m, 180 deg))", 0.0,
                   "m")) {
    std::println(stderr, "pose distance or norm returned the wrong value");
    return 1;
  }
  return 0;
}

int TestNamespaceMutationsAreRejected() {
  auto setup = MakeNamespaceContext();
  for (const char* expression :
       {"field.origin = Pose()", "field.deep.more.length = 5 m",
        "field.deep.more.missing", "field.deep.more = 3 m"}) {
    bool rejected = false;
    try {
      setup.Evaluate(expression);
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected || !EvaluatesTo(setup, "field.deep.more.length", 2.0, "ft")) {
      std::println(stderr, "namespace mutation or missing member was accepted");
      return 1;
    }
  }
  return 0;
}

int TestNamespaceDefinitionsRejectInvalidPaths() {
  auto setup = MakeNamespaceContext();
  for (const char* expression : {"eval(\"1\")", "field.missing"}) {
    bool rejected = false;
    try {
      auto definitions = Definitions(setup);
      definitions.push_back(
          Variable("bad-id", "field.deep", "bad", expression));
      setup.SetVariables(std::move(definitions));
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected || !EvaluatesTo(setup, "field.origin.X()", 1.0, "m")) {
      std::println(
          stderr,
          "invalid namespace setup was accepted or changed the context");
      return 1;
    }
  }
  bool namespaceConflictRejected = false;
  try {
    setup.SetVariables({Variable("root-id", "", "field", "1 m"),
                        Variable("member-id", "field", "member", "2 m")});
  } catch (const std::invalid_argument&) {
    namespaceConflictRejected = true;
  }
  if (!namespaceConflictRejected ||
      !EvaluatesTo(setup, "field.deep.more.length", 2.0, "ft")) {
    std::println(stderr,
                 "variable/namespace collision changed existing variables");
    return 1;
  }
  bool invalidNamespaceRejected = false;
  try {
    setup.SetVariables(
        {Variable("invalid-namespace-id", "field.", "member", "1 m")});
  } catch (const std::invalid_argument&) {
    invalidNamespaceRejected = true;
  }
  if (!invalidNamespaceRejected ||
      !EvaluatesTo(setup, "field.deep.more.length", 2.0, "ft")) {
    std::println(stderr, "invalid namespace path changed existing variables");
    return 1;
  }
  return 0;
}

int TestNamespaceSnapshotsAreIsolated() {
  auto setup = MakeNamespaceContext();
  auto copy = setup;
  copy.SetVariables(
      {Variable("replacement-id", "field.deep.third.fourth.fifth.sixth",
                "replacement", "5 m")});
  if (!EvaluatesTo(copy, "field.deep.third.fourth.fifth.sixth.replacement", 5.0,
                   "m") ||
      !EvaluatesTo(setup, "field.deep.more.length", 2.0, "ft")) {
    std::println(stderr, "namespace snapshots leaked between copied contexts");
    return 1;
  }
  return 0;
}

int TestNamespaceGeometryVariableTypeIsStable() {
  auto setup = MakeNamespaceContext();
  bool geometryTypeChangeRejected = false;
  try {
    setup.SetVariable("target", wpi::math::Translation2d{});
  } catch (const std::invalid_argument&) {
    geometryTypeChangeRejected = true;
  }
  if (!geometryTypeChangeRejected ||
      std::abs(setup.EvaluatePose("target").X().value() - 4.0) > 1e-10) {
    std::println(stderr,
                 "geometry variable type changed or its cached value was lost");
    return 1;
  }
  return 0;
}

int TestVariableDefinitionsEvaluateInDependencyOrder() {
  EvaluationContext context;
  context.SetVariables({
      Variable("combined-id", "", "combined", "total + extra"),
      Variable("target-id", "", "targetX", "pose.X()"),
      Variable("total-id", "", "total", "base + offset"),
      Variable("offset-id", "", "offset", "3 ft"),
      Variable("base-id", "", "base", "2 m"),
      Variable("pose-id", "", "pose", "Pose(3 m, 4 m, 90 deg)"),
      Variable("extra-id", "", "extra", "1 m"),
  });
  if (!EvaluatesTo(context, "combined", 3.9144, "m") ||
      !EvaluatesTo(context, "targetX", 3.0, "m")) {
    std::println(stderr,
                 "variable definitions were not evaluated in dependency order");
    return 1;
  }
  return 0;
}

int TestMethodArgumentDependencies() {
  EvaluationContext context;
  context.SetVariables({
      Variable("distance-id", "", "distance", "point.Distance(other)"),
      Variable("point-id", "", "point", "Translation(0 m, 0 m)"),
      Variable("other-id", "", "other", "Translation(3 m, 4 m)"),
  });
  if (!EvaluatesTo(context, "distance", 5.0, "m")) {
    std::println(stderr, "method argument dependency was not evaluated first");
    return 1;
  }
  const auto references = context.FindReferences("other-id");
  if (std::find(references.begin(), references.end(), "distance-id") ==
      references.end()) {
    std::println(stderr,
                 "method argument dependency is missing from the graph");
    return 1;
  }
  return 0;
}

int TestMethodArgumentRename() {
  const auto renamed = wpilib::expression::RenameVariableReferences(
      "point.Distance(other)", "other", "target");
  if (renamed != "point.Distance(target)") {
    std::println(stderr, "method argument was not renamed: {}", renamed);
    return 1;
  }
  return 0;
}

int TestLiteralWaypointPoseEdits() {
  EvaluationContext context;
  const std::string source = "Pose((3 + 1) ft, 2/3 m, 90 deg)";
  const auto edited = context.EditWaypointPose(source, {2.0, 3.0, 0.25});
  if (!edited) {
    std::println(stderr, "literal pose edit failed: {}",
                 edited.error().message);
    return 1;
  }
  const auto pose = context.EvaluatePose(*edited);
  if (std::abs(pose.X().value() - 2.0) > 1e-10 ||
      std::abs(pose.Y().value() - 3.0) > 1e-10 ||
      std::abs(pose.Rotation().Radians().value() - 0.25) > 1e-10) {
    std::println(stderr, "edited pose did not preserve requested SI values: {}",
                 *edited);
    return 1;
  }
  return 0;
}

int TestVariableWaypointPoseEditIsRejected() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const auto result =
      context.EditWaypointPose("Pose(1 m, width, 0 rad)", {.y = 3.0});
  if (result ||
      result.error().code !=
          wpilib::expression::WaypointPoseEditError::Code::NotLiteral) {
    std::println(stderr, "variable-dependent component was not rejected");
    return 1;
  }
  return 0;
}

int TestWaypointPoseEditPreservesVariableComponent() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source = "Pose(1 m, width , 90 deg)";
  const auto editable = context.AnalyzeWaypointPose(source);
  if (!editable || !editable->x || editable->y || !editable->heading) {
    std::println(stderr, "pose component editability was not identified");
    return 1;
  }
  const auto result = context.EditWaypointPose(source, {.x = 3.0});
  if (!result || result->find("width ") == std::string::npos) {
    std::println(stderr, "editing x did not preserve the variable-dependent y");
    return 1;
  }
  const auto pose = context.EvaluatePose(*result);
  if (std::abs(pose.X().value() - 3.0) > 1e-10 ||
      std::abs(pose.Y().value() - 2.0) > 1e-10) {
    std::println(stderr, "editing x changed the evaluated y");
    return 1;
  }
  return 0;
}

int TestWaypointPoseEditPreservesOtherComponents() {
  EvaluationContext context;
  const std::string source = "Pose((1 + 1) ft, 3 m , 90 deg)";
  const auto edited = context.EditWaypointPose(source, {4.0});
  if (!edited || edited->find("3 m ") == std::string::npos ||
      edited->find("90 deg") == std::string::npos) {
    std::println(stderr, "partial waypoint edit changed untouched components");
    return 1;
  }
  const auto pose = context.EvaluatePose(*edited);
  if (std::abs(pose.X().value() - 4.0) > 1e-10 ||
      std::abs(pose.Y().value() - 3.0) > 1e-10 ||
      std::abs(pose.Rotation().Radians().value() - std::numbers::pi / 2.0) >
          1e-10) {
    std::println(stderr,
                 "partial waypoint edit changed an untouched pose value");
    return 1;
  }
  return 0;
}

int TestInvalidWaypointPoseEditIsRejected() {
  EvaluationContext context;
  const auto invalid = context.EditWaypointPose("Pose(1 m, 2 m,");
  const auto nonfinite = context.EditWaypointPose(
      "Pose(1 m, 2 m, 0 rad)", {std::numeric_limits<double>::infinity()});
  if (invalid || nonfinite ||
      nonfinite.error().code !=
          wpilib::expression::WaypointPoseEditError::Code::NonFinite) {
    std::println(stderr, "invalid or non-finite waypoint edit was accepted");
    return 1;
  }
  return 0;
}

const wpilib::expression::GeometryComponent* GeometryComponentById(
    const wpilib::expression::GeometryHandles& handles, std::string_view id) {
  const auto found =
      std::find_if(handles.components.begin(), handles.components.end(),
                   [&](const auto& component) { return component.id == id; });
  return found == handles.components.end() ? nullptr : &*found;
}

bool GeometryComponentIsEditable(
    const wpilib::expression::GeometryHandles& handles, std::string_view id,
    bool expected) {
  const auto* component = GeometryComponentById(handles, id);
  return component && component->editable == expected;
}

int TestRectangleGeometryEditPreservesVariable() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source = "Rectangle(Pose(1 m, width , 90 deg), 4 m, 2 m)";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles || !GeometryComponentIsEditable(*handles, "center.x", true) ||
      !GeometryComponentIsEditable(*handles, "center.y", false) ||
      !GeometryComponentIsEditable(*handles, "size.x", true)) {
    std::println(stderr, "rectangle component editability is incorrect");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"size.x", 6.0},
      wpilib::expression::GeometryComponentEdit{"center.x", 3.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited || edited->find("width ") == std::string::npos ||
      edited->find("90 deg") == std::string::npos) {
    std::println(stderr, "rectangle edit changed untouched source");
    return 1;
  }
  const auto rectangle = context.EvaluateRectangle(*edited);
  if (rectangle.XWidth().value() != 6.0 ||
      rectangle.Center().X().value() != 3.0 ||
      rectangle.Center().Y().value() != 2.0) {
    std::println(stderr, "rectangle edit produced incorrect geometry");
    return 1;
  }
  return 0;
}

int TestGeometryVariableOffset(std::string_view expression,
                               double variableDirection) {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source =
      "Translation(" + std::string(expression) + ", 0 m)";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles || !GeometryComponentIsEditable(*handles, "x", true)) {
    std::println(stderr, "offset '{}' was not editable", expression);
    return 1;
  }
  const std::array edits{wpilib::expression::GeometryComponentEdit{"x", 4.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited || edited->find("width") == std::string::npos ||
      std::abs(context.EvaluateTranslation(*edited).X().value() - 4.0) >
          1e-10) {
    std::println(stderr, "offset '{}' did not reach the requested value",
                 expression);
    return 1;
  }
  context.SetVariable("width", From(3.0, units::precise::m));
  if (std::abs(context.EvaluateTranslation(*edited).X().value() -
               (4.0 + variableDirection)) > 1e-10) {
    std::println(stderr, "offset '{}' did not preserve the variable",
                 expression);
    return 1;
  }
  return 0;
}

int TestVariablePlusLiteralOffset() {
  return TestGeometryVariableOffset("width + 1 m", 1.0);
}

int TestLiteralPlusVariableOffset() {
  return TestGeometryVariableOffset("1 m + width", 1.0);
}

int TestVariableMinusLiteralOffset() {
  return TestGeometryVariableOffset("width - 1 m", 1.0);
}

int TestLiteralMinusVariableOffset() {
  return TestGeometryVariableOffset("1 m - width", -1.0);
}

int TestGeometryEditsAvoidAddedParentheses() {
  EvaluationContext context;
  const std::string source = "Translation(1 m, 2 m )";
  const std::array first{wpilib::expression::GeometryComponentEdit{"x", -3.0}};
  const auto edited = context.EditGeometryHandles(source, first);
  if (!edited || *edited != "Translation(-3 m, 2 m )") {
    std::println(stderr,
                 "literal edit added parentheses or changed untouched source");
    return 1;
  }
  const std::array second{wpilib::expression::GeometryComponentEdit{"x", 4.0}};
  const auto repeated = context.EditGeometryHandles(*edited, second);
  if (!repeated || *repeated != "Translation(4 m, 2 m )" ||
      context.EvaluateTranslation(*repeated).X().value() != 4.0) {
    std::println(stderr,
                 "repeated literal edit did not preserve the expression: {}",
                 repeated ? *repeated : repeated.error());
    return 1;
  }
  return 0;
}

int TestGeometryEditsPreserveExistingParentheses() {
  EvaluationContext context;
  const std::string source = "Translation(( (1 m + 2 m)), 2 m)";
  const std::array edits{wpilib::expression::GeometryComponentEdit{"x", -3.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited || *edited != "Translation(( (-3 m)), 2 m)" ||
      context.EvaluateTranslation(*edited).X().value() != -3.0) {
    std::println(stderr, "geometry edit changed existing parentheses");
    return 1;
  }
  return 0;
}

int TestGeometryNegativeOffsetsAvoidAddedParentheses() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  struct Case {
    std::string_view source;
    double target;
    std::string_view expected;
    std::string_view repeated;
  };
  constexpr std::array cases{
      Case{"Translation(width+1 m, 0 m)", 1.0, "Translation(width-1 m, 0 m)",
           "Translation(width-0 m, 0 m)"},
      Case{"Translation(1 m+width, 0 m)", 1.0, "Translation(-1 m+width, 0 m)",
           "Translation(0 m+width, 0 m)"},
      Case{"Translation(width-1 m, 0 m)", 3.0, "Translation(width+1 m, 0 m)",
           "Translation(width+2 m, 0 m)"},
      Case{"Translation(1 m-width, 0 m)", -3.0, "Translation(-1 m-width, 0 m)",
           "Translation(0 m-width, 0 m)"},
      Case{"Translation(width-( -1 m), 0 m)", 3.0,
           "Translation(width+( 1 m), 0 m)", "Translation(width+( 2 m), 0 m)"},
      Case{"Translation(width  -  1 m, 0 m)", 3.0,
           "Translation(width  +  1 m, 0 m)",
           "Translation(width  +  2 m, 0 m)"},
  };
  for (const auto& test : cases) {
    const std::array edits{
        wpilib::expression::GeometryComponentEdit{"x", test.target}};
    const auto edited = context.EditGeometryHandles(test.source, edits);
    if (!edited || *edited != test.expected ||
        context.EvaluateTranslation(*edited).X().value() != test.target) {
      std::println(stderr, "negative offset edit failed for '{}': {}",
                   test.source, edited ? *edited : edited.error());
      return 1;
    }
    const auto handles = context.AnalyzeGeometryHandles(*edited);
    if (!handles || !GeometryComponentIsEditable(*handles, "x", true)) {
      std::println(stderr, "negative offset became locked for '{}'",
                   test.source);
      return 1;
    }
    const std::array again{
        wpilib::expression::GeometryComponentEdit{"x", test.target + 1}};
    const auto repeated = context.EditGeometryHandles(*edited, again);
    if (!repeated || *repeated != test.repeated ||
        context.EvaluateTranslation(*repeated).X().value() != test.target + 1) {
      std::println(stderr, "repeated offset edit failed for '{}': {}",
                   test.source, repeated ? *repeated : repeated.error());
      return 1;
    }
  }
  return 0;
}

int TestGeometryOffsetChangesOperatorAcrossZero() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source = "Translation(width + 1 m, 0 m)";
  const std::array first{wpilib::expression::GeometryComponentEdit{"x", 1.0}};
  const auto negative = context.EditGeometryHandles(source, first);
  if (!negative || *negative != "Translation(width - 1 m, 0 m)") {
    std::println(stderr, "negative offset did not use subtraction");
    return 1;
  }
  const std::array second{wpilib::expression::GeometryComponentEdit{"x", 4.0}};
  const auto positive = context.EditGeometryHandles(*negative, second);
  if (!positive || *positive != "Translation(width + 2 m, 0 m)" ||
      context.EvaluateTranslation(*positive).X().value() != 4.0) {
    std::println(stderr, "positive offset did not restore addition");
    return 1;
  }
  return 0;
}

int TestGeometryOffsetsUseUnitsAndNamespaces() {
  EvaluationContext context;
  context.SetVariables({Variable("width-id", "field", "width", "2 m"),
                        Variable("angle-id", "", "angle", "30 deg")});
  const std::string source =
      "Pose((field.width  + 50 cm), 1 m, (angle - 10 deg))";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles || !GeometryComponentIsEditable(*handles, "x", true) ||
      !GeometryComponentIsEditable(*handles, "heading", true)) {
    std::println(stderr, "namespaced and angular offsets must be editable");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"x", 3.5},
      wpilib::expression::GeometryComponentEdit{"heading", 0.5}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited || edited->find("field.width ") == std::string::npos ||
      edited->find("angle -") == std::string::npos) {
    std::println(stderr, "offset edit did not preserve variable references");
    return 1;
  }
  const auto pose = context.EvaluatePose(*edited);
  if (std::abs(pose.X().value() - 3.5) > 1e-10 ||
      std::abs(pose.Rotation().Radians().value() - 0.5) > 1e-10) {
    std::println(stderr, "offset edit did not convert units correctly");
    return 1;
  }
  return 0;
}

int TestAmbiguousGeometryOffsetsStayLocked() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  context.SetVariable("other", From(1.0, units::precise::m));
  for (const std::string_view expression :
       {"width + other", "width * 2", "width + 1 m + 2 m",
        "width + (other + 1 m)"}) {
    const auto source = "Translation(" + std::string(expression) + ", 0 m)";
    const auto handles = context.AnalyzeGeometryHandles(source);
    const std::array edits{wpilib::expression::GeometryComponentEdit{"x", 4.0}};
    if (!handles || !GeometryComponentIsEditable(*handles, "x", false) ||
        context.EditGeometryHandles(source, edits)) {
      std::println(stderr, "ambiguous offset '{}' must remain locked",
                   expression);
      return 1;
    }
  }
  return 0;
}

int TestRegularPolygonInscribedCircle() {
  EvaluationContext context;
  const auto polygon =
      context.EvaluatePolygon("Inscribed(Pose(1 m, 2 m, 90 deg), 2 m, 4)");
  const auto midpoint = (polygon.At(0) + polygon.At(1)) / 2;
  const wpi::math::Translation2d center{wpi::units::meter_t{1},
                                        wpi::units::meter_t{2}};
  if (polygon.Size() != 4 ||
      std::abs(midpoint.Distance(center).value() - 2) > 1e-10 ||
      std::abs(polygon.At(0).X().value() + 1) > 1e-10 ||
      std::abs(polygon.At(0).Y().value() - 4) > 1e-10) {
    std::println(stderr,
                 "inscribed-circle polygon did not preserve its inradius and "
                 "center pose");
    return 1;
  }
  return 0;
}

int TestRegularPolygonCircumscribedCircle() {
  EvaluationContext context;
  const std::string source = "Circumscribed(Pose(1 m, 2 m, 90 deg), 2 m, 3)";
  const auto analysis = context.Analyze(source);
  const auto polygon = context.EvaluatePolygon(source);
  const wpi::math::Translation2d center{wpi::units::meter_t{1},
                                        wpi::units::meter_t{2}};
  if (analysis.type != VariableType::Polygon || polygon.Size() != 3 ||
      std::abs(polygon.At(0).X().value() - 1) > 1e-10 ||
      std::abs(polygon.At(0).Y().value() - 4) > 1e-10) {
    std::println(stderr,
                 "circumscribed-circle constructor did not return the expected "
                 "Polygon");
    return 1;
  }
  for (std::size_t i = 0; i < polygon.Size(); ++i) {
    if (std::abs(polygon.At(i).Distance(center).value() - 2) > 1e-10) {
      std::println(
          stderr,
          "regular polygon vertex does not lie on its circumscribed circle");
      return 1;
    }
  }
  return 0;
}

int TestRegularPolygonGeometryEdits() {
  EvaluationContext context;
  context.SetVariable("baseRadius", From(1, units::precise::m));
  for (const auto function : {"Inscribed", "Circumscribed"}) {
    const auto source =
        std::string{function} + "(Pose(1 m, 2 m, 0 rad), baseRadius + 1 m, 6 )";
    const auto handles = context.AnalyzeGeometryHandles(source);
    if (!handles || handles->type != VariableType::Polygon ||
        handles->canInsertVertex || handles->components.size() != 5 ||
        !GeometryComponentIsEditable(*handles, "radius", true) ||
        !GeometryComponentIsEditable(*handles, "center.heading", true)) {
      std::println(stderr, "regular polygon did not expose parameter handles");
      return 1;
    }
    const std::array edits{
        wpilib::expression::GeometryComponentEdit{"radius", 3},
        wpilib::expression::GeometryComponentEdit{"center.x", 4},
        wpilib::expression::GeometryComponentEdit{"center.heading",
                                                  std::numbers::pi / 2},
        wpilib::expression::GeometryComponentEdit{"vertexCount", 4}};
    const auto edited = context.EditGeometryHandles(source, edits);
    if (!edited || edited->find(function) == std::string::npos ||
        edited->find("baseRadius + 2 m") == std::string::npos ||
        edited->find("4 ") == std::string::npos ||
        context.EvaluatePolygon(*edited).Size() != 4) {
      std::println(stderr,
                   "regular polygon edit did not preserve its constructor and "
                   "dependencies");
      return 1;
    }
  }
  return 0;
}

int TestRegularPolygonMaximumVertexCount() {
  EvaluationContext context;
  constexpr std::size_t maximumVertices = 4096;
  for (const auto function : {"Inscribed", "Circumscribed"}) {
    const auto polygon =
        context.EvaluatePolygon(std::string{function} + "(Pose(), 1 m, " +
                                std::to_string(maximumVertices) + ")");
    if (polygon.Size() != maximumVertices) {
      std::println(stderr, "regular polygon rejected its maximum vertex count");
      return 1;
    }
  }
  return 0;
}

int TestRegularPolygonRejectsInvalidParameters() {
  EvaluationContext context;
  for (const auto arguments :
       {"0 m, 3", "-1 m, 3", "1 m, 2", "1 m, 3.5", "1 m, 4097", "1 m, 3 m",
        "1 s, 3", "1e308 m, 3"}) {
    const auto source = "Inscribed(Pose(), " + std::string{arguments} + ")";
    if (context.Analyze(source).value) {
      std::println(stderr,
                   "invalid regular polygon parameters were accepted: {}",
                   arguments);
      return 1;
    }
  }
  const std::string source = "Circumscribed(Pose(), 1 m, 3)";
  for (const auto edit :
       {wpilib::expression::GeometryComponentEdit{"radius", 0},
        wpilib::expression::GeometryComponentEdit{"vertexCount", 3.5}}) {
    const std::array edits{edit};
    if (context.EditGeometryHandles(source, edits)) {
      std::println(stderr, "invalid regular polygon handle edit was accepted");
      return 1;
    }
  }
  return 0;
}

int TestCircleRadiusGeometryEdit() {
  EvaluationContext context;
  const std::string source = "Ellipse(Translation(1 m, 2 m), 3 m)";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles || !GeometryComponentIsEditable(*handles, "radius", true)) {
    std::println(stderr, "circle radius was not exposed");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"radius", 4.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited) {
    std::println(stderr, "circle radius edit failed: {}", edited.error());
    return 1;
  }
  const auto ellipse = context.EvaluateEllipse(*edited);
  if (ellipse.XSemiAxis().value() != 4.0 ||
      ellipse.YSemiAxis().value() != 4.0) {
    std::println(stderr, "circle radius edit did not preserve circularity");
    return 1;
  }
  return 0;
}

int TestLockedCircleRetainsRepresentation() {
  EvaluationContext context;
  context.SetVariable("width",
                      units::precise_measurement{2.0, units::precise::m});
  const auto handles =
      context.AnalyzeGeometryHandles("Ellipse(Translation(1 m, 2 m), width)");
  if (!handles ||
      handles->representation !=
          wpilib::expression::GeometryRepresentation::Circle ||
      !GeometryComponentIsEditable(*handles, "radius", false) ||
      GeometryComponentById(*handles, "size.x")) {
    std::println(
        stderr, "a locked circle radius must retain its circle representation");
    return 1;
  }
  return 0;
}

int TestRectangleCornerGeometryEdit() {
  EvaluationContext context;
  const std::string source =
      "Rectangle(Translation(1 m, 2 m), Translation(5 m, 4 m))";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles || !GeometryComponentIsEditable(*handles, "corner.0.x", true) ||
      !GeometryComponentIsEditable(*handles, "size.x", false)) {
    std::println(stderr, "corner rectangle handles are incorrect");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"corner.0.x", 3.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited || edited->find("Translation(5 m, 4 m)") == std::string::npos ||
      context.EvaluateRectangle(*edited).XWidth().value() != 2.0) {
    std::println(stderr,
                 "rectangle corner edit did not preserve the other corner");
    return 1;
  }
  return 0;
}

int TestPolygonGeometryEditPreservesOtherVertices() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source =
      "[Translation(0 m, 0 m), Translation(width, 1 m ), "
      "Translation(0 m, 2 m)]";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles || !GeometryComponentIsEditable(*handles, "vertex.1.x", false) ||
      !GeometryComponentIsEditable(*handles, "vertex.1.y", true)) {
    std::println(stderr, "polygon component editability is incorrect");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"vertex.1.y", 3.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited || edited->find("Translation(0 m, 0 m)") == std::string::npos ||
      edited->find("width") == std::string::npos ||
      context.EvaluatePolygon(*edited).At(1).Y().value() != 3.0) {
    std::println(stderr, "polygon edit failed to preserve other vertices");
    return 1;
  }
  return 0;
}

int TestPolygonBatchMixedEditsPreserveSource() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source =
      "[Translation(width  +  1 m, 0 m), "
      "Translation(1 m-width, width-( 1 m)), "
      "Translation(width, 2 m )]";
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"vertex.1.y", 3.0},
      wpilib::expression::GeometryComponentEdit{"vertex.0.y", -123.5},
      wpilib::expression::GeometryComponentEdit{"vertex.1.x", -3.0},
      wpilib::expression::GeometryComponentEdit{"vertex.0.x", 1.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  const std::string expected =
      "[Translation(width  -  1 m, -123.5 m), "
      "Translation(-1 m-width, width+( 1 m)), "
      "Translation(width, 2 m )]";
  if (!edited || *edited != expected) {
    std::println(stderr, "mixed polygon batch did not preserve source: {}",
                 edited ? *edited : edited.error());
    return 1;
  }
  const auto polygon = context.EvaluatePolygon(*edited);
  if (polygon.At(0).X().value() != 1.0 || polygon.At(0).Y().value() != -123.5 ||
      polygon.At(1).X().value() != -3.0 || polygon.At(1).Y().value() != 3.0) {
    std::println(stderr, "mixed polygon batch produced incorrect coordinates");
    return 1;
  }
  return 0;
}

int TestPolygonBatchOffsetsRetainVariableDependencies() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source =
      "[Translation(width+1 m, 1 m-width), "
      "Translation(width-1 m, 0 m), Translation(0 m, 2 m)]";
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"vertex.1.x", 3.0},
      wpilib::expression::GeometryComponentEdit{"vertex.0.y", -3.0},
      wpilib::expression::GeometryComponentEdit{"vertex.0.x", 1.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited) {
    std::println(stderr, "polygon offset batch failed: {}", edited.error());
    return 1;
  }
  context.SetVariable("width", From(3.0, units::precise::m));
  const auto polygon = context.EvaluatePolygon(*edited);
  if (polygon.At(0).X().value() != 2.0 || polygon.At(0).Y().value() != -4.0 ||
      polygon.At(1).X().value() != 4.0) {
    std::println(stderr, "polygon batch lost an offset variable dependency");
    return 1;
  }
  return 0;
}

int TestPolygonBatchRejectsLockedComponent() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source =
      "[Translation(0 m, 0 m), Translation(width, 1 m), "
      "Translation(0 m, 2 m)]";
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"vertex.0.x", 4.0},
      wpilib::expression::GeometryComponentEdit{"vertex.1.x", 5.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (edited) {
    std::println(stderr, "polygon batch accepted a locked component");
    return 1;
  }
  return 0;
}

int TestInsertPolygonVertexOnFirstEdge() {
  EvaluationContext context;
  context.SetVariable("width", From(4.0, units::precise::m));
  const std::string source =
      "([Translation(0 m, 0 m) , Translation(width, 2 m), "
      "Translation(0 m, 4 m)])";
  const auto handles = context.AnalyzeGeometryHandles(source);
  const auto edited = context.InsertPolygonVertex(source, 0);
  if (!handles || !handles->canInsertVertex || !edited ||
      edited->find("Translation(width, 2 m)") == std::string::npos) {
    std::println(stderr, "insertion failed to preserve polygon source");
    return 1;
  }
  const auto polygon = context.EvaluatePolygon(*edited);
  if (polygon.Size() != 4 || polygon.At(1).X().value() != 2.0 ||
      polygon.At(1).Y().value() != 1.0 || polygon.At(2).X().value() != 4.0) {
    std::println(stderr, "first edge insertion produced incorrect vertices");
    return 1;
  }
  const auto updated = context.AnalyzeGeometryHandles(*edited);
  if (!updated || !GeometryComponentIsEditable(*updated, "vertex.1.x", true) ||
      !GeometryComponentIsEditable(*updated, "vertex.1.y", true)) {
    std::println(stderr, "inserted vertex must be editable");
    return 1;
  }
  return 0;
}

int TestInsertPolygonVertexOnClosingEdge() {
  EvaluationContext context;
  const std::string source =
      "[Translation(0 m, 0 m), Translation(4 m, 0 m), "
      "Translation(2 m, 4 m) ]";
  const auto edited = context.InsertPolygonVertex(source, 2);
  if (!edited) {
    std::println(stderr, "closing edge insertion failed");
    return 1;
  }
  const auto polygon = context.EvaluatePolygon(*edited);
  if (polygon.Size() != 4 || polygon.At(3).X().value() != 1.0 ||
      polygon.At(3).Y().value() != 2.0) {
    std::println(stderr, "closing edge insertion produced incorrect midpoint");
    return 1;
  }
  return 0;
}

int TestInvalidPolygonVertexInsertion() {
  EvaluationContext context;
  const std::string source =
      "[Translation(0 m, 0 m), Translation(4 m, 0 m), Translation(0 m, 4 m)]";
  context.SetVariable("polygon", context.EvaluatePolygon(source));
  const auto reference = context.AnalyzeGeometryHandles("polygon");
  if (!reference || reference->canInsertVertex ||
      context.InsertPolygonVertex("polygon", 0) ||
      context.InsertPolygonVertex(source, 3) ||
      context.InsertPolygonVertex("Translation(1 m, 2 m)", 0)) {
    std::println(stderr, "invalid polygon insertion was accepted");
    return 1;
  }
  return 0;
}

int TestRemovePolygonVertexPreservesRemainingSource() {
  EvaluationContext context;
  context.SetVariable("width", From(4.0, units::precise::m));
  const std::string source =
      "([Translation(0 m, 0 m), "
      "Translation(width, 0 m), "
      "Translation(4 m, 4 m), Translation(0 m, 4 m)])";
  for (const std::size_t index :
       {std::size_t{0}, std::size_t{1}, std::size_t{3}}) {
    const auto edited = context.RemovePolygonVertex(source, index);
    if (!edited) {
      std::println(stderr, "removing vertex {} failed: {}", index,
                   edited.error());
      return 1;
    }
    const auto polygon = context.EvaluatePolygon(*edited);
    if (polygon.Size() != 3 ||
        (index != 1 &&
         edited->find("Translation(width, 0 m)") == std::string::npos)) {
      std::println(stderr, "removing vertex {} changed the remaining vertices",
                   index);
      return 1;
    }
    const auto original = context.EvaluatePolygon(source);
    for (std::size_t i = 0; i < polygon.Size(); ++i) {
      if (polygon.At(i) != original.At(i < index ? i : i + 1)) {
        std::println(stderr, "removing vertex {} changed vertex {}", index, i);
        return 1;
      }
    }
  }
  return 0;
}

int TestInvalidPolygonVertexRemoval() {
  EvaluationContext context;
  const std::string triangle =
      "[Translation(0 m, 0 m), Translation(4 m, 0 m), Translation(0 m, 4 m)]";
  const std::string quadrilateral =
      "[Translation(0 m, 0 m), Translation(4 m, 0 m), "
      "Translation(4 m, 4 m), Translation(0 m, 4 m)]";
  context.SetVariable("polygon", context.EvaluatePolygon(quadrilateral));
  if (context.RemovePolygonVertex(triangle, 0) ||
      context.RemovePolygonVertex(quadrilateral, 4) ||
      context.RemovePolygonVertex("polygon", 0) ||
      context.RemovePolygonVertex("Translation(1 m, 2 m)", 0)) {
    std::println(stderr, "invalid polygon vertex removal was accepted");
    return 1;
  }
  return 0;
}

int TestPolarTranslationGeometryIsLocked() {
  EvaluationContext context;
  for (const auto source :
       {"Translation(2 m, Rotation(90 deg))", "Translation(2 m, 90 deg)"}) {
    const auto handles = context.AnalyzeGeometryHandles(source);
    if (!handles || !GeometryComponentIsEditable(*handles, "x", false) ||
        !GeometryComponentIsEditable(*handles, "y", false)) {
      std::println(stderr, "polar translation was treated as Cartesian");
      return 1;
    }
  }
  if (!EvaluatesTo(context, "Translation(2 m, 90 deg).Y()", 2.0, "m")) {
    std::println(stderr, "flat polar translation returned the wrong value");
    return 1;
  }
  return 0;
}

int TestFlatRectangleConstructorsAndEditing() {
  EvaluationContext context;
  const std::string source = "Rectangle(1 m, 2 m, 90 deg, 4 m, 2 m)";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles || !GeometryComponentIsEditable(*handles, "center.x", true) ||
      !GeometryComponentIsEditable(*handles, "center.y", true) ||
      !GeometryComponentIsEditable(*handles, "center.heading", true) ||
      !GeometryComponentIsEditable(*handles, "size.x", true) ||
      !GeometryComponentIsEditable(*handles, "size.y", true)) {
    std::println(stderr, "flat rectangle did not expose its scalar components");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"center.x", 3.0},
      wpilib::expression::GeometryComponentEdit{"center.heading", 0.5},
      wpilib::expression::GeometryComponentEdit{"size.x", 6.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited) {
    std::println(stderr, "flat rectangle edit failed: {}", edited.error());
    return 1;
  }
  const auto rectangle = context.EvaluateRectangle(*edited);
  if (rectangle.Center().X().value() != 3.0 ||
      rectangle.XWidth().value() != 6.0 ||
      std::abs(rectangle.Rotation().Radians().value() - 0.5) > 1e-10) {
    std::println(stderr, "flat rectangle edits changed the wrong components");
    return 1;
  }
  if (!EvaluatesTo(context, "Rectangle(1 m, 2 m, 4 m, 2 m).XWidth()", 4.0,
                   "m")) {
    std::println(stderr, "axis-aligned flat rectangle constructor failed");
    return 1;
  }
  return 0;
}

int TestFlatEllipseConstructorsAndEditing() {
  EvaluationContext context;
  const auto circle = context.AnalyzeGeometryHandles("Ellipse(1 m, 2 m, 3 m)");
  if (!circle ||
      circle->representation !=
          wpilib::expression::GeometryRepresentation::Circle ||
      !GeometryComponentIsEditable(*circle, "center.x", true) ||
      !GeometryComponentIsEditable(*circle, "radius", true)) {
    std::println(stderr, "flat circle did not expose a radius handle");
    return 1;
  }
  const auto circleEdit = context.EditGeometryHandles(
      "Ellipse(1 m, 2 m, 3 m)",
      std::array{wpilib::expression::GeometryComponentEdit{"radius", 4.0}});
  if (!circleEdit ||
      context.EvaluateEllipse(*circleEdit).YSemiAxis().value() != 4.0) {
    std::println(stderr, "flat circle radius edit failed");
    return 1;
  }

  const std::string source = "Ellipse(1 m, 2 m, 90 deg, 3 m, 2 m)";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles ||
      !GeometryComponentIsEditable(*handles, "center.heading", true) ||
      !GeometryComponentIsEditable(*handles, "size.x", true) ||
      !GeometryComponentIsEditable(*handles, "size.y", true)) {
    std::println(stderr, "flat ellipse did not expose its scalar components");
    return 1;
  }
  const auto edited = context.EditGeometryHandles(
      source, std::array{wpilib::expression::GeometryComponentEdit{
                  "center.heading", 0.5}});
  if (!edited ||
      std::abs(context.EvaluateEllipse(*edited).Rotation().Radians().value() -
               0.5) > 1e-10) {
    std::println(stderr, "flat ellipse heading edit failed");
    return 1;
  }
  if (!EvaluatesTo(context, "Ellipse(1 m, 2 m, 4 m, 2 m).XSemiAxis()", 4.0,
                   "m")) {
    std::println(stderr, "axis-aligned flat ellipse constructor failed");
    return 1;
  }
  return 0;
}

int TestFlatRegularPolygonConstructorAndEditing() {
  EvaluationContext context;
  for (const auto function : {"Inscribed", "Circumscribed"}) {
    const auto source = std::string{function} + "(1 m, 2 m, 90 deg, 2 m, 4)";
    const auto handles = context.AnalyzeGeometryHandles(source);
    if (!handles || handles->type != VariableType::Polygon ||
        !GeometryComponentIsEditable(*handles, "center.x", true) ||
        !GeometryComponentIsEditable(*handles, "center.heading", true) ||
        !GeometryComponentIsEditable(*handles, "radius", true) ||
        !GeometryComponentIsEditable(*handles, "vertexCount", true)) {
      std::println(stderr,
                   "flat regular polygon did not expose parameter handles");
      return 1;
    }
    const auto edited = context.EditGeometryHandles(
        source,
        std::array{
            wpilib::expression::GeometryComponentEdit{"center.x", 3.0},
            wpilib::expression::GeometryComponentEdit{"center.heading", 0.5},
            wpilib::expression::GeometryComponentEdit{"radius", 4.0},
            wpilib::expression::GeometryComponentEdit{"vertexCount", 5.0}});
    if (!edited) {
      std::println(stderr, "flat regular polygon component edits failed");
      return 1;
    }
    const auto polygon = context.EvaluatePolygon(*edited);
    double centerX = 0.0;
    double centerY = 0.0;
    for (std::size_t index = 0; index < polygon.Size(); ++index) {
      centerX += polygon.At(index).X().value() / polygon.Size();
      centerY += polygon.At(index).Y().value() / polygon.Size();
    }
    if (polygon.Size() != 5 || std::abs(centerX - 3.0) > 1e-10 ||
        std::abs(centerY - 2.0) > 1e-10) {
      std::println(stderr, "flat regular polygon edit changed its center");
      return 1;
    }
  }
  return 0;
}

bool PlanarConstructorsMatch(std::string_view arguments, double x, double y,
                             double heading) {
  EvaluationContext context;
  for (const auto constructor : {"Pose", "Transform"}) {
    const auto source = std::string{constructor} + std::string{arguments};
    if (!EvaluatesTo(context, source + ".X()", x, "m") ||
        !EvaluatesTo(context, source + ".Y()", y, "m") ||
        !EvaluatesTo(context, source + ".Rotation().Radians()", heading,
                     "rad")) {
      return false;
    }
  }
  return true;
}

int TestPlanarAngleOnlyConstructors() {
  return !PlanarConstructorsMatch("(90 deg)", 0, 0, std::numbers::pi / 2);
}

int TestPlanarRotationOnlyConstructors() {
  return !PlanarConstructorsMatch("(Rotation(-90 deg))", 0, 0,
                                  -std::numbers::pi / 2);
}

int TestPlanarLengthPairConstructors() {
  return !PlanarConstructorsMatch("(-50 cm, 2 m)", -0.5, 2, 0);
}

int TestPlanarTranslationOnlyConstructors() {
  return !PlanarConstructorsMatch("(Translation(-50 cm, 2 m))", -0.5, 2, 0);
}

int TestPlanarTranslationAngleConstructors() {
  return !PlanarConstructorsMatch("(Translation(-50 cm, 2 m), 90 deg)", -0.5, 2,
                                  std::numbers::pi / 2);
}

int TestPlanarExplicitRotationConstructors() {
  const auto heading = std::numbers::pi / 2;
  return !PlanarConstructorsMatch("(1 m, 2 m, Rotation(90 deg))", 1, 2,
                                  heading) ||
         !PlanarConstructorsMatch("(Translation(1 m, 2 m), Rotation(90 deg))",
                                  1, 2, heading);
}

int TestPlanarConstructorsRejectInvalidDimensions() {
  EvaluationContext context;
  for (const auto constructor : {"Pose", "Transform"}) {
    for (const auto arguments :
         {"(1 m)", "(1)", "(1 m, 2 s)", "(1 rad, 2 m)", "(Translation(), 1 m)",
          "(1e308 rad * 10)", "(1 m, 1e308 m * 10)"}) {
      const auto source = std::string{constructor} + arguments;
      if (context.Analyze(source).value) {
        std::println(stderr, "invalid constructor arguments were accepted: {}",
                     source);
        return 1;
      }
    }
  }
  return 0;
}

int TestPlanarShorthandConstructorMetadata() {
  EvaluationContext context;
  const auto metadata = context.GetExpressionMetadata();
  for (const auto constructor : {"Pose", "Transform"}) {
    for (const auto& parameters : {std::vector<std::string>{"Angle"},
                                   {"Rotation"},
                                   {"Translation"},
                                   {"Length", "Length"},
                                   {"Translation", "Angle"},
                                   {"Length", "Length", "Rotation"}}) {
      const auto match =
          std::find_if(metadata.functions.begin(), metadata.functions.end(),
                       [&](const auto& signature) {
                         return signature.name == constructor &&
                                signature.returnType == constructor &&
                                signature.parameterTypes == parameters;
                       });
      if (match == metadata.functions.end()) {
        std::println(stderr, "{} metadata is missing a constructor overload",
                     constructor);
        return 1;
      }
    }
  }
  return 0;
}

int TestGeometryConstructorParameterNames() {
  EvaluationContext context;
  const auto metadata = context.GetExpressionMetadata();
  const auto hasSignature = [&](std::string_view name,
                                std::vector<std::string> types,
                                std::vector<std::string> names) {
    return std::any_of(metadata.functions.begin(), metadata.functions.end(),
                       [&](const auto& signature) {
                         return signature.name == name &&
                                signature.parameterTypes == types &&
                                signature.parameterNames == names;
                       });
  };
  if (!hasSignature("Translation", {"Length", "Angle"}, {"radius", "angle"}) ||
      !hasSignature("Rectangle", {"Length", "Length", "Length", "Length"},
                    {"x", "y", "width", "height"}) ||
      !hasSignature("Rectangle",
                    {"Length", "Length", "Angle", "Length", "Length"},
                    {"x", "y", "heading", "width", "height"}) ||
      !hasSignature("Ellipse", {"Length", "Length", "Length"},
                    {"x", "y", "radius"}) ||
      !hasSignature("Ellipse",
                    {"Length", "Length", "Angle", "Length", "Length"},
                    {"x", "y", "heading", "xSemiAxis", "ySemiAxis"}) ||
      !hasSignature("Inscribed",
                    {"Length", "Length", "Angle", "Length", "Quantity"},
                    {"x", "y", "heading", "radius", "vertexCount"})) {
    std::println(stderr, "geometry constructor parameter names are incomplete");
    return 1;
  }
  return 0;
}

int TestPlanarShorthandGeometryEdits() {
  EvaluationContext context;
  for (const auto constructor : {"Pose", "Transform"}) {
    for (const auto arguments : {"(90 deg)", "(Rotation(90 deg))"}) {
      const auto source = std::string{constructor} + arguments;
      const auto handles = context.AnalyzeGeometryHandles(source);
      if (!handles || !GeometryComponentIsEditable(*handles, "x", false) ||
          !GeometryComponentIsEditable(*handles, "y", false) ||
          !GeometryComponentIsEditable(*handles, "heading", true)) {
        std::println(stderr, "{} has incorrect heading-only handles", source);
        return 1;
      }
      const std::array edits{
          wpilib::expression::GeometryComponentEdit{"heading", 0.5}};
      const auto edited = context.EditGeometryHandles(source, edits);
      if (!edited || !EvaluatesTo(context, *edited + ".Rotation().Radians()",
                                  0.5, "rad")) {
        std::println(stderr, "heading-only edit did not preserve {}: {}",
                     source, edited ? *edited : edited.error());
        return 1;
      }
    }
  }
  return 0;
}

int TestPlanarTranslationShorthandGeometryEdits() {
  EvaluationContext context;
  for (const auto constructor : {"Pose", "Transform"}) {
    for (const auto arguments : {"(1 m, 2 m)", "(Translation(1 m, 2 m))"}) {
      const auto source = std::string{constructor} + arguments;
      const auto handles = context.AnalyzeGeometryHandles(source);
      if (!handles || !GeometryComponentIsEditable(*handles, "x", true) ||
          !GeometryComponentIsEditable(*handles, "y", true) ||
          !GeometryComponentIsEditable(*handles, "heading", false)) {
        std::println(stderr, "{} has incorrect translation-only handles",
                     source);
        return 1;
      }
      const std::array edits{wpilib::expression::GeometryComponentEdit{"x", 3}};
      const auto edited = context.EditGeometryHandles(source, edits);
      if (!edited || edited->find("2 m") == std::string::npos ||
          !EvaluatesTo(context, *edited + ".X()", 3, "m")) {
        std::println(stderr, "translation-only edit did not preserve {}",
                     source);
        return 1;
      }
    }
  }
  return 0;
}

int TestPlanarTranslationAngleGeometryEdit() {
  EvaluationContext context;
  context.SetVariable("width", From(2, units::precise::m));
  for (const auto constructor : {"Pose", "Transform"}) {
    const auto source =
        std::string{constructor} + "(Translation(1 m, width), 90 deg)";
    const auto handles = context.AnalyzeGeometryHandles(source);
    if (!handles || !GeometryComponentIsEditable(*handles, "x", true) ||
        !GeometryComponentIsEditable(*handles, "y", false) ||
        !GeometryComponentIsEditable(*handles, "heading", true)) {
      std::println(stderr, "{} has incorrect translation-angle handles",
                   source);
      return 1;
    }
    const std::array edits{
        wpilib::expression::GeometryComponentEdit{"heading", 0.5}};
    const auto edited = context.EditGeometryHandles(source, edits);
    if (!edited ||
        edited->find("Translation(1 m, width)") == std::string::npos ||
        !EvaluatesTo(context, *edited + ".Rotation().Radians()", 0.5, "rad")) {
      std::println(stderr, "translation-angle edit did not preserve {}: {}",
                   source, edited ? *edited : edited.error());
      return 1;
    }
  }
  return 0;
}

int TestNestedPoseGeometryHeadingEdit() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const std::string source = "Pose(Translation(1 m, width), Rotation(90 deg))";
  const auto handles = context.AnalyzeGeometryHandles(source);
  if (!handles || !GeometryComponentIsEditable(*handles, "x", true) ||
      !GeometryComponentIsEditable(*handles, "y", false) ||
      !GeometryComponentIsEditable(*handles, "heading", true)) {
    std::println(stderr, "nested pose component editability is incorrect");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"heading", 0.5}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited || edited->find("width") == std::string::npos ||
      std::abs(context.EvaluatePose(*edited).Rotation().Radians().value() -
               0.5) > 1e-10) {
    std::println(stderr,
                 "nested pose heading edit did not preserve the translation");
    return 1;
  }
  return 0;
}

int TestTwistGeometryEdit() {
  EvaluationContext context;
  const std::string source = "Twist(1 m, 2 m, 90 deg)";
  const std::array edits{wpilib::expression::GeometryComponentEdit{"y", 3.0}};
  const auto edited = context.EditGeometryHandles(source, edits);
  if (!edited || edited->find("90 deg") == std::string::npos ||
      context.EvaluateTwist(*edited).dy.value() != 3.0) {
    std::println(stderr, "twist edit changed an untouched component");
    return 1;
  }
  return 0;
}

int TestInvalidGeometryEditsAreRejected() {
  EvaluationContext context;
  const std::string source = "Ellipse(Pose(), 2 m, 1 m)";
  const std::array zero{
      wpilib::expression::GeometryComponentEdit{"size.x", 0.0}};
  const std::array nonfinite{wpilib::expression::GeometryComponentEdit{
      "size.y", std::numeric_limits<double>::infinity()}};
  const std::array unknown{
      wpilib::expression::GeometryComponentEdit{"unknown", 1.0}};
  const std::array duplicate{
      wpilib::expression::GeometryComponentEdit{"size.x", 1.0},
      wpilib::expression::GeometryComponentEdit{"size.x", 2.0}};
  if (context.EditGeometryHandles(source, zero) ||
      context.EditGeometryHandles(source, nonfinite) ||
      context.EditGeometryHandles(source, unknown) ||
      context.EditGeometryHandles(source, duplicate) ||
      context.AnalyzeGeometryHandles("Ellipse(Translation(1 m, 2 m), 0 m)") ||
      context.AnalyzeGeometryHandles("Ellipse(")) {
    std::println(stderr, "invalid geometry edit was accepted");
    return 1;
  }
  return 0;
}

int TestDraftAnalysisReportsValueAndDependencies() {
  EvaluationContext context;
  context.SetVariables({Variable("width-id", "", "width", "2 m")});
  const auto analysis = context.Analyze("2 * width");
  if (analysis.diagnostic || !analysis.value || !analysis.type ||
      *analysis.type != VariableType::Quantity || !analysis.dimension ||
      analysis.dimension->base_units() != units::precise::m.base_units() ||
      analysis.dependencies != std::vector<std::string>{"width-id"}) {
    std::println(stderr,
                 "draft analysis did not report quantity type or dependencies");
    return 1;
  }
  const auto& value =
      std::get<wpilib::expression::VariableValue>(*analysis.value);
  const auto& quantity = std::get<units::precise_measurement>(value);
  if (std::abs(quantity.value() * quantity.units().multiplier() - 4.0) >
      1e-10) {
    std::println(stderr, "draft analysis returned an incorrect preview");
    return 1;
  }
  return 0;
}

int TestIncompleteDraftAnalysis() {
  EvaluationContext context;
  const auto analysis = context.Analyze("2 ^");
  if (!analysis.diagnostic || analysis.value ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::Incomplete ||
      analysis.diagnostic->offset != 3) {
    std::println(stderr,
                 "incomplete draft did not report its diagnostic and position");
    return 1;
  }
  return 0;
}

int TestDraftAnalysisRejectsMutation() {
  EvaluationContext context;
  context.SetVariable("width", From(2.0, units::precise::m));
  const auto analysis = context.Analyze("++width");
  if (!analysis.diagnostic || analysis.value ||
      !EvaluatesTo(context, "width", 2.0, "m")) {
    std::println(stderr,
                 "draft analysis accepted mutation or changed the context");
    return 1;
  }
  return 0;
}

int TestBuiltinPiInVariableDefinition() {
  EvaluationContext context;
  context.SetVariables(
      {Variable("circumference-id", "", "circumference", "2 pi * 3 m")});
  return !EvaluatesTo(context, "circumference", 6 * std::numbers::pi, "m");
}

int TestProjectVariableCannotOverrideBuiltinPi() {
  EvaluationContext context;
  try {
    context.SetVariables({Variable("custom-pi-id", "", "pi", "3 m")});
  } catch (const std::invalid_argument& error) {
    if (std::string_view(error.what()).find("reserved") !=
        std::string_view::npos) {
      return !EvaluatesTo(context, "pi rad", std::numbers::pi, "rad");
    }
    throw;
  }
  std::println(stderr, "A project variable replaced the builtin pi constant");
  return 1;
}

int TestNamespaceCannotOverrideBuiltinPi() {
  EvaluationContext context;
  try {
    context.SetVariables({Variable("custom-pi-id", "pi", "length", "3 m")});
  } catch (const std::invalid_argument& error) {
    if (std::string_view(error.what()).find("reserved") !=
        std::string_view::npos) {
      return !EvaluatesTo(context, "pi rad", std::numbers::pi, "rad");
    }
    throw;
  }
  std::println(stderr, "A project namespace replaced the builtin pi constant");
  return 1;
}

int TestNamespaceRootsCannotOverrideLanguageGlobals() {
  EvaluationContext context;
  context.SetVariables({Variable("existing-id", "field", "length", "2 m")});
  for (const auto* name :
       {"m", "sin", "Pose", "llround", "fpclassify", "Size", "true", "false"}) {
    bool rejected = false;
    try {
      context.SetVariables({Variable("bad-id", name, "length", "3 m")});
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    if (!rejected || !EvaluatesTo(context, "field.length", 2.0, "m") ||
        !EvaluatesTo(context, "sin(90 deg)", 1.0, "") ||
        std::abs(context.EvaluatePose("Pose(1 m, 0 m, 0 rad)").X().value() -
                 1.0) > 1e-10) {
      std::println(stderr, "Reserved namespace root '{}' was not rejected",
                   name);
      return 1;
    }
  }
  return 0;
}

int TestNestedNamespacesMayUseReservedNames() {
  EvaluationContext context;
  context.SetVariables(
      {Variable("nested-id", "field.m.sin.Pose", "length", "3 m")});
  return !EvaluatesTo(context, "field.m.sin.Pose.length", 3.0, "m");
}

int TestExpressionMetadataUsesRegisteredOverloads() {
  EvaluationContext context;
  context.SetVariables({Variable("width-id", "", "width", "2 m")});
  const auto metadata = context.GetExpressionMetadata();
  const auto measurementSin =
      std::find_if(metadata.functions.begin(), metadata.functions.end(),
                   [](const auto& signature) {
                     return signature.name == "sin" &&
                            signature.parameterTypes.size() == 1 &&
                            signature.parameterTypes[0] == "Quantity";
                   });
  const auto prohibited = std::find_if(
      metadata.functions.begin(), metadata.functions.end(),
      [](const auto& signature) { return signature.name == "eval"; });
  if (metadata.variables.size() != 1 ||
      metadata.variables[0].definition.id != "width-id" ||
      std::find(metadata.units.begin(), metadata.units.end(), "m") ==
          metadata.units.end() ||
      measurementSin == metadata.functions.end() ||
      prohibited != metadata.functions.end()) {
    std::println(
        stderr,
        "expression metadata did not reflect the safe registered bindings");
    return 1;
  }
  return 0;
}

int TestExpressionMetadataUsesReadableGeometryTypes() {
  EvaluationContext context;
  const auto metadata = context.GetExpressionMetadata();
  const auto pose = std::find_if(
      metadata.functions.begin(), metadata.functions.end(),
      [](const auto& signature) {
        return signature.name == "Pose" && signature.returnType == "Pose" &&
               signature.parameterTypes ==
                   std::vector<std::string>{"Length", "Length", "Angle"};
      });
  if (pose == metadata.functions.end()) {
    std::println(
        stderr, "Pose metadata did not expose readable length and angle types");
    return 1;
  }
  for (const auto& signature : metadata.functions) {
    if (signature.returnType.find('<') != std::string::npos ||
        std::any_of(signature.parameterTypes.begin(),
                    signature.parameterTypes.end(), [](const auto& type) {
                      return type.find('<') != std::string::npos;
                    })) {
      std::println(stderr, "metadata exposed a C++ template type for {}",
                   signature.name);
      return 1;
    }
  }
  return 0;
}

int TestExpressionMetadataUsesAliasedOverloads() {
  EvaluationContext context;
  const auto metadata = context.GetExpressionMetadata();
  for (const auto& [alias, target] :
       {std::pair{"min", "minimum"}, std::pair{"max", "maximum"}}) {
    std::size_t aliases = 0;
    std::size_t targets = 0;
    for (const auto& signature : metadata.functions) {
      if (signature.name == target) {
        ++targets;
      }
      if (signature.name == alias) {
        ++aliases;
        const auto match = std::find_if(
            metadata.functions.begin(), metadata.functions.end(),
            [&](const auto& candidate) {
              return candidate.name == target &&
                     candidate.returnType == signature.returnType &&
                     candidate.parameterTypes == signature.parameterTypes &&
                     candidate.variadic == signature.variadic;
            });
        if (match == metadata.functions.end()) {
          std::println(stderr, "alias {} reports an overload not used by {}",
                       alias, target);
          return 1;
        }
      }
    }
    if (aliases == 0 || aliases != targets) {
      std::println(stderr, "alias {} is missing overloads from {}", alias,
                   target);
      return 1;
    }
  }
  return 0;
}

int TestDraftAnalysisReportsGeometry() {
  EvaluationContext context;
  const auto analysis = context.Analyze("Pose(1 m, 2 m, 0 rad)");
  if (analysis.diagnostic || !analysis.value ||
      analysis.type != VariableType::Pose || analysis.dimension ||
      !std::holds_alternative<wpi::math::Pose2d>(
          std::get<wpilib::expression::VariableValue>(*analysis.value))) {
    std::println(stderr,
                 "draft geometry result did not retain its concrete type");
    return 1;
  }
  return 0;
}

int TestDraftAnalysisReportsBoolean() {
  EvaluationContext context;
  const auto analysis = context.Analyze("2 m > 1 m");
  if (analysis.diagnostic || !analysis.value ||
      !std::holds_alternative<bool>(*analysis.value) ||
      !std::get<bool>(*analysis.value) || analysis.type || analysis.dimension) {
    std::println(stderr, "draft boolean result was not represented correctly");
    return 1;
  }
  return 0;
}

int TestDraftAnalysisReportsInvalidSyntax() {
  EvaluationContext context;
  const auto analysis = context.Analyze("1 + )");
  if (!analysis.diagnostic || analysis.value ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::Syntax) {
    std::println(stderr, "invalid draft was not reported as a syntax error");
    return 1;
  }
  return 0;
}

int TestDraftAnalysisReportsDimensionError() {
  EvaluationContext context;
  const auto analysis = context.Analyze("1 m + 2 s");
  if (!analysis.diagnostic || analysis.value ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::Evaluation ||
      analysis.diagnostic->message.empty()) {
    std::println(
        stderr,
        "incompatible dimensions did not produce an evaluation diagnostic");
    return 1;
  }
  return 0;
}

int TestIncompleteCallDraftAnalysis() {
  EvaluationContext context;
  const std::string source = "Pose(1 m, ";
  const auto analysis = context.Analyze(source);
  if (!analysis.diagnostic ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::Incomplete ||
      analysis.diagnostic->offset != source.size()) {
    std::println(stderr,
                 "unfinished call argument was not classified as incomplete");
    return 1;
  }
  return 0;
}

int TestIncompleteArrayDraftAnalysis() {
  EvaluationContext context;
  const std::string source = "[1, ";
  const auto analysis = context.Analyze(source);
  if (!analysis.diagnostic ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::Incomplete ||
      analysis.diagnostic->offset != source.size()) {
    std::println(stderr,
                 "unfinished array element was not classified as incomplete");
    return 1;
  }
  return 0;
}

int TestSetupVariablesEvaluateExpressionKinds() {
  EvaluationContext scriptSetup;
  using wpilib::expression::SetupVariable;
  scriptSetup.SetSetupVariables(std::vector<SetupVariable>{
      {"script-base-id", "base", "2 m"},
      {"script-offset-id", "offset", "3 ft"},
      {"script-total-id", "total", "base + offset"},
      {"script-pose-id", "pose", "Pose(3 m, 4 m, 90 deg)"},
      {"script-gain-id", "gain", "2"},
      {"script-scaled-id", "scaled", "ldexp(1.0, gain)"},
      {"script-heading-id", "heading", "pose.Rotation().Degrees()"},
      {"script-target-x-id", "targetX", "pose.X()"},
      {"script-shared-id", "shared", "4 m"},
      {"script-extra-id", "extra", "1 m"},
      {"script-combined-id", "combined", "total + extra"},
      {"script-target-points-id", "target_points",
       "[Translation(0 m, 0 m), Translation(3 m, 4 m)]"},
      {"script-magnitude-id", "magnitude", "abs(-2 m)"},
      {"script-shorter-id", "shorter", "min(3 m, 2 m)"},
      {"script-longer-id", "longer", "max(3 m, 2 m)"},
      {"script-root-id", "root", "sqrt(9 m^2)"},
  });
  if (!EvaluatesTo(scriptSetup, "base + offset", 2.9144, "m") ||
      !EvaluatesTo(scriptSetup, "target_points[1].Y()", 4.0, "m") ||
      !EvaluatesTo(scriptSetup,
                   "Translation(2 m, 4 m).Nearest(target_points).X()", 3.0,
                   "m") ||
      !EvaluatesTo(scriptSetup, "magnitude", 2.0, "m") ||
      !EvaluatesTo(scriptSetup, "shorter", 2.0, "m") ||
      !EvaluatesTo(scriptSetup, "longer", 3.0, "m") ||
      !EvaluatesTo(scriptSetup, "scaled", 4.0, "") ||
      !EvaluatesTo(scriptSetup, "root", 3.0, "m")) {
    std::println(stderr, "setup variables returned incorrect values");
    return 1;
  }
  return 0;
}

int TestNamespacedGeometryDefinitions() {
  EvaluationContext setup;
  try {
    setup.SetVariables({
        Variable("base-id", "", "base", "2 m"),
        Variable("offset-id", "", "offset", "3 ft"),
        Variable("total-id", "", "total", "base + offset"),
        Variable("pose-id", "", "pose", "Pose(3 m, 4 m, 90 deg)"),
        Variable("gain-id", "", "gain", "2"),
        Variable("heading-id", "", "heading", "pose.Rotation().Degrees()"),
        Variable("targetX-id", "", "targetX", "pose.X()"),
        Variable("shared-id", "", "shared", "4 m"),
        Variable("extra-id", "", "extra", "1 m"),
        Variable("combined-id", "", "combined", "total + extra"),
        Variable("origin-id", "field.points", "origin",
                 "Pose(0 m, 0 m, 0 deg)"),
        Variable("center-box-id", "field.points", "center_box",
                 "[Translation(-1 m, -1 m), Translation(1 m, -1 m), "
                 "Translation(1 m, 1 m)]"),
        Variable("box-id", "field.points", "box",
                 "Rectangle(field.points.origin, 2 m, 2 m)"),
    });
  } catch (const std::exception& error) {
    std::println(stderr, "variable load failed: {}", error.what());
    return 1;
  }
  auto setupVariables = setup.GetVariables();
  auto polygon = std::find_if(
      setupVariables.begin(), setupVariables.end(),
      [](const auto& value) { return value.definition.id == "center-box-id"; });
  if (polygon == setupVariables.end() ||
      polygon->type != VariableType::Polygon ||
      !std::holds_alternative<wpi::math::Polygon2d>(polygon->value) ||
      std::get<wpi::math::Polygon2d>(polygon->value).Size() != 3) {
    std::println(stderr, "translation vertex list was not exposed as Polygon");
    return 1;
  }
  auto checkSetupExpression = [&](std::string_view expression, double expected,
                                  std::string_view unit) {
    try {
      return EvaluatesTo(setup, expression, expected, unit);
    } catch (const std::exception& error) {
      std::println(stderr, "setup expression '{}' threw: {}", expression,
                   error.what());
      throw;
    }
  };
  try {
    if (!checkSetupExpression("base + offset", 2.9144, "m") ||
        !checkSetupExpression("total", 2.9144, "m") ||
        !checkSetupExpression("pose.X()", 3.0, "m") ||
        !checkSetupExpression("pose.Rotation().Degrees()", 90.0, "deg") ||
        !checkSetupExpression("pose.Rotation().Degrees() / deg", 90.0, "") ||
        !checkSetupExpression("heading", 90.0, "deg") ||
        !checkSetupExpression("targetX", 3.0, "m") ||
        !checkSetupExpression("gain", 2.0, "") ||
        !checkSetupExpression("shared", 4.0, "m") ||
        !checkSetupExpression("combined", 3.9144, "m") ||
        !checkSetupExpression("field.points.center_box[0].Y()", -1.0, "m") ||
        !checkSetupExpression("field.points.center_box.Size()", 3.0, "") ||
        !checkSetupExpression(
            "field.points.center_box.Nearest(Translation(3 m, 1 m)).X()", 1.0,
            "m") ||
        !checkSetupExpression("field.points.box.XWidth()", 2.0, "m")) {
      std::println(stderr, "setup script returned incorrect variables");
      return 1;
    }
  } catch (const std::exception& error) {
    std::println(stderr, "setup expression evaluation threw: {}", error.what());
    return 1;
  }
  return 0;
}

int TestVariableDefinitionReplacementIsAtomic() {
  EvaluationContext setup;
  setup.SetVariables({Variable("base-id", "", "base", "2 m")});
  bool setupFailureRejected = false;
  try {
    auto definitions = Definitions(setup);
    definitions.push_back(Variable("invalid-id", "", "invalid", "1 m + 2 s"));
    setup.SetVariables(std::move(definitions));
  } catch (const std::exception&) {
    setupFailureRejected = true;
  }
  if (!setupFailureRejected || !EvaluatesTo(setup, "base", 2.0, "m")) {
    std::println(stderr, "failed variable replacement changed the context");
    return 1;
  }
  return 0;
}

int TestQuantityDimensionIsPreservedAcrossUpdates() {
  EvaluationContext setup;
  setup.SetVariables({Variable("base-id", "", "base", "2 m")});
  bool quantityTypeChangeRejected = false;
  try {
    auto definitions = Definitions(setup);
    for (auto& definition : definitions) {
      if (definition.id == "base-id") {
        definition.expression = "2 s";
      }
    }
    setup.SetVariables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    quantityTypeChangeRejected = true;
  }
  if (!quantityTypeChangeRejected || !EvaluatesTo(setup, "base", 2.0, "m")) {
    std::println(stderr,
                 "quantity dimension changed or its cached value was lost");
    return 1;
  }
  bool variableTypeChangeRejected = false;
  try {
    auto definitions = Definitions(setup);
    for (auto& definition : definitions) {
      if (definition.id == "base-id") {
        definition.expression = "1 s";
      }
    }
    setup.SetVariables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    variableTypeChangeRejected = true;
  }
  if (!variableTypeChangeRejected || !EvaluatesTo(setup, "base", 2.0, "m")) {
    std::println(
        stderr, "SetVariable changed a declared dimension or its cached value");
    return 1;
  }
  return 0;
}

int TestVariableDependencyCyclesAreRejected() {
  EvaluationContext setup;
  setup.SetVariables({Variable("base-id", "", "base", "2 m")});
  bool cyclicSetupRejected = false;
  try {
    setup.SetVariables({Variable("left-id", "", "left", "right"),
                        Variable("right-id", "", "right", "left")});
  } catch (const std::invalid_argument&) {
    cyclicSetupRejected = true;
  }
  if (!cyclicSetupRejected || !EvaluatesTo(setup, "base", 2.0, "m")) {
    std::println(
        stderr,
        "cyclic variable dependency was accepted or changed the context");
    return 1;
  }
  return 0;
}

int TestUnsupportedVariableValuesAreRejected() {
  EvaluationContext setup;
  setup.SetVariables({Variable("base-id", "", "base", "2 m")});
  bool unsupportedSetupRejected = false;
  try {
    auto definitions = Definitions(setup);
    definitions.push_back(Variable("bad-id", "", "bad", "[1, 2]"));
    setup.SetVariables(std::move(definitions));
  } catch (const std::exception&) {
    unsupportedSetupRejected = true;
  }
  if (!unsupportedSetupRejected || !EvaluatesTo(setup, "base", 2.0, "m")) {
    std::println(stderr,
                 "unsupported setup value was accepted or changed the context");
    return 1;
  }
  return 0;
}

int TestVariableInitializersAreReadOnly() {
  EvaluationContext setup;
  setup.SetVariables({Variable("base-id", "", "base", "2 m")});
  for (const char* expression :
       {"eval(\"1\")", "use(\"missing.chai\")", "load_module(\"missing\")",
        "(fun() { return 1; })()", "get_objects()", "1; print(\"no\")"}) {
    bool rejected = false;
    try {
      auto definitions = Definitions(setup);
      definitions.push_back(Variable("unsafe-id", "", "unsafe", expression));
      setup.SetVariables(std::move(definitions));
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    if (!rejected || !EvaluatesTo(setup, "base", 2.0, "m")) {
      std::println(stderr, "unsafe setup was accepted or changed the context");
      return 1;
    }
  }
  return 0;
}

int TestReservedVariableNamesAreRejected() {
  EvaluationContext setup;
  setup.SetVariables({Variable("base-id", "", "base", "2 m")});
  bool reservedSetupRejected = false;
  try {
    auto definitions = Definitions(setup);
    definitions.push_back(Variable("reserved-id", "", "m", "2"));
    setup.SetVariables(std::move(definitions));
  } catch (const std::exception&) {
    reservedSetupRejected = true;
  }
  if (!reservedSetupRejected || !EvaluatesTo(setup, "base", 2.0, "m")) {
    std::println(stderr,
                 "reserved setup name was accepted or changed the context");
    return 1;
  }
  return 0;
}

int TestGeometryMethodNamesCannotBeVariables() {
  EvaluationContext setup;
  for (const char* name : {"Cos", "Degrees"}) {
    bool methodNameRejected = false;
    try {
      setup.SetVariable(name, From(1.0, units::precise::m));
    } catch (const std::invalid_argument&) {
      methodNameRejected = true;
    }
    if (!methodNameRejected) {
      std::println(stderr, "geometry method name was accepted as a variable");
      return 1;
    }
  }
  return 0;
}

int TestVariableSetReplacementRemovesPreviousVariables() {
  EvaluationContext setup;
  setup.SetVariables({Variable("base-id", "", "base", "2 m")});
  setup.SetVariables({Variable("replacement-id", "", "replacement", "5 m")});
  bool oldSetupRejected = false;
  try {
    setup.Evaluate("base");
  } catch (const std::exception&) {
    oldSetupRejected = true;
  }
  if (!oldSetupRejected || !EvaluatesTo(setup, "replacement", 5.0, "m")) {
    std::println(stderr, "setup did not replace previous variables");
    return 1;
  }
  return 0;
}

int TestVariableReferenceRenamePreservesSource() {
  const auto expression = wpilib::expression::RenameVariableReferences(
      "base + base_extra + other.base + base.X()  + 2 m ", "base", "width");
  if (expression != "width + base_extra + other.base + width.X()  + 2 m ") {
    std::println(stderr, "variable rename changed unrelated source text: {}",
                 expression);
    return 1;
  }
  for (const auto& [source, expected] :
       std::vector<std::pair<std::string, std::string>>{
           {"base + base", "width + width"},
           {"other .  base + base", "other .  base + width"},
           {"other::base + base::member", "other::base + width::member"},
           {"\"base\\\"base\" + 'b' + base", "\"base\\\"base\" + 'b' + width"},
           {"R\"tag(base)tag\" + base", "R\"tag(base)tag\" + width"},
           {"base  (1) + base", "base  (1) + width"},
           {"1e3 + base +\nbase", "1e3 + width +\nwidth"}}) {
    if (wpilib::expression::RenameVariableReferences(source, "base", "width") !=
        expected) {
      std::println(stderr, "variable rename failed for '{}': {}", source,
                   expected);
      return 1;
    }
  }
  return 0;
}

int TestVariableRenameRejectsIncompleteExpression() {
  for (std::string_view source : {"", "base +", "base + \"unfinished base"}) {
    try {
      wpilib::expression::RenameVariableReferences(source, "base", "width");
      std::println(stderr,
                   "variable rename accepted incomplete expression '{}'",
                   source);
      return 1;
    } catch (const std::invalid_argument&) {
    }
  }
  return 0;
}

int TestQualifiedVariableRenameRejectsIncompleteExpression() {
  try {
    wpilib::expression::RenameQualifiedVariableReferences(
        "field.width +", "field.width", "span");
    std::println(stderr, "qualified rename accepted an incomplete expression");
    return 1;
  } catch (const std::invalid_argument&) {
    return 0;
  }
}

int TestVariableRenameRejectsInvalidSyntax() {
  try {
    wpilib::expression::RenameVariableReferences("base + )", "base", "width");
    std::println(stderr, "variable rename accepted invalid syntax");
    return 1;
  } catch (const std::invalid_argument&) {
    return 0;
  }
}

int TestVariableReferenceRenameRejectsInvalidNames() {
  for (std::string_view invalidName : {"m", "var", "not valid"}) {
    bool rejected = false;
    try {
      wpilib::expression::RenameVariableReferences("base", "base", invalidName);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    if (!rejected) {
      std::println(stderr, "invalid rename target was accepted: {}",
                   invalidName);
      return 1;
    }
  }
  return 0;
}

int TestSetupVariableDependencyGraphTracksUpdates() {
  using wpilib::expression::SetupVariable;
  const std::vector<SetupVariable> variables{
      {"total-id", "total", "base + offset"},
      {"offset-id", "offset", "pose.X()"},
      {"pose-id", "pose", "Pose(base, 0 m, 0 deg)"},
      {"base-id", "base", "2 m "}};
  auto renamed =
      wpilib::expression::RenameSetupVariable(variables, "base-id", "width");
  EvaluationContext context;
  context.SetSetupVariables(renamed);
  auto references = context.FindReferences("base-id");
  if (references.size() != 2 ||
      std::find(references.begin(), references.end(), "total-id") ==
          references.end() ||
      std::find(references.begin(), references.end(), "pose-id") ==
          references.end()) {
    std::println(stderr,
                 "setup dependency graph did not resolve UUID references");
    return 1;
  }

  renamed[0].initializer = "4 m";
  context.SetSetupVariables(renamed);
  references = context.FindReferences("base-id");
  if (references.size() != 1 || references.front() != "pose-id") {
    std::println(stderr, "setup dependency graph retained stale UUID edges");
    return 1;
  }
  return 0;
}

int TestSetupVariableRenamePreservesDependentExpressions() {
  using wpilib::expression::SetupVariable;
  const std::vector<SetupVariable> variables{
      {"total-id", "total", "base + offset"},
      {"offset-id", "offset", "pose.X()"},
      {"pose-id", "pose", "Pose(base, 0 m, 0 deg)"},
      {"base-id", "base", "2 m "}};
  EvaluationContext originalContext;
  originalContext.SetSetupVariables(variables);
  auto renamed =
      wpilib::expression::RenameSetupVariable(variables, "base-id", "width");
  EvaluationContext renamedContext;
  renamedContext.SetSetupVariables(renamed);
  if (!EvaluatesTo(renamedContext, "total", 4.0, "m") ||
      !EvaluatesTo(renamedContext, "width", 2.0, "m") ||
      renamed[2].initializer != "Pose(width, 0 m, 0 deg)") {
    std::println(stderr,
                 "setup variable rename did not update dependent initializers");
    return 1;
  }

  std::vector<std::string> firstTree{"base * 2", "total - base"};
  std::vector<std::string> secondTree{"base + 1 m", "pose.X() + base"};
  for (auto* tree : {&firstTree, &secondTree}) {
    for (auto& treeExpression : *tree) {
      treeExpression = wpilib::expression::RenameVariableReferences(
          treeExpression, "base", "width");
    }
  }
  if (!EvaluatesTo(renamedContext, firstTree[0], 4.0, "m") ||
      !EvaluatesTo(renamedContext, firstTree[1], 2.0, "m") ||
      !EvaluatesTo(renamedContext, secondTree[0], 3.0, "m") ||
      !EvaluatesTo(renamedContext, secondTree[1], 4.0, "m")) {
    std::println(stderr,
                 "renamed expressions in both trees returned the wrong values");
    return 1;
  }

  renamed[3].initializer = "3 m";
  renamedContext.SetSetupVariables(renamed);
  if (!EvaluatesTo(renamedContext, "total", 6.0, "m") ||
      !EvaluatesTo(originalContext, "total", 4.0, "m")) {
    std::println(stderr,
                 "setup initializer replacement changed an older context");
    return 1;
  }
  return 0;
}

int TestSetupVariableRenameRejectsNameCollisions() {
  using wpilib::expression::SetupVariable;
  const std::vector<SetupVariable> variables{
      {"total-id", "total", "base + offset"},
      {"offset-id", "offset", "pose.X()"},
      {"pose-id", "pose", "Pose(base, 0 m, 0 deg)"},
      {"base-id", "base", "2 m"}};
  bool collisionRejected = false;
  try {
    wpilib::expression::RenameSetupVariable(variables, "base-id", "total");
  } catch (const std::invalid_argument&) {
    collisionRejected = true;
  }
  if (!collisionRejected) {
    std::println(stderr, "setup variable rename accepted a name collision");
    return 1;
  }
  return 0;
}

int TestUnorderedSetup() {
  EvaluationContext context;
  const auto variables = DependencySetupVariables();
  context.SetSetupVariables(variables);
  if (!EvaluatesTo(context, "total", 4.0, "m")) {
    std::println(stderr, "unordered setup returned the wrong value");
    return 1;
  }

  return 0;
}

bool SetupUpdateRejectedWithoutChangingContext(
    EvaluationContext& context,
    const std::vector<wpilib::expression::SetupVariable>& variables) {
  try {
    context.SetSetupVariables(variables);
  } catch (const std::invalid_argument&) {
    return EvaluatesTo(context, "total", 4.0, "m");
  }
  return false;
}

int TestSetupVariablesRejectCycles() {
  using wpilib::expression::SetupVariable;
  auto context = MakeDependencySetupContext();
  const std::vector<std::vector<SetupVariable>> cyclicInputs{
      {{"cycle-a", "a", "b"}, {"cycle-b", "b", "a"}},
      {{"self-id", "value", "value"}}};
  for (const auto& variables : cyclicInputs) {
    if (!SetupUpdateRejectedWithoutChangingContext(context, variables)) {
      std::println(stderr,
                   "cyclic setup was accepted or changed the existing context");
      return 1;
    }
  }
  return 0;
}

int TestSetupVariablesRejectUnknownReferencesAndStatements() {
  using wpilib::expression::SetupVariable;
  auto context = MakeDependencySetupContext();
  const std::vector<std::vector<SetupVariable>> invalidInputs{
      {{"missing-id", "value", "missing + 1 m"}},
      {{"invalid-id", "value", "1 m; value = 2 m"}}};
  for (const auto& variables : invalidInputs) {
    if (!SetupUpdateRejectedWithoutChangingContext(context, variables)) {
      std::println(stderr, "invalid setup reference or statement was accepted");
      return 1;
    }
  }
  return 0;
}

int TestSetupVariablesRejectReservedNames() {
  using wpilib::expression::SetupVariable;
  auto context = MakeDependencySetupContext();
  if (!SetupUpdateRejectedWithoutChangingContext(
          context, std::vector<SetupVariable>{{"unit-id", "m", "1 m"}})) {
    std::println(stderr, "reserved setup variable name was accepted");
    return 1;
  }
  return 0;
}

int TestSetupVariablesRejectUnsupportedValues() {
  using wpilib::expression::SetupVariable;
  auto context = MakeDependencySetupContext();
  if (!SetupUpdateRejectedWithoutChangingContext(
          context,
          std::vector<SetupVariable>{{"array-id", "value", "[1, 2]"}})) {
    std::println(stderr, "unsupported setup value was accepted");
    return 1;
  }
  return 0;
}

int TestSetupVariablesRejectDuplicateIds() {
  using wpilib::expression::SetupVariable;
  auto context = MakeDependencySetupContext();
  if (!SetupUpdateRejectedWithoutChangingContext(
          context,
          std::vector<SetupVariable>{{"duplicate-id", "first", "1 m"},
                                     {"duplicate-id", "second", "2 m"}})) {
    std::println(stderr, "duplicate setup UUID was accepted");
    return 1;
  }
  return 0;
}

int TestSetupVariablesRejectDuplicateNames() {
  using wpilib::expression::SetupVariable;
  auto context = MakeDependencySetupContext();
  if (!SetupUpdateRejectedWithoutChangingContext(
          context, std::vector<SetupVariable>{{"first-id", "value", "1 m"},
                                              {"second-id", "value", "2 m"}})) {
    std::println(stderr, "duplicate setup variable name was accepted");
    return 1;
  }
  return 0;
}

int TestSetupVariableDimensionErrorIdentifiesExpression() {
  using wpilib::expression::SetupVariable;
  using wpilib::expression::SetupVariableError;
  auto context = MakeDependencySetupContext();
  bool rejected = false;
  try {
    context.SetSetupVariables(std::vector<SetupVariable>{
        {"good-id", "good", "1 m"}, {"bad-id", "bad", "good + 1 s"}});
  } catch (const SetupVariableError& error) {
    rejected = error.Id() == "bad-id";
  }
  if (!rejected || !EvaluatesTo(context, "total", 4.0, "m")) {
    std::println(
        stderr,
        "invalid setup initializer was not attributed or changed context");
    return 1;
  }
  return 0;
}

int TestEmptySetupClearsContextWithoutAffectingCopy() {
  auto snapshot = MakeDependencySetupContext();
  EvaluationContext context = snapshot;
  context.SetSetupVariables({});
  bool removed = false;
  try {
    context.Evaluate("total");
  } catch (const std::invalid_argument&) {
    removed = true;
  }
  if (!removed || !EvaluatesTo(snapshot, "total", 4.0, "m")) {
    std::println(stderr,
                 "empty setup did not clear context or preserve its copy");
    return 1;
  }
  return 0;
}

int TestVariableReferencesAndRename() {
  EvaluationContext context;
  auto definitions = std::vector{
      Variable("distance-id", "field", "distance", "2 m"),
      Variable("twice-id", "field", "twice", "field.distance * 2"),
      Variable("result-id", "", "result", "field.distance + field.twice"),
  };
  context.SetVariables(definitions);
  auto references = context.FindReferences("distance-id");
  if (references.size() != 2 ||
      std::find(references.begin(), references.end(), "twice-id") ==
          references.end() ||
      std::find(references.begin(), references.end(), "result-id") ==
          references.end()) {
    std::println(stderr,
                 "reference scan did not return dependent variable IDs");
    return 1;
  }
  if (!EvaluatesTo(context, "result", 6.0, "m")) {
    return 1;
  }

  context.RenameVariable("distance-id", "length");
  if (!EvaluatesTo(context, "field.length", 2.0, "m") ||
      !EvaluatesTo(context, "field.twice", 4.0, "m") ||
      !EvaluatesTo(context, "result", 6.0, "m")) {
    std::println(stderr,
                 "renaming a namespaced variable did not preserve dependents");
    return 1;
  }
  auto updated = context.GetVariables();
  auto renamed =
      std::find_if(updated.begin(), updated.end(), [](const auto& variable) {
        return variable.definition.id == "distance-id";
      });
  if (renamed == updated.end() || renamed->definition.name != "length" ||
      renamed->definition.expression != "2 m") {
    std::println(stderr,
                 "rename did not preserve variable identity and expression");
    return 1;
  }

  return 0;
}

int TestVariableDependencyGraphRefreshesOnDefinitionUpdate() {
  EvaluationContext context;
  context.SetVariables({
      Variable("distance-id", "field", "distance", "2 m"),
      Variable("twice-id", "field", "twice", "field.distance * 2"),
      Variable("result-id", "", "result", "field.distance + field.twice"),
  });
  auto definitions = Definitions(context);
  for (auto& definition : definitions) {
    if (definition.id == "twice-id") {
      definition.expression = "6 m";
    }
  }
  context.SetVariables(std::move(definitions));
  const auto references = context.FindReferences("distance-id");
  if (references.size() != 1 || references.front() != "result-id") {
    std::println(
        stderr, "dependency graph retained stale edges after variable updates");
    return 1;
  }
  return 0;
}

int TestQuantityDimensionPersistsAcrossDefinitionUpdates() {
  EvaluationContext context;
  context.SetVariables({
      Variable("distance-id", "field", "distance", "2 m"),
      Variable("twice-id", "field", "twice", "field.distance * 2"),
      Variable("result-id", "", "result", "field.distance + field.twice"),
  });
  auto definitions = Definitions(context);
  for (auto& definition : definitions) {
    if (definition.id == "distance-id") {
      definition.expression = "3 s";
    }
  }
  bool typeChangeRejected = false;
  try {
    context.SetVariables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    typeChangeRejected = true;
  }
  if (!typeChangeRejected || !EvaluatesTo(context, "result", 6.0, "m")) {
    std::println(stderr,
                 "incompatible dependency update corrupted cached values");
    return 1;
  }

  EvaluationContext restored;
  restored.SetVariables(Definitions(context));
  auto restoredVariables = restored.GetVariables();
  auto restoredDistance =
      std::find_if(restoredVariables.begin(), restoredVariables.end(),
                   [](const auto& variable) {
                     return variable.definition.id == "distance-id";
                   });
  if (restoredDistance == restoredVariables.end() ||
      restoredDistance->definition.expectedType != VariableType::Quantity ||
      !restoredDistance->definition.expectedDimension ||
      restoredDistance->definition.expectedDimension->base_units() !=
          units::precise::m.base_units()) {
    std::println(
        stderr,
        "restored variable did not preserve its declared scalar dimension");
    return 1;
  }
  definitions = Definitions(restored);
  for (auto& definition : definitions) {
    if (definition.id == "distance-id") {
      definition.expression = "3 s";
    }
  }
  bool restoredDimensionChangeRejected = false;
  try {
    restored.SetVariables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    restoredDimensionChangeRejected = true;
  }
  if (!restoredDimensionChangeRejected ||
      !EvaluatesTo(restored, "result", 6.0, "m")) {
    std::println(stderr,
                 "persisted scalar dimension was not enforced after reload");
    return 1;
  }
  return 0;
}

int TestGeometryVariableTypePersistsAcrossDefinitionReload() {
  EvaluationContext geometry;
  geometry.SetVariables(
      {Variable("pose-id", "", "pose", "Pose(1 m, 2 m, 0 deg)")});
  EvaluationContext restoredGeometry;
  restoredGeometry.SetVariables(Definitions(geometry));
  auto definitions = Definitions(restoredGeometry);
  definitions.front().expression = "Translation(1 m, 2 m)";
  bool typeChangeRejected = false;
  try {
    restoredGeometry.SetVariables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    typeChangeRejected = true;
  }
  if (!typeChangeRejected ||
      std::abs(restoredGeometry.EvaluatePose("pose").X().value() - 1.0) >
          1e-10) {
    std::println(stderr,
                 "persisted geometry type was not enforced after reload");
    return 1;
  }
  return 0;
}

int TestSetupReplacementWithManyExpressions() {
  constexpr std::size_t expressionCount = 512;
  auto makeVariables = [](int offset) {
    std::vector<VariableDefinition> variables;
    variables.reserve(expressionCount);
    for (std::size_t i = 0; i < expressionCount; ++i) {
      auto name = "value" + std::to_string(i);
      variables.push_back(Variable(
          name, "", name, std::to_string(offset + static_cast<int>(i)) + " m"));
    }
    return variables;
  };

  EvaluationContext context;
  context.SetVariables(makeVariables(0));
  for (std::size_t i = 0; i < expressionCount; ++i) {
    if (!EvaluatesTo(context, "value" + std::to_string(i),
                     static_cast<double>(i), "m")) {
      std::println(stderr,
                   "initial setup returned the wrong value for expression {}",
                   i);
      return 1;
    }
  }

  context.SetVariables(makeVariables(1000));
  for (std::size_t i = 0; i < expressionCount; ++i) {
    if (!EvaluatesTo(context, "value" + std::to_string(i),
                     static_cast<double>(1000 + i), "m")) {
      std::println(
          stderr,
          "replacement setup returned the wrong value for expression {}", i);
      return 1;
    }
  }
  return 0;
}

int TestArithmeticAndVariables() {
  EvaluationContext context;
  auto length = From(1.0, units::precise::m).units();
  auto mixedLength = context.Evaluate("2 * m + 3 * ft", length);
  if (std::abs(In(mixedLength, units::precise::m).value() - 2.9144) > 1e-10) {
    std::println(stderr, "mixed-unit addition returned the wrong value");
    return 1;
  }

  bool incompatibleAdditionRejected = false;
  try {
    context.Evaluate("2 * m + 3 * s");
  } catch (const std::exception&) {
    incompatibleAdditionRejected = true;
  }
  if (!incompatibleAdditionRejected) {
    std::println(stderr, "incompatible addition was accepted");
    return 1;
  }

  bool expectedDimensionRejected = false;
  try {
    context.Evaluate("2 * m * 3 * m", length);
  } catch (const std::invalid_argument&) {
    expectedDimensionRejected = true;
  }
  if (!expectedDimensionRejected) {
    std::println(stderr, "unexpected result dimension was accepted");
    return 1;
  }

  context.SetVariable(
      "offset", From(3.0, units::precise_unit(0.3048, units::precise::m)));
  auto withVariable = context.Evaluate("2 * m + offset", length);
  if (std::abs(In(withVariable, units::precise::m).value() - 2.9144) > 1e-10) {
    std::println(stderr, "registered variable returned the wrong value");
    return 1;
  }
  context.SetVariable("offset", From(1.0, units::precise::m));
  if (!EvaluatesTo(context, "offset", 1.0, "m")) {
    std::println(stderr, "updated variable returned the wrong value");
    return 1;
  }
  return 0;
}

int TestReadOnlyExpressions() {
  EvaluationContext context;
  context.SetVariable("offset", From(1.0, units::precise::m));
  for (const char* expression :
       {"var temporary = 2; 2 * m", "offset = 5 * m",
        "def temporaryFunction() { return 2 * m; } temporaryFunction()",
        "eval(\"1 * m\")", "++offset", "++2", "--2",
        "set_global(2 * m, \"offset\")", "(fun() { return 2 * m; })()",
        "1 * m; 2 * m", "quantity(1, \"${set_global(2, 1)}\")"}) {
    bool rejected = false;
    try {
      context.Evaluate(expression);
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected || !EvaluatesTo(context, "offset", 1.0, "m")) {
      std::println(
          stderr,
          "state-changing evaluation was accepted or changed the context");
      return 1;
    }
  }
  if (!context.EvaluateBoolean("1 m == 100 cm") ||
      !context.EvaluateBoolean("1 m < 2 m && 2 m > 1 m")) {
    std::println(stderr, "read-only comparison was rejected");
    return 1;
  }
  return 0;
}

int TestErrorMessages() {
  EvaluationContext context;
  for (const char* expression :
       {"2 * (", "Pose().Norm()", "Pose().SquaredNorm()",
        "Translation(1 m, 2 m).Distance(Pose())"}) {
    try {
      context.Evaluate(expression);
      std::println(stderr, "invalid expression was accepted");
      return 1;
    } catch (const std::invalid_argument& error) {
      std::string_view message = error.what();
      if (!message.starts_with("Syntax error:") ||
          message.find("function dispatch") != message.npos) {
        std::println(stderr, "invalid expression exposed an internal error: {}",
                     message);
        return 1;
      }
    }
  }
  try {
    context.Evaluate("Translation(1 m, 2 m).Distance(Pose())");
    std::println(stderr, "invalid method arguments were accepted");
    return 1;
  } catch (const std::invalid_argument& error) {
    if (std::string_view(error.what())
            .find("invalid arguments for 'Distance'") ==
        std::string_view::npos) {
      std::println(stderr, "method error did not identify the invalid call: {}",
                   error.what());
      return 1;
    }
  }
  for (const char* expression : {"(", "Translation().Distance(Pose())"}) {
    try {
      context.SetVariables({Variable("value-id", "", "value", expression)});
      std::println(stderr, "invalid variable expression was accepted");
      return 1;
    } catch (const std::invalid_argument& error) {
      if (!std::string_view(error.what()).starts_with("Syntax error:")) {
        std::println(
            stderr,
            "invalid variable expression did not report a syntax error: {}",
            error.what());
        return 1;
      }
    }
  }
  return 0;
}

int TestContextCopies() {
  EvaluationContext original;
  original.SetVariable("distance", From(1.0, units::precise::m));
  EvaluationContext changed = original;
  changed.SetVariable("distance", From(2.0, units::precise::m));
  if (!EvaluatesTo(original, "distance", 1.0, "m") ||
      !EvaluatesTo(changed, "distance", 2.0, "m")) {
    std::println(stderr,
                 "changing a copied populated context changed the original");
    return 1;
  }
  EvaluationContext first;
  EvaluationContext second = first;
  first.SetVariable("distance", From(1.0, units::precise::m));
  second.SetVariable("distance", From(2.0, units::precise::m));
  std::atomic<bool> concurrentFailed{false};
  auto evaluateRepeatedly = [&](const EvaluationContext& current,
                                double expected) {
    try {
      for (int iteration = 0; iteration < 5; ++iteration) {
        if (!EvaluatesTo(current, "distance", expected, "m")) {
          concurrentFailed = true;
        }
      }
    } catch (const std::exception&) {
      concurrentFailed = true;
    }
  };
  std::thread firstThread(evaluateRepeatedly, std::cref(first), 1.0);
  std::thread secondThread(evaluateRepeatedly, std::cref(second), 2.0);
  firstThread.join();
  secondThread.join();
  if (concurrentFailed) {
    std::println(stderr, "concurrent copied contexts returned the wrong value");
    return 1;
  }
  EvaluationContext moved = std::move(first);
  if (!EvaluatesTo(moved, "distance", 1.0, "m") ||
      !EvaluatesTo(first, "1 m", 1.0, "m")) {
    std::println(
        stderr, "moved context or moved-from context returned the wrong value");
    return 1;
  }
  return 0;
}

int TestUnitExpressions() {
  EvaluationContext context;
  if (!EvaluatesTo(context, "2 m", 2.0, "m")) {
    std::println(stderr, "bare length suffix returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "90 deg", std::acos(-1.0) / 2.0, "rad")) {
    std::println(stderr, "bare angle suffix returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "6000 RPM", 200.0 * std::acos(-1.0), "rad/s",
                   1e-9)) {
    std::println(stderr,
                 "rotational speed conversion returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "1 in", 0.0254, "m") ||
      !EvaluatesTo(context, "100 cm", 1.0, "m")) {
    std::println(stderr, "alternate length units returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "1 min", 60.0, "s") ||
      !EvaluatesTo(context, "1 ms", 1e-3, "s")) {
    std::println(stderr, "alternate time units returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "1 lb", 0.45359237, "kg") ||
      !EvaluatesTo(context, "500 mA", 0.5, "A")) {
    std::println(stderr,
                 "alternate mass or current units returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "1 turn", 2.0 * std::acos(-1.0), "rad") ||
      !EvaluatesTo(context, "2 kV", 2000.0, "V")) {
    std::println(stderr,
                 "alternate angle or voltage units returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "1 kW", 1000.0, "W") ||
      !EvaluatesTo(context, "1 kPa", 1000.0, "Pa")) {
    std::println(stderr,
                 "derived power or pressure units returned the wrong value");
    return 1;
  }
  auto feet = TryAs<wpi::units::foot_t>(From(1.0, units::precise::m));
  if (!feet || std::abs(feet->value() - (1.0 / 0.3048)) > 1e-10) {
    std::println(stderr, "WPILib foot conversion returned the wrong value");
    return 1;
  }
  auto radians = TryAs<wpi::units::radian_t>(
      From(90.0,
           units::precise_unit(std::numbers::pi / 180.0, units::precise::rad)));
  if (!radians || std::abs(radians->value() - std::acos(-1.0) / 2.0) > 1e-10) {
    std::println(stderr, "WPILib radian conversion returned the wrong value");
    return 1;
  }
  if (TryAs<wpi::units::meter_t>(From(1.0, units::precise::s))) {
    std::println(stderr, "incompatible WPILib unit conversion succeeded");
    return 1;
  }
  wpi::units::meter_t output;
  if (!TryAs(From(2.0, units::precise::m), output) ||
      std::abs(output.value() - 2.0) > 1e-10) {
    std::println(stderr,
                 "WPILib output-parameter conversion returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "2 m/s^2", 2.0, "m/s^2")) {
    std::println(stderr, "compound acceleration unit returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "0.018 N*m/A", 0.018, "N*m/A")) {
    std::println(stderr, "compound motor constant returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "(2e0 m + 3 ft)", 2.9144, "m")) {
    std::println(stderr,
                 "scientific notation or grouping returned the wrong value");
    return 1;
  }
  return 0;
}

int TestIdentifiers() {
  EvaluationContext context;
  bool unknownSuffixRejected = false;
  try {
    context.Evaluate("2 furlong");
  } catch (const std::invalid_argument&) {
    unknownSuffixRejected = true;
  }
  if (!unknownSuffixRejected) {
    std::println(stderr, "unknown unit suffix was accepted");
    return 1;
  }

  bool unitNameCollisionRejected = false;
  try {
    context.SetVariable("m", From(1.0, units::precise::m));
  } catch (const std::invalid_argument&) {
    unitNameCollisionRejected = true;
  }
  if (!unitNameCollisionRejected) {
    std::println(stderr, "unit name was accepted as a variable");
    return 1;
  }
  bool constructorNameCollisionRejected = false;
  try {
    context.SetVariable("Pose", From(1.0, units::precise::m));
  } catch (const std::invalid_argument&) {
    constructorNameCollisionRejected = true;
  }
  if (!constructorNameCollisionRejected) {
    std::println(stderr,
                 "geometry constructor name was accepted as a variable");
    return 1;
  }
  return 0;
}

int TestMeasurementMath() {
  EvaluationContext context;
  auto area = context.Evaluate("(2 m)^2");
  if (std::abs(In(area, units::precise::m.pow(2)).value() - 4.0) > 1e-10) {
    std::println(stderr, "integer quantity power returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "((2 m)^2) * 3 m", 12.0, "m^3") ||
      !EvaluatesTo(context, "3 m * ((2 m)^2)", 12.0, "m^3") ||
      !EvaluatesTo(context, "10000000000 * m", 1e10, "m", 1e-3)) {
    std::println(stderr,
                 "compound quantity arithmetic returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "sin(90 deg)", 1.0, "")) {
    std::println(stderr, "angle-aware sine returned the wrong value");
    return 1;
  }
  auto mathValueIs = [&](const char* expression, double expected,
                         std::string_view unit) {
    try {
      return EvaluatesTo(context, expression, expected, unit);
    } catch (const std::exception& error) {
      std::println(stderr, "Math expression '{}' failed: {}", expression,
                   error.what());
      return false;
    }
  };
  if (!mathValueIs("abs(-2)", 2.0, "") || !mathValueIs("min(3, 2)", 2.0, "") ||
      !mathValueIs("max(3, 2)", 3.0, "") ||
      !mathValueIs("abs(-2 m)", 2.0, "m") ||
      !mathValueIs("min(3 m, 200 cm)", 2.0, "m") ||
      !mathValueIs("max(3 m, 200 cm)", 3.0, "m") ||
      !mathValueIs("sqrt(9)", 3.0, "") ||
      !mathValueIs("sqrt(9 m^2)", 3.0, "m") ||
      !mathValueIs("cbrt(8 m^3)", 2.0, "m") ||
      !mathValueIs("hypot(3 m, 4 m)", 5.0, "m") ||
      !mathValueIs("atan2(1 m, 1 m)", 45.0, "deg") ||
      !mathValueIs("exp(1.0)", std::exp(1.0), "") ||
      !mathValueIs("floor(2.9 m)", 2.0, "m") ||
      !mathValueIs("fmod(5 m, 2 m)", 1.0, "m") ||
      !mathValueIs("fmax(2 m, 3 m)", 3.0, "m") ||
      !mathValueIs("pow(3 m, 2)", 9.0, "m^2") ||
      !mathValueIs("fma(2 m, 3 m, 4 m^2)", 10.0, "m^2") ||
      !mathValueIs("copysign(2 m, -1 m)", -2.0, "m") ||
      !mathValueIs("scalbn(2 m, 2)", 8.0, "m") ||
      !mathValueIs("llround(2.4)", 2.0, "") ||
      !mathValueIs("exp(1 m / 1 m)", std::exp(1.0), "") ||
      !mathValueIs("9 m^2", 9.0, "m^2") ||
      !context.EvaluateBoolean("isfinite(1 m) && isgreater(2 m, 1 m)")) {
    std::println(stderr,
                 "convenience math functions returned incorrect results");
    return 1;
  }
  bool incompatibleMinimumRejected = false;
  try {
    context.Evaluate("min(1 m, 1 s)");
  } catch (const std::invalid_argument&) {
    incompatibleMinimumRejected = true;
  }
  if (!incompatibleMinimumRejected) {
    std::println(stderr, "minimum across incompatible dimensions was accepted");
    return 1;
  }
  for (const char* expression : {"log(1 m)", "sqrt(1 m)", "hypot(1 m, 1 s)"}) {
    bool invalidMathRejected = false;
    try {
      context.Evaluate(expression);
    } catch (const std::exception&) {
      invalidMathRejected = true;
    }
    if (!invalidMathRejected) {
      std::println(stderr,
                   "math function accepted incompatible quantity dimensions");
      return 1;
    }
  }
  if (!context.EvaluateBoolean("2 ft < 1 m")) {
    std::println(stderr,
                 "comparison across compatible units returned the wrong value");
    return 1;
  }
  bool incompatibleComparisonRejected = false;
  try {
    context.EvaluateBoolean("2 m < 3 s");
  } catch (const std::exception&) {
    incompatibleComparisonRejected = true;
  }
  if (!incompatibleComparisonRejected) {
    std::println(stderr,
                 "comparison across incompatible dimensions was accepted");
    return 1;
  }
  for (const char* expression : {"1 m / 0 m", "0 m / 0 m"}) {
    bool divisionByZeroRejected = false;
    try {
      context.Evaluate(expression);
    } catch (const std::domain_error&) {
      divisionByZeroRejected = true;
    }
    if (!divisionByZeroRejected) {
      std::println(stderr, "measurement division by zero was accepted");
      return 1;
    }
  }
  return 0;
}

int TestGeometryConstructors() {
  EvaluationContext context;
  auto length = From(1.0, units::precise::m).units();
  Pose pose;
  try {
    pose = context.EvaluatePose("Pose(3 m, 4 m, 90 deg)");
  } catch (const std::exception& error) {
    std::println(stderr, "pose constructor failed: {}", error.what());
    return 1;
  }
  context.SetVariable("pose", pose);
  auto translationFromPose =
      context.EvaluateTranslation("Translation(pose.X(), 2 ft)");
  if (std::abs(translationFromPose.X().value() - 3.0) > 1e-10 ||
      std::abs(translationFromPose.Y().value() - 0.6096) > 1e-10) {
    std::println(stderr,
                 "typed Translation conversion returned the wrong value");
    return 1;
  }
  bool invalidTranslationRejected = false;
  try {
    context.EvaluateTranslation("Translation(pose.X(), 2 s)");
  } catch (const std::exception&) {
    invalidTranslationRejected = true;
  }
  if (!invalidTranslationRejected) {
    std::println(stderr,
                 "typed Translation accepted an incompatible dimension");
    return 1;
  }
  if (!EvaluatesTo(context, "Rotation(90 deg).Radians()", 90.0, "deg") ||
      !EvaluatesTo(context, "Transform(3 ft, 4 m, 90 deg).X()", 0.9144, "m") ||
      !EvaluatesTo(context, "Transform(3 ft, 4 m, 90 deg).Y()", 4.0, "m") ||
      !EvaluatesTo(context, "Twist(3 m, 4 m, 90 deg).dx()", 3.0, "m") ||
      !EvaluatesTo(context, "Twist(3 m, 4 m, 90 deg).dy()", 4.0, "m") ||
      !EvaluatesTo(context, "Twist(3 m, 4 m, 90 deg).dtheta()", 90.0, "deg") ||
      !EvaluatesTo(context, "pose.X() + pose.Y()", 7.0, "m") ||
      !context.EvaluateBoolean("pose.X() == 3 m")) {
    std::println(stderr, "typed geometry conversion returned the wrong value");
    return 1;
  }
  if (!EvaluatesTo(context, "Pose().X()", 0.0, "m") ||
      !EvaluatesTo(context, "Translation().Y()", 0.0, "m") ||
      !EvaluatesTo(context, "Rotation().Radians()", 0.0, "rad") ||
      !EvaluatesTo(context, "Transform().X()", 0.0, "m") ||
      !EvaluatesTo(context, "Rotation(0.0, 1.0).Degrees()", 90.0, "deg") ||
      !EvaluatesTo(context, "Pose(Translation(3 m, 4 m), Rotation(90 deg)).X()",
                   3.0, "m") ||
      !EvaluatesTo(context,
                   "Transform(Translation(3 m, 4 m), Rotation(90 deg)).Y()",
                   4.0, "m") ||
      !EvaluatesTo(context, "Transform(Pose(), Pose(3 m, 4 m, 90 deg)).X()",
                   3.0, "m")) {
    std::println(stderr,
                 "geometry constructor overload returned the wrong value");
    return 1;
  }
  context.SetVariable(
      "nonfiniteLength",
      units::precise_measurement{std::numeric_limits<double>::infinity(),
                                 units::precise::m});
  for (const char* expression :
       {"Translation(1 s, 2 m).X()", "Translation(nonfiniteLength, 2 m).X()",
        "Rotation(1 s).Radians()", "Transform(1 m, 2 m, 3 s).X()",
        "Twist(1 m, 2 m, 3 s).dtheta()"}) {
    bool rejected = false;
    try {
      context.Evaluate(expression);
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected) {
      std::println(
          stderr,
          "typed geometry accepted an incompatible or non-finite quantity");
      return 1;
    }
  }
  return 0;
}

template <typename Geometry>
bool RejectsNonFiniteComponents(
    const Geometry& initial, const std::vector<Geometry>& invalidValues,
    Geometry (EvaluationContext::*evaluate)(std::string_view) const) {
  EvaluationContext context;
  context.SetVariable("shape", initial);
  for (std::size_t index = 0; index < invalidValues.size(); ++index) {
    bool rejected = false;
    try {
      context.SetVariable("shape", invalidValues[index]);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    const auto actual = (context.*evaluate)("shape");
    bool unchanged;
    if constexpr (std::is_same_v<Geometry, wpi::math::Polygon2d>) {
      unchanged = actual.Vertices() == initial.Vertices();
    } else {
      unchanged = actual == initial;
    }
    if (!rejected || !unchanged) {
      std::println(stderr,
                   "Non-finite geometry case {} was accepted or changed "
                   "the previous value",
                   index);
      return false;
    }
  }
  return true;
}

int TestNonFinitePlanarGeometryIsRejected() {
  using wpi::math::Rotation2d;
  using wpi::math::Transform2d;
  using wpi::math::Translation2d;
  using wpi::math::Twist2d;
  using wpi::units::meter_t;
  using wpi::units::radian_t;
  for (double bad : {std::numeric_limits<double>::quiet_NaN(),
                     std::numeric_limits<double>::infinity()}) {
    const meter_t invalid{bad};
    const meter_t zero{0.0};
    const Rotation2d invalidRotation{radian_t{bad}};
    if (!RejectsNonFiniteComponents(Translation2d{},
                                    std::vector{Translation2d{invalid, zero},
                                                Translation2d{zero, invalid}},
                                    &EvaluationContext::EvaluateTranslation) ||
        !RejectsNonFiniteComponents(Rotation2d{}, std::vector{invalidRotation},
                                    &EvaluationContext::EvaluateRotation) ||
        !RejectsNonFiniteComponents(
            Pose{},
            std::vector{Pose{invalid, zero, Rotation2d{}},
                        Pose{zero, invalid, Rotation2d{}},
                        Pose{zero, zero, invalidRotation}},
            &EvaluationContext::EvaluatePose) ||
        !RejectsNonFiniteComponents(
            Transform2d{},
            std::vector{Transform2d{invalid, zero, Rotation2d{}},
                        Transform2d{zero, invalid, Rotation2d{}},
                        Transform2d{zero, zero, invalidRotation}},
            &EvaluationContext::EvaluateTransform) ||
        !RejectsNonFiniteComponents(
            Twist2d{},
            std::vector{Twist2d{invalid, zero, radian_t{0.0}},
                        Twist2d{zero, invalid, radian_t{0.0}},
                        Twist2d{zero, zero, radian_t{bad}}},
            &EvaluationContext::EvaluateTwist)) {
      return 1;
    }
  }
  return 0;
}

int TestNonFiniteShapesAreRejected() {
  using wpi::math::Ellipse2d;
  using wpi::math::Polygon2d;
  using wpi::math::Rectangle2d;
  using wpi::math::Rotation2d;
  using wpi::math::Translation2d;
  using wpi::units::meter_t;
  using wpi::units::radian_t;
  const meter_t zero{0.0};
  const meter_t one{1.0};
  for (double bad : {std::numeric_limits<double>::quiet_NaN(),
                     std::numeric_limits<double>::infinity()}) {
    const meter_t invalid{bad};
    const std::array centers{Pose{invalid, zero, Rotation2d{}},
                             Pose{zero, invalid, Rotation2d{}},
                             Pose{zero, zero, Rotation2d{radian_t{bad}}}};
    std::vector<Rectangle2d> rectangles;
    std::vector<Ellipse2d> ellipses;
    for (const auto& center : centers) {
      rectangles.emplace_back(center, one, one);
      ellipses.emplace_back(center, one, one);
    }
    rectangles.emplace_back(Pose{}, invalid, one);
    rectangles.emplace_back(Pose{}, one, invalid);
    ellipses.emplace_back(Pose{}, invalid, one);
    ellipses.emplace_back(Pose{}, one, invalid);
    if (!RejectsNonFiniteComponents(Rectangle2d{Pose{}, one, one}, rectangles,
                                    &EvaluationContext::EvaluateRectangle) ||
        !RejectsNonFiniteComponents(Ellipse2d{Pose{}, one, one}, ellipses,
                                    &EvaluationContext::EvaluateEllipse) ||
        !RejectsNonFiniteComponents(
            Polygon2d{std::vector{Translation2d{zero, zero}}},
            std::vector{Polygon2d{std::vector{Translation2d{zero, zero},
                                              Translation2d{invalid, zero}}},
                        Polygon2d{std::vector{Translation2d{zero, zero},
                                              Translation2d{zero, invalid}}}},
            &EvaluationContext::EvaluatePolygon)) {
      return 1;
    }
  }
  return 0;
}

int TestTypedGeometryEvaluationRejectsOverflow() {
  EvaluationContext context;
  for (const auto* source : {"Translation(1e308 m, 1 m) * 2",
                             "(Translation(1e308 m, 1 m) * 2) - "
                             "(Translation(1e308 m, 1 m) * 2)"}) {
    bool rejected = false;
    try {
      context.EvaluateTranslation(source);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    const auto analysis = context.Analyze(source);
    if (!rejected || !analysis.diagnostic || analysis.value) {
      std::println(stderr, "Typed evaluation or analysis accepted '{}'",
                   source);
      return 1;
    }
  }
  return 0;
}

int TestNonFiniteGeometryDefinitionsAreRejectedAtomically() {
  EvaluationContext context;
  context.SetVariables({Variable("existing-id", "", "distance", "2 m")});
  try {
    context.SetVariables(
        {Variable("bad-id", "", "shape", "Translation(1e308 m, 1 m) * 2")});
  } catch (const wpilib::expression::VariableEvaluationError&) {
    return !EvaluatesTo(context, "distance", 2.0, "m");
  }
  std::println(stderr, "Non-finite geometry definition was accepted");
  return 1;
}

int TestGeometryOperations() {
  EvaluationContext context;
  auto length = From(1.0, units::precise::m).units();
  auto pose = context.EvaluatePose("Pose(3 m, 4 m, 90 deg)");
  context.SetVariable("pose", pose);
  context.SetVariable(
      "nonfiniteLength",
      units::precise_measurement{std::numeric_limits<double>::infinity(),
                                 units::precise::m});
  auto origin = context.EvaluatePose("Pose(0 m, 0 m, 0 deg)");
  context.SetVariable("origin", origin);
  auto rotation = context.EvaluateRotation("Rotation(90 deg)");
  context.SetVariable("rotation", rotation);
  if (!EvaluatesTo(context, "pose.X()", 3.0, "m")) {
    std::println(stderr, "Pose::X returned the wrong value");
    return 1;
  }

  auto relativePose =
      context.EvaluatePose("pose.RotateBy(rotation).RelativeTo(origin)");
  if (std::abs(relativePose.X().value() + 4.0) > 1e-10 ||
      std::abs(relativePose.Y().value() - 3.0) > 1e-10) {
    std::println(stderr,
                 "WPILib pose method chain returned the wrong translation");
    return 1;
  }

  auto translation = context.EvaluateTranslation("Translation(3 m, 4 m)");
  auto otherTranslation = context.EvaluateTranslation("Translation(0 m, 0 m)");
  context.SetVariable("translation", translation);
  context.SetVariable("other", otherTranslation);
  context.SetVariable(
      "target_points",
      wpi::math::Polygon2d{std::vector<wpi::math::Translation2d>{
          wpi::math::Translation2d{wpi::units::meter_t{0.0},
                                   wpi::units::meter_t{0.0}},
          wpi::math::Translation2d{wpi::units::meter_t{3.0},
                                   wpi::units::meter_t{4.0}}}});
  if (!EvaluatesTo(context, "translation.Distance(other)", 5.0, "m") ||
      !EvaluatesTo(context, "translation.Norm()", 5.0, "m") ||
      !EvaluatesTo(context, "translation.Y()", 4.0, "m") ||
      !EvaluatesTo(context, "target_points[1].Y()", 4.0, "m") ||
      !EvaluatesTo(context, "Translation(2 m, 4 m).Nearest(target_points).X()",
                   3.0, "m")) {
    std::println(stderr, "Translation::Distance returned the wrong value");
    return 1;
  }
  bool arrayIndexRejected = false;
  try {
    context.Evaluate("target_points[2].X()");
  } catch (const std::out_of_range&) {
    arrayIndexRejected = true;
  }
  if (!arrayIndexRejected) {
    std::println(stderr, "out-of-range translation array index was accepted");
    return 1;
  }

  if (!EvaluatesTo(context, "translation.SquaredNorm()", 25.0, "m^2") ||
      !EvaluatesTo(context, "translation.SquaredDistance(other)", 25.0,
                   "m^2") ||
      !EvaluatesTo(context, "translation.Dot(Translation(2 m, 1 m))", 10.0,
                   "m^2") ||
      !EvaluatesTo(context, "translation.Cross(Translation(2 m, 1 m))", -(5.0),
                   "m^2") ||
      !EvaluatesTo(context, "Translation(2 m, Rotation(90 deg)).Y()", 2.0,
                   "m") ||
      !EvaluatesTo(context, "Translation(0 m, 1 m).Angle().Degrees()", 90.0,
                   "deg") ||
      !EvaluatesTo(context,
                   "Translation(2 m, 0 m).RotateAround(Translation(1 m, 0 m), "
                   "rotation).Y()",
                   1.0, "m") ||
      !EvaluatesTo(context,
                   "Pose(2 m, 0 m, 0 deg).RotateAround(Translation(1 m, 0 m), "
                   "rotation).Y()",
                   1.0, "m")) {
    std::println(stderr,
                 "translation or pose operation returned the wrong value");
    return 1;
  }
  bool undefinedAngleRejected = false;
  try {
    context.EvaluateRotation("Translation().Angle()");
  } catch (const std::exception&) {
    undefinedAngleRejected = true;
  }
  if (!undefinedAngleRejected) {
    std::println(stderr, "undefined translation angle was accepted");
    return 1;
  }
  context.SetVariable("factor",
                      units::precise_measurement{2.0, units::precise::one});
  context.SetVariable(
      "nonfiniteFactor",
      units::precise_measurement{std::numeric_limits<double>::infinity(),
                                 units::precise::one});
  if (!EvaluatesTo(context, "(translation + Translation(1 m, 2 m)).X()", 4.0,
                   "m") ||
      !EvaluatesTo(context, "(translation - Translation(1 m, 2 m)).Y()", 2.0,
                   "m") ||
      !EvaluatesTo(context, "(-translation).X()", -(3.0), "m") ||
      !EvaluatesTo(context, "(translation * factor).X()", 6.0, "m") ||
      !EvaluatesTo(context, "(translation * 2).X()", 6.0, "m") ||
      !EvaluatesTo(context, "(translation / 2.0).Y()", 2.0, "m") ||
      !EvaluatesTo(context, "(translation / factor).Y()", 2.0, "m") ||
      !EvaluatesTo(context, "(Rotation(60 deg) - Rotation(30 deg)).Degrees()",
                   30.0, "deg") ||
      !EvaluatesTo(context, "(Rotation(60 deg) + Rotation(30 deg)).Degrees()",
                   90.0, "deg") ||
      !EvaluatesTo(context, "(Rotation(60 deg) * factor).Degrees()", 120.0,
                   "deg") ||
      !EvaluatesTo(context, "(rotation / 2.0).Degrees()", 45.0, "deg") ||
      !EvaluatesTo(context, "(-rotation).Degrees()", -(90.0), "deg") ||
      !EvaluatesTo(context, "(Pose() + Transform(2 m, 0 m, 0 deg)).X()", 2.0,
                   "m") ||
      !EvaluatesTo(context, "(pose - origin).X()", 3.0, "m") ||
      !EvaluatesTo(context, "(pose * 2.0).X()", 6.0, "m") ||
      !EvaluatesTo(context, "(pose / factor).X()", 1.5, "m") ||
      !EvaluatesTo(context, "(Transform(2 m, 0 m, 0 deg) * 2.0).X()", 4.0,
                   "m") ||
      !EvaluatesTo(context, "(Transform(2 m, 0 m, 0 deg) / factor).X()", 1.0,
                   "m") ||
      !EvaluatesTo(
          context,
          "(Transform(2 m, 0 m, 0 deg) + Transform(1 m, 0 m, 0 deg)).X()", 3.0,
          "m") ||
      !EvaluatesTo(context, "(Twist(2 m, 0 m, 0 deg) * factor).dx()", 4.0,
                   "m") ||
      !context.EvaluateBoolean(
          "Translation(1 m, 2 m) == Translation(1 m, 2 m)") ||
      !context.EvaluateBoolean("Rotation(0 deg) != Rotation(90 deg)") ||
      !context.EvaluateBoolean("Pose() == Pose()") ||
      !context.EvaluateBoolean("Transform() == Transform()") ||
      !context.EvaluateBoolean(
          "Twist(0 m, 0 m, 0 deg) == Twist(0 m, 0 m, 0 deg)") ||
      !context.EvaluateBoolean("Pose() != Pose(1 m, 0 m, 0 deg)") ||
      !context.EvaluateBoolean("Transform() != Transform(1 m, 0 m, 0 deg)") ||
      !context.EvaluateBoolean(
          "Twist(0 m, 0 m, 0 deg) != Twist(1 m, 0 m, 0 deg)") ||
      !context.EvaluateBoolean("Twist() == Twist(0 m, 0 m, 0 deg)") ||
      !EvaluatesTo(context, "Pose(1 m, 2 m, rotation).Rotation().Degrees()",
                   90.0, "deg") ||
      !EvaluatesTo(context,
                   "Transform(1 m, 2 m, rotation).Rotation().Degrees()", 90.0,
                   "deg") ||
      !EvaluatesTo(context,
                   "translation.Nearest([Translation(9 m, 9 m), Translation(4 "
                   "m, 4 m)]).X()",
                   4.0, "m") ||
      !EvaluatesTo(
          context,
          "origin.Nearest([Pose(5 m, 0 m, 0 deg), Pose(1 m, 0 m, 0 deg)]).X()",
          1.0, "m") ||
      !EvaluatesTo(context,
                   "origin.Nearest([Pose(1 m, 0 m, 90 deg), Pose(1 m, 0 m, 0 "
                   "deg)]).Rotation().Degrees()",
                   0.0, "deg")) {
    std::println(stderr,
                 "geometry arithmetic or equality returned the wrong value");
    return 1;
  }
  for (const char* expression :
       {"(translation * 1 m).X()", "(translation / 0.0).X()",
        "(translation / nonfiniteLength).X()",
        "(translation * nonfiniteFactor).X()", "translation.Nearest([]).X()",
        "origin.Nearest([Translation()]).X()",
        "translation.Nearest([eval(\"1\")]).X()"}) {
    bool rejected = false;
    try {
      context.Evaluate(expression);
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected) {
      std::println(stderr, "invalid geometry scalar was accepted");
      return 1;
    }
  }

  bool invalidGeometryRejected = false;
  try {
    context.EvaluatePose("Pose(3 s, 4 m, 90 deg)");
  } catch (const std::exception&) {
    invalidGeometryRejected = true;
  }
  if (!invalidGeometryRejected || context.EvaluatePose("pose") != pose) {
    std::println(
        stderr, "invalid geometry input was accepted or corrupted the context");
    return 1;
  }
  return 0;
}

int TestShapes() {
  EvaluationContext context;
  if (wpilib::expression::RenameQualifiedVariableReferences(
          "field .  width + 2 m + other.field.width ", "field.width", "span") !=
      "field .  span + 2 m + other.field.width ") {
    std::println(stderr, "qualified rename did not preserve source");
    return 1;
  }
  if (wpilib::expression::RenameQualifiedVariableReferences(
          "1e3 + .5E-2 + e3 + R\"(e3)\" + other.e3", "e3", "count") !=
      "1e3 + .5E-2 + count + R\"(e3)\" + other.e3") {
    std::println(stderr, "qualified rename changed a literal or member");
    return 1;
  }
  if (wpilib::expression::RenameQualifiedVariableReferences(
          "field::width + field.width.X() + field.width() + field.widthSuffix "
          "+ \"field.width\"",
          "field.width", "span") !=
      "field::span + field.span.X() + field.width() + field.widthSuffix + "
      "\"field.width\"") {
    std::println(
        stderr,
        "qualified rename changed a function, string, or unrelated name");
    return 1;
  }
  auto polygon = context.EvaluatePolygon(
      "[Translation(0 m, 0 m), Translation(1 m, 0 m), Translation(0 m, 1 m)]");
  if (polygon.Size() != 3 || polygon.At(1).X().value() != 1.0) {
    std::println(stderr, "polygon expression returned the wrong vertices");
    return 1;
  }
  context.SetVariable("polygon", polygon);
  if (context.EvaluatePolygon("polygon").Size() != 3) {
    std::println(stderr, "polygon variable did not evaluate");
    return 1;
  }
  try {
    context.EvaluatePolygon("[Translation(), 1]");
    std::println(stderr, "invalid polygon expression was accepted");
    return 1;
  } catch (const std::exception&) {
  }
  if (!context.EvaluateBoolean(
          "Rectangle(Pose(), 4 m, 2 m).Contains(Translation(1 m, 0 m))") ||
      !context.EvaluateBoolean(
          "Ellipse(Pose(), 2 m, 1 m).Intersects(Translation(2 m, 0 m))") ||
      !EvaluatesTo(context, "Rectangle(Pose(), 4 m, 2 m).XWidth()", 4.0, "m") ||
      !EvaluatesTo(context,
                   "Ellipse(Pose(), 2 m, 1 m).Distance(Translation(3 m, 0 m))",
                   1.0, "m", 1e-8)) {
    std::println(stderr,
                 "rectangle or ellipse binding returned the wrong value");
    return 1;
  }

  EvaluationContext shapes;
  shapes.SetVariables({
      Variable("rect-id", "", "rect", "Rectangle(Pose(), 4 m, 2 m)"),
      Variable("ellipse-id", "", "ellipse", "Ellipse(Pose(), 2 m, 1 m)"),
      Variable("focus-id", "", "focus", "ellipse.FocalPoints()[0]"),
  });
  auto rectangle = shapes.EvaluateRectangle("rect");
  auto ellipse = shapes.EvaluateEllipse("ellipse");
  shapes.SetVariable("otherRect", rectangle);
  shapes.SetVariable("otherEllipse", ellipse);
  if (!shapes.EvaluateBoolean("rect == otherRect") ||
      !shapes.EvaluateBoolean("ellipse == otherEllipse") ||
      !shapes.EvaluateBoolean("rect != Rectangle(Pose(), 2 m, 2 m)") ||
      !shapes.EvaluateBoolean("ellipse != Ellipse(Pose(), 1 m, 1 m)") ||
      !shapes.EvaluateBoolean("rect.Intersects(Translation(2 m, 0 m))") ||
      !shapes.EvaluateBoolean("ellipse.Contains(Translation(1 m, 0 m))") ||
      !EvaluatesTo(shapes, "rect.YWidth()", 2.0, "m") ||
      !EvaluatesTo(shapes, "ellipse.XSemiAxis()", 2.0, "m") ||
      !EvaluatesTo(shapes, "ellipse.YSemiAxis()", 1.0, "m") ||
      !EvaluatesTo(shapes, "focus.X()", -(std::sqrt(3.0)), "m") ||
      !EvaluatesTo(shapes, "ellipse.FocalPoints()[1].X()", std::sqrt(3.0),
                   "m") ||
      !EvaluatesTo(shapes, "rect.Nearest(Translation(3 m, 0 m)).X()", 2.0,
                   "m") ||
      !EvaluatesTo(shapes, "ellipse.Nearest(Translation(3 m, 0 m)).X()", 2.0,
                   "m", 1e-8) ||
      !EvaluatesTo(shapes, "rect.Distance(Translation(3 m, 0 m))", 1.0, "m") ||
      !EvaluatesTo(shapes,
                   "rect.TransformBy(Transform(1 m, 0 m, 0 deg)).Center().X()",
                   1.0, "m") ||
      !EvaluatesTo(
          shapes,
          "ellipse.TransformBy(Transform(1 m, 0 m, 0 deg)).Center().X()", 1.0,
          "m") ||
      !EvaluatesTo(shapes,
                   "rect.RotateBy(Rotation(90 deg)).Rotation().Degrees()", 90.0,
                   "deg") ||
      !EvaluatesTo(shapes,
                   "ellipse.RotateBy(Rotation(90 deg)).Rotation().Degrees()",
                   90.0, "deg") ||
      !EvaluatesTo(shapes,
                   "Rectangle(Translation(0 m, 0 m), Translation(4 m, 2 "
                   "m)).Center().X()",
                   2.0, "m") ||
      !EvaluatesTo(shapes, "Ellipse(Translation(0 m, 0 m), 2.0).YSemiAxis()",
                   2.0, "m") ||
      !EvaluatesTo(shapes, "Ellipse(Translation(0 m, 0 m), 2 ft).YSemiAxis()",
                   0.6096, "m")) {
    std::println(
        stderr,
        "shape method, constructor, or setup binding returned the wrong value");
    return 1;
  }
  for (const char* expression :
       {"rect.FocalPoints()[0].X()", "ellipse.FocalPoints()[2].X()",
        "ellipse.FocalPoints()[-1].X()",
        "ellipse.FocalPoints()[eval(\"0\")].X()",
        "Rectangle(Pose(), 4 s, 2 m).XWidth()",
        "Ellipse(Pose(), 0 m, 1 m).XSemiAxis()"}) {
    bool rejected = false;
    try {
      shapes.Evaluate(expression);
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected) {
      std::println(stderr, "invalid shape expression was accepted");
      return 1;
    }
  }

  return 0;
}

int TestImplicitMultiplication() {
  EvaluationContext context;
  context.SetSetupVariables(std::vector<wpilib::expression::SetupVariable>{
      {"scale-id", "scale", "2"}, {"width-id", "width", "3"}});
  return !(EvaluatesTo(context, "scale width", 6.0, "") &&
           EvaluatesTo(context, "2width", 6.0, "") &&
           EvaluatesTo(context, "(scale + 1) width", 9.0, "") &&
           EvaluatesTo(context, "(scale + 1)2", 6.0, "") &&
           EvaluatesTo(context, "2(scale + 1)", 6.0, "") &&
           EvaluatesTo(context, "abs(-2)(width)", 6.0, ""));
}

int TestImplicitMultiplicationPrecedence() {
  EvaluationContext context;
  context.SetSetupVariables(std::vector<wpilib::expression::SetupVariable>{
      {"scale-id", "scale", "2"}, {"width-id", "width", "3"}});
  return !(EvaluatesTo(context, "scale/3 m", 2.0 / 3.0, "1/m") &&
           EvaluatesTo(context, "2/3 m", 2.0 / 3.0, "m") &&
           EvaluatesTo(context, "-2/3 m", -2.0 / 3.0, "m") &&
           EvaluatesTo(context, "2/3(m + m)", 4.0 / 3.0, "m") &&
           EvaluatesTo(context, "12 / scale width", 2.0, "") &&
           EvaluatesTo(context, "scale width^2", 18.0, ""));
}

int TestImplicitMultiplicationUnits() {
  EvaluationContext context;
  context.SetSetupVariables(std::vector<wpilib::expression::SetupVariable>{
      {"scale-id", "scale", "2"}});
  return !(
      EvaluatesTo(context, "Pose(scale m, 4.719 m, 0 rad).X()", 2.0, "m") &&
      EvaluatesTo(context, "scale m/s^2", 2.0, "m/s^2") &&
      EvaluatesTo(context, "(scale + 1) m", 3.0, "m"));
}

int TestImplicitMultiplicationRename() {
  using wpilib::expression::RenameSetupVariable;
  using wpilib::expression::SetupVariable;
  const std::vector<SetupVariable> variables{
      {"area-id", "area", "2width m * width m"},
      {"width-id", "width", "3"},
  };
  auto renamed = RenameSetupVariable(variables, "width-id", "e3");
  if (renamed[0].initializer != "2 e3 m * e3 m") {
    std::println(stderr, "renaming a multiplied variable produced '{}'",
                 renamed[0].initializer);
    return 1;
  }
  EvaluationContext context;
  context.SetSetupVariables(renamed);
  return !EvaluatesTo(context, "area", 18.0, "m^2");
}

struct TestCase {
  std::string_view name;
  int (*run)();
};

constexpr TestCase tests[]{
    {"namespace_values_evaluate", TestNamespaceValuesEvaluate},
    {"namespace_mutations_rejected", TestNamespaceMutationsAreRejected},
    {"namespace_definitions_reject_invalid_paths",
     TestNamespaceDefinitionsRejectInvalidPaths},
    {"namespace_snapshots_are_isolated", TestNamespaceSnapshotsAreIsolated},
    {"namespace_geometry_type_is_stable",
     TestNamespaceGeometryVariableTypeIsStable},
    {"variable_definition_dependency_order",
     TestVariableDefinitionsEvaluateInDependencyOrder},
    {"method_argument_dependencies", TestMethodArgumentDependencies},
    {"method_argument_rename", TestMethodArgumentRename},
    {"literal_waypoint_pose_edits", TestLiteralWaypointPoseEdits},
    {"variable_waypoint_pose_edit_rejected",
     TestVariableWaypointPoseEditIsRejected},
    {"waypoint_pose_edit_preserves_variable",
     TestWaypointPoseEditPreservesVariableComponent},
    {"waypoint_pose_edit_preserves_other_components",
     TestWaypointPoseEditPreservesOtherComponents},
    {"invalid_waypoint_pose_edit_rejected",
     TestInvalidWaypointPoseEditIsRejected},
    {"rectangle_geometry_edit_preserves_variable",
     TestRectangleGeometryEditPreservesVariable},
    {"geometry_offset_variable_plus_literal", TestVariablePlusLiteralOffset},
    {"geometry_offset_literal_plus_variable", TestLiteralPlusVariableOffset},
    {"geometry_offset_variable_minus_literal", TestVariableMinusLiteralOffset},
    {"geometry_offset_literal_minus_variable", TestLiteralMinusVariableOffset},
    {"geometry_edit_avoids_added_parentheses",
     TestGeometryEditsAvoidAddedParentheses},
    {"geometry_edit_preserves_existing_parentheses",
     TestGeometryEditsPreserveExistingParentheses},
    {"geometry_offset_negative_avoids_added_parentheses",
     TestGeometryNegativeOffsetsAvoidAddedParentheses},
    {"geometry_offset_operator_changes_across_zero",
     TestGeometryOffsetChangesOperatorAcrossZero},
    {"geometry_offset_units_and_namespaces",
     TestGeometryOffsetsUseUnitsAndNamespaces},
    {"geometry_offset_ambiguous_locked",
     TestAmbiguousGeometryOffsetsStayLocked},
    {"circle_radius_geometry_edit", TestCircleRadiusGeometryEdit},
    {"flat_rectangle_constructor_edits",
     TestFlatRectangleConstructorsAndEditing},
    {"flat_ellipse_constructor_edits", TestFlatEllipseConstructorsAndEditing},
    {"regular_polygon_inscribed_circle", TestRegularPolygonInscribedCircle},
    {"regular_polygon_circumscribed_circle",
     TestRegularPolygonCircumscribedCircle},
    {"regular_polygon_geometry_edits", TestRegularPolygonGeometryEdits},
    {"flat_regular_polygon_constructor_edits",
     TestFlatRegularPolygonConstructorAndEditing},
    {"regular_polygon_maximum_vertices", TestRegularPolygonMaximumVertexCount},
    {"regular_polygon_invalid_parameters",
     TestRegularPolygonRejectsInvalidParameters},
    {"locked_circle_retains_representation",
     TestLockedCircleRetainsRepresentation},
    {"rectangle_corner_geometry_edit", TestRectangleCornerGeometryEdit},
    {"polygon_geometry_edit_preserves_vertices",
     TestPolygonGeometryEditPreservesOtherVertices},
    {"polygon_batch_mixed_edits_preserve_source",
     TestPolygonBatchMixedEditsPreserveSource},
    {"polygon_batch_offsets_retain_dependencies",
     TestPolygonBatchOffsetsRetainVariableDependencies},
    {"polygon_batch_rejects_locked_component",
     TestPolygonBatchRejectsLockedComponent},
    {"polygon_insert_first_edge", TestInsertPolygonVertexOnFirstEdge},
    {"polygon_insert_closing_edge", TestInsertPolygonVertexOnClosingEdge},
    {"polygon_insert_invalid", TestInvalidPolygonVertexInsertion},
    {"polygon_remove_preserves_source",
     TestRemovePolygonVertexPreservesRemainingSource},
    {"polygon_remove_invalid", TestInvalidPolygonVertexRemoval},
    {"polar_translation_geometry_locked", TestPolarTranslationGeometryIsLocked},
    {"geometry_constructor_parameter_names",
     TestGeometryConstructorParameterNames},
    {"nested_pose_geometry_heading_edit", TestNestedPoseGeometryHeadingEdit},
    {"planar_angle_only_constructors", TestPlanarAngleOnlyConstructors},
    {"planar_rotation_only_constructors", TestPlanarRotationOnlyConstructors},
    {"planar_length_pair_constructors", TestPlanarLengthPairConstructors},
    {"planar_translation_only_constructors",
     TestPlanarTranslationOnlyConstructors},
    {"planar_translation_angle_constructors",
     TestPlanarTranslationAngleConstructors},
    {"planar_explicit_rotation_constructors",
     TestPlanarExplicitRotationConstructors},
    {"planar_constructor_invalid_dimensions",
     TestPlanarConstructorsRejectInvalidDimensions},
    {"planar_shorthand_constructor_metadata",
     TestPlanarShorthandConstructorMetadata},
    {"planar_heading_shorthand_geometry_edits",
     TestPlanarShorthandGeometryEdits},
    {"planar_translation_shorthand_geometry_edits",
     TestPlanarTranslationShorthandGeometryEdits},
    {"planar_translation_angle_geometry_edit",
     TestPlanarTranslationAngleGeometryEdit},
    {"twist_geometry_edit", TestTwistGeometryEdit},
    {"invalid_geometry_edits_rejected", TestInvalidGeometryEditsAreRejected},
    {"draft_analysis_value_dependencies",
     TestDraftAnalysisReportsValueAndDependencies},
    {"draft_analysis_incomplete", TestIncompleteDraftAnalysis},
    {"draft_analysis_rejects_mutation", TestDraftAnalysisRejectsMutation},
    {"expression_metadata_registered_overloads",
     TestExpressionMetadataUsesRegisteredOverloads},
    {"builtin_pi_variable_definition", TestBuiltinPiInVariableDefinition},
    {"project_variable_cannot_override_builtin_pi",
     TestProjectVariableCannotOverrideBuiltinPi},
    {"namespace_cannot_override_builtin_pi",
     TestNamespaceCannotOverrideBuiltinPi},
    {"namespace_roots_reject_language_globals",
     TestNamespaceRootsCannotOverrideLanguageGlobals},
    {"nested_namespaces_allow_reserved_names",
     TestNestedNamespacesMayUseReservedNames},
    {"expression_metadata_readable_geometry_types",
     TestExpressionMetadataUsesReadableGeometryTypes},
    {"expression_metadata_aliased_overloads",
     TestExpressionMetadataUsesAliasedOverloads},
    {"draft_analysis_geometry", TestDraftAnalysisReportsGeometry},
    {"draft_analysis_boolean", TestDraftAnalysisReportsBoolean},
    {"draft_analysis_invalid_syntax", TestDraftAnalysisReportsInvalidSyntax},
    {"draft_analysis_dimension_error", TestDraftAnalysisReportsDimensionError},
    {"draft_analysis_incomplete_call", TestIncompleteCallDraftAnalysis},
    {"draft_analysis_incomplete_array", TestIncompleteArrayDraftAnalysis},
    {"setup_variable_expression_kinds",
     TestSetupVariablesEvaluateExpressionKinds},
    {"namespaced_geometry_definitions", TestNamespacedGeometryDefinitions},
    {"variable_definition_replacement_is_atomic",
     TestVariableDefinitionReplacementIsAtomic},
    {"quantity_dimension_is_preserved",
     TestQuantityDimensionIsPreservedAcrossUpdates},
    {"variable_dependency_cycles_are_rejected",
     TestVariableDependencyCyclesAreRejected},
    {"unsupported_variable_values_are_rejected",
     TestUnsupportedVariableValuesAreRejected},
    {"variable_initializers_are_read_only",
     TestVariableInitializersAreReadOnly},
    {"reserved_variable_names_are_rejected",
     TestReservedVariableNamesAreRejected},
    {"geometry_method_names_cannot_be_variables",
     TestGeometryMethodNamesCannotBeVariables},
    {"variable_set_replacement_removes_old_variables",
     TestVariableSetReplacementRemovesPreviousVariables},
    {"unordered_setup", TestUnorderedSetup},
    {"variable_reference_rename_preserves_source",
     TestVariableReferenceRenamePreservesSource},
    {"variable_rename_rejects_incomplete",
     TestVariableRenameRejectsIncompleteExpression},
    {"qualified_variable_rename_rejects_incomplete",
     TestQualifiedVariableRenameRejectsIncompleteExpression},
    {"variable_rename_rejects_invalid_syntax",
     TestVariableRenameRejectsInvalidSyntax},
    {"variable_reference_rename_rejects_invalid_names",
     TestVariableReferenceRenameRejectsInvalidNames},
    {"setup_variable_dependency_graph_tracks_updates",
     TestSetupVariableDependencyGraphTracksUpdates},
    {"setup_variable_rename_preserves_dependents",
     TestSetupVariableRenamePreservesDependentExpressions},
    {"setup_variable_rename_rejects_collisions",
     TestSetupVariableRenameRejectsNameCollisions},
    {"setup_variables_reject_cycles", TestSetupVariablesRejectCycles},
    {"setup_variables_reject_unknown_references",
     TestSetupVariablesRejectUnknownReferencesAndStatements},
    {"setup_variables_reject_reserved_names",
     TestSetupVariablesRejectReservedNames},
    {"setup_variables_reject_unsupported_values",
     TestSetupVariablesRejectUnsupportedValues},
    {"setup_variables_reject_duplicate_ids",
     TestSetupVariablesRejectDuplicateIds},
    {"setup_variables_reject_duplicate_names",
     TestSetupVariablesRejectDuplicateNames},
    {"setup_variable_dimension_error_identifies_expression",
     TestSetupVariableDimensionErrorIdentifiesExpression},
    {"empty_setup_clears_context_copy",
     TestEmptySetupClearsContextWithoutAffectingCopy},
    {"variable_references_and_rename", TestVariableReferencesAndRename},
    {"variable_dependency_graph_refreshes",
     TestVariableDependencyGraphRefreshesOnDefinitionUpdate},
    {"quantity_dimension_persists",
     TestQuantityDimensionPersistsAcrossDefinitionUpdates},
    {"geometry_variable_type_persists",
     TestGeometryVariableTypePersistsAcrossDefinitionReload},
    {"setup_replacement_many_expressions",
     TestSetupReplacementWithManyExpressions},
    {"arithmetic_and_variables", TestArithmeticAndVariables},
    {"read_only_expressions", TestReadOnlyExpressions},
    {"error_messages", TestErrorMessages},
    {"context_copies", TestContextCopies},
    {"unit_expressions", TestUnitExpressions},
    {"implicit_multiplication", TestImplicitMultiplication},
    {"implicit_multiplication_precedence",
     TestImplicitMultiplicationPrecedence},
    {"implicit_multiplication_units", TestImplicitMultiplicationUnits},
    {"implicit_multiplication_rename", TestImplicitMultiplicationRename},
    {"identifiers", TestIdentifiers},
    {"measurement_math", TestMeasurementMath},
    {"geometry_constructors", TestGeometryConstructors},
    {"nonfinite_planar_geometry_rejected",
     TestNonFinitePlanarGeometryIsRejected},
    {"nonfinite_shapes_rejected", TestNonFiniteShapesAreRejected},
    {"typed_geometry_evaluation_rejects_overflow",
     TestTypedGeometryEvaluationRejectsOverflow},
    {"nonfinite_geometry_definition_rejected",
     TestNonFiniteGeometryDefinitionsAreRejectedAtomically},
    {"geometry_operations", TestGeometryOperations},
    {"shapes", TestShapes},
};

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  if (argc > 2) {
    std::println(stderr, "Usage: wpilib_expression_test [case]");
    return 2;
  }
  bool found = false;
  for (const auto& test : tests) {
    if (argc == 2 && test.name != argv[1]) {
      continue;
    }
    found = true;
    try {
      if (test.run() != 0) {
        std::println(stderr, "Test failed: {}", test.name);
        return 1;
      }
    } catch (const std::exception& error) {
      std::println(stderr, "Test {} threw: {}", test.name, error.what());
      return 1;
    } catch (...) {
      std::println(stderr, "Test {} threw a non-standard exception", test.name);
      return 1;
    }
  }
  if (!found) {
    std::println(stderr, "Unknown test case: {}", argv[1]);
    return 2;
  }
  return 0;
}
