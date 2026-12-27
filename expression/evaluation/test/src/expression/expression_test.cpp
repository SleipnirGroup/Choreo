// Copyright (c) Choreo contributors

#include "choreo/expression/evaluation/expression.hpp"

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
#include <wpi/units/dimensionless.hpp>
#include <wpi/units/length.hpp>

#include "choreo/expression/evaluation/variable_document.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

using wpilib::expression::Error;
using wpilib::expression::error_message;
using wpilib::expression::evaluate_variable_document;
using wpilib::expression::EvaluationContext;
using wpilib::expression::from;
using wpilib::expression::in;
using wpilib::expression::try_as;
using wpilib::expression::VariableDefinition;
using wpilib::expression::VariableDocumentDiagnostic;
using wpilib::expression::VariableType;
using Pose = wpi::math::Pose2d;

namespace {

bool evaluates_to(const EvaluationContext& context, std::string_view expression,
                  double expected, std::string_view unit,
                  double tolerance = 1e-10) {
  auto parsed_unit = unit.empty() ? units::precise::one
                                  : units::unit_from_string(std::string(unit));
  auto result = context.evaluate(expression, parsed_unit);
  auto converted =
      unit.empty() ? std::expected<double, Error>{result.value() *
                                                  result.units().multiplier()}
                   : in(result, parsed_unit);
  if (!converted) {
    std::println(stderr, "Conversion failed: {}",
                 error_message(converted.error()));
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

VariableDefinition variable(std::string id, std::string namespace_path,
                            std::string name, std::string expression) {
  return {std::move(id), std::move(namespace_path), std::move(name),
          std::move(expression)};
}

std::vector<VariableDefinition> get_definitions(
    const EvaluationContext& context) {
  std::vector<VariableDefinition> result;
  for (const auto& variable : context.get_variables()) {
    result.push_back(variable.definition);
  }
  return result;
}

EvaluationContext make_namespace_context() {
  EvaluationContext setup;
  setup.set_variable("target",
                     Pose{wpi::units::meter_t{4.0}, wpi::units::meter_t{4.0},
                          wpi::math::Rotation2d{}});
  setup.set_variables({
      variable("origin-id", "field", "origin", "Pose(1 m, 0 m, 0 deg)"),
      variable("distance-id", "field", "distance", "2 m"),
      variable("length-id", "field.deep.more", "length", "2 ft"),
      variable("goal-id", "field.deep", "goal",
               "Pose(field.deep.more.length, 0 m, 0 deg)"),
      variable("x-id", "field.deep", "X", "field.deep.more.length * 2"),
      variable("region-id", "field.deep", "region",
               "Rectangle(Pose(), 4 m, 2 m)"),
      variable("legacy-id", "field.deep.legacy", "m", "3 m"),
      variable("result-id", "", "result", "field.origin.X()"),
  });
  return setup;
}

int test_namespace_values_evaluate() {
  auto setup = make_namespace_context();

  if (!evaluates_to(setup, "field.origin.X() + field.distance", 3.0, "m") ||
      !evaluates_to(setup, "result", 1.0, "m") ||
      !evaluates_to(setup, "field.deep.goal.X()", 2.0, "ft") ||
      !evaluates_to(setup, "field.deep.more.length", 2.0, "ft") ||
      !evaluates_to(setup, "field.deep.legacy.m", 3.0, "m") ||
      !evaluates_to(setup, "field.deep.X", 4.0, "ft") ||
      std::abs(setup.evaluate_pose("field.origin").X().value() - 1.0) > 1e-10 ||
      !setup.evaluate_boolean(
          "field.deep.region.Contains(Translation(1 m, 0 m))")) {
    std::println(stderr, "namespace values returned the wrong result");
    return 1;
  }
  if (!evaluates_to(setup, "field.origin.Translation().Norm()", 1.0, "m") ||
      !evaluates_to(setup, "field.origin.Translation().SquaredNorm()", 1.0,
                    "m^2") ||
      !evaluates_to(setup, "field.origin.Distance(Pose(4 m, 4 m, 90 deg))", 5.0,
                    "m") ||
      !evaluates_to(setup, "field.origin.Distance(target)", 5.0, "m") ||
      !evaluates_to(setup, "field.origin.Distance(Pose(1 m, 0 m, 180 deg))",
                    0.0, "m")) {
    std::println(stderr, "pose distance or norm returned the wrong value");
    return 1;
  }
  return 0;
}

int test_namespace_mutations_are_rejected() {
  auto setup = make_namespace_context();
  for (const char* expression :
       {"field.origin = Pose()", "field.deep.more.length = 5 m",
        "field.deep.more.missing", "field.deep.more = 3 m"}) {
    bool rejected = false;
    try {
      setup.evaluate(expression);
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected ||
        !evaluates_to(setup, "field.deep.more.length", 2.0, "ft")) {
      std::println(stderr, "namespace mutation or missing member was accepted");
      return 1;
    }
  }
  return 0;
}

int test_namespace_definitions_reject_invalid_paths() {
  auto setup = make_namespace_context();
  for (const char* expression : {"eval(\"1\")", "field.missing"}) {
    bool rejected = false;
    try {
      auto definitions = get_definitions(setup);
      definitions.push_back(
          variable("bad-id", "field.deep", "bad", expression));
      setup.set_variables(std::move(definitions));
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected || !evaluates_to(setup, "field.origin.X()", 1.0, "m")) {
      std::println(
          stderr,
          "invalid namespace setup was accepted or changed the context");
      return 1;
    }
  }
  bool namespace_conflict_rejected = false;
  try {
    setup.set_variables({variable("root-id", "", "field", "1 m"),
                         variable("member-id", "field", "member", "2 m")});
  } catch (const std::invalid_argument&) {
    namespace_conflict_rejected = true;
  }
  if (!namespace_conflict_rejected ||
      !evaluates_to(setup, "field.deep.more.length", 2.0, "ft")) {
    std::println(stderr,
                 "variable/namespace collision changed existing variables");
    return 1;
  }
  bool invalid_namespace_rejected = false;
  try {
    setup.set_variables(
        {variable("invalid-namespace-id", "field.", "member", "1 m")});
  } catch (const std::invalid_argument&) {
    invalid_namespace_rejected = true;
  }
  if (!invalid_namespace_rejected ||
      !evaluates_to(setup, "field.deep.more.length", 2.0, "ft")) {
    std::println(stderr, "invalid namespace path changed existing variables");
    return 1;
  }
  return 0;
}

int test_namespace_snapshots_are_isolated() {
  auto setup = make_namespace_context();
  auto copy = setup;
  copy.set_variables(
      {variable("replacement-id", "field.deep.third.fourth.fifth.sixth",
                "replacement", "5 m")});
  if (!evaluates_to(copy, "field.deep.third.fourth.fifth.sixth.replacement",
                    5.0, "m") ||
      !evaluates_to(setup, "field.deep.more.length", 2.0, "ft")) {
    std::println(stderr, "namespace snapshots leaked between copied contexts");
    return 1;
  }
  return 0;
}

int test_namespace_geometry_variable_type_is_stable() {
  auto setup = make_namespace_context();
  bool geometry_type_change_rejected = false;
  try {
    setup.set_variable("target", wpi::math::Translation2d{});
  } catch (const std::invalid_argument&) {
    geometry_type_change_rejected = true;
  }
  if (!geometry_type_change_rejected ||
      std::abs(setup.evaluate_pose("target").X().value() - 4.0) > 1e-10) {
    std::println(stderr,
                 "geometry variable type changed or its cached value was lost");
    return 1;
  }
  return 0;
}

int test_variable_definitions_evaluate_in_dependency_order() {
  EvaluationContext context;
  context.set_variables({
      variable("combined-id", "", "combined", "total + extra"),
      variable("target-id", "", "targetX", "pose.X()"),
      variable("total-id", "", "total", "base + offset"),
      variable("offset-id", "", "offset", "3 ft"),
      variable("base-id", "", "base", "2 m"),
      variable("pose-id", "", "pose", "Pose(3 m, 4 m, 90 deg)"),
      variable("extra-id", "", "extra", "1 m"),
  });
  if (!evaluates_to(context, "combined", 3.9144, "m") ||
      !evaluates_to(context, "targetX", 3.0, "m")) {
    std::println(stderr,
                 "variable definitions were not evaluated in dependency order");
    return 1;
  }
  return 0;
}

int test_method_argument_dependencies() {
  EvaluationContext context;
  context.set_variables({
      variable("distance-id", "", "distance", "point.Distance(other)"),
      variable("point-id", "", "point", "Translation(0 m, 0 m)"),
      variable("other-id", "", "other", "Translation(3 m, 4 m)"),
  });
  if (!evaluates_to(context, "distance", 5.0, "m")) {
    std::println(stderr, "method argument dependency was not evaluated first");
    return 1;
  }
  const auto references = context.find_references("other-id");
  if (std::find(references.begin(), references.end(), "distance-id") ==
      references.end()) {
    std::println(stderr,
                 "method argument dependency is missing from the graph");
    return 1;
  }
  return 0;
}

int test_method_argument_rename() {
  const auto renamed = wpilib::expression::rename_variable_references(
      "point.Distance(other)", "other", "target");
  if (renamed != "point.Distance(target)") {
    std::println(stderr, "method argument was not renamed: {}", renamed);
    return 1;
  }
  return 0;
}

const wpilib::expression::GeometryComponent* geometry_component_by_id(
    const wpilib::expression::GeometryHandles& handles, std::string_view id) {
  const auto found =
      std::find_if(handles.components.begin(), handles.components.end(),
                   [&](const auto& component) { return component.id == id; });
  return found == handles.components.end() ? nullptr : &*found;
}

bool geometry_component_is_editable(
    const wpilib::expression::GeometryHandles& handles, std::string_view id,
    bool expected) {
  const auto* component = geometry_component_by_id(handles, id);
  return component && component->editable == expected;
}

int test_rectangle_geometry_edit_preserves_variable() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const std::string source = "Rectangle(Pose(1 m, width , 90 deg), 4 m, 2 m)";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles || !geometry_component_is_editable(*handles, "center.x", true) ||
      !geometry_component_is_editable(*handles, "center.y", false) ||
      !geometry_component_is_editable(*handles, "size.x", true)) {
    std::println(stderr, "rectangle component editability is incorrect");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"size.x", 6.0},
      wpilib::expression::GeometryComponentEdit{"center.x", 3.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited || edited->find("width ") == std::string::npos ||
      edited->find("90 deg") == std::string::npos) {
    std::println(stderr, "rectangle edit changed untouched source");
    return 1;
  }
  const auto rectangle = context.evaluate_rectangle(*edited);
  if (rectangle.XWidth().value() != 6.0 ||
      rectangle.Center().X().value() != 3.0 ||
      rectangle.Center().Y().value() != 2.0) {
    std::println(stderr, "rectangle edit produced incorrect geometry");
    return 1;
  }
  return 0;
}

int test_geometry_variable_offset(std::string_view expression,
                                  double variable_direction) {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const std::string source =
      "Translation(" + std::string(expression) + ", 0 m)";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles || !geometry_component_is_editable(*handles, "x", true)) {
    std::println(stderr, "offset '{}' was not editable", expression);
    return 1;
  }
  const std::array edits{wpilib::expression::GeometryComponentEdit{"x", 4.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited || edited->find("width") == std::string::npos ||
      std::abs(context.evaluate_translation(*edited).X().value() - 4.0) >
          1e-10) {
    std::println(stderr, "offset '{}' did not reach the requested value",
                 expression);
    return 1;
  }
  context.set_variable("width", from(3.0, units::precise::m));
  if (std::abs(context.evaluate_translation(*edited).X().value() -
               (4.0 + variable_direction)) > 1e-10) {
    std::println(stderr, "offset '{}' did not preserve the variable",
                 expression);
    return 1;
  }
  return 0;
}

int test_variable_plus_literal_offset() {
  return test_geometry_variable_offset("width + 1 m", 1.0);
}

int test_literal_plus_variable_offset() {
  return test_geometry_variable_offset("1 m + width", 1.0);
}

int test_variable_minus_literal_offset() {
  return test_geometry_variable_offset("width - 1 m", 1.0);
}

int test_literal_minus_variable_offset() {
  return test_geometry_variable_offset("1 m - width", -1.0);
}

int test_geometry_edits_avoid_added_parentheses() {
  EvaluationContext context;
  const std::string source = "Translation(1 m, 2 m )";
  const std::array first{wpilib::expression::GeometryComponentEdit{"x", -3.0}};
  const auto edited = context.edit_geometry_handles(source, first);
  if (!edited || *edited != "Translation(-3 m, 2 m )") {
    std::println(stderr,
                 "literal edit added parentheses or changed untouched source");
    return 1;
  }
  const std::array second{wpilib::expression::GeometryComponentEdit{"x", 4.0}};
  const auto repeated = context.edit_geometry_handles(*edited, second);
  if (!repeated || *repeated != "Translation(4 m, 2 m )" ||
      context.evaluate_translation(*repeated).X().value() != 4.0) {
    std::println(stderr,
                 "repeated literal edit did not preserve the expression: {}",
                 repeated ? *repeated : repeated.error());
    return 1;
  }
  return 0;
}

int test_geometry_edits_preserve_existing_parentheses() {
  EvaluationContext context;
  const std::string source = "Translation(( (1 m + 2 m)), 2 m)";
  const std::array edits{wpilib::expression::GeometryComponentEdit{"x", -3.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited || *edited != "Translation(( (-3 m)), 2 m)" ||
      context.evaluate_translation(*edited).X().value() != -3.0) {
    std::println(stderr, "geometry edit changed existing parentheses");
    return 1;
  }
  return 0;
}

int test_geometry_negative_offsets_avoid_added_parentheses() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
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
    const auto edited = context.edit_geometry_handles(test.source, edits);
    if (!edited || *edited != test.expected ||
        context.evaluate_translation(*edited).X().value() != test.target) {
      std::println(stderr, "negative offset edit failed for '{}': {}",
                   test.source, edited ? *edited : edited.error());
      return 1;
    }
    const auto handles = context.analyze_geometry_handles(*edited);
    if (!handles || !geometry_component_is_editable(*handles, "x", true)) {
      std::println(stderr, "negative offset became locked for '{}'",
                   test.source);
      return 1;
    }
    const std::array again{
        wpilib::expression::GeometryComponentEdit{"x", test.target + 1}};
    const auto repeated = context.edit_geometry_handles(*edited, again);
    if (!repeated || *repeated != test.repeated ||
        context.evaluate_translation(*repeated).X().value() !=
            test.target + 1) {
      std::println(stderr, "repeated offset edit failed for '{}': {}",
                   test.source, repeated ? *repeated : repeated.error());
      return 1;
    }
  }
  return 0;
}

int test_geometry_offset_changes_operator_across_zero() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const std::string source = "Translation(width + 1 m, 0 m)";
  const std::array first{wpilib::expression::GeometryComponentEdit{"x", 1.0}};
  const auto negative = context.edit_geometry_handles(source, first);
  if (!negative || *negative != "Translation(width - 1 m, 0 m)") {
    std::println(stderr, "negative offset did not use subtraction");
    return 1;
  }
  const std::array second{wpilib::expression::GeometryComponentEdit{"x", 4.0}};
  const auto positive = context.edit_geometry_handles(*negative, second);
  if (!positive || *positive != "Translation(width + 2 m, 0 m)" ||
      context.evaluate_translation(*positive).X().value() != 4.0) {
    std::println(stderr, "positive offset did not restore addition");
    return 1;
  }
  return 0;
}

int test_geometry_offsets_use_units_and_namespaces() {
  EvaluationContext context;
  context.set_variables({variable("width-id", "field", "width", "2 m"),
                         variable("angle-id", "", "angle", "30 deg")});
  const std::string source =
      "Pose((field.width  + 50 cm), 1 m, (angle - 10 deg))";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles || !geometry_component_is_editable(*handles, "x", true) ||
      !geometry_component_is_editable(*handles, "heading", true)) {
    std::println(stderr, "namespaced and angular offsets must be editable");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"x", 3.5},
      wpilib::expression::GeometryComponentEdit{"heading", 0.5}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited || edited->find("field.width ") == std::string::npos ||
      edited->find("angle -") == std::string::npos) {
    std::println(stderr, "offset edit did not preserve variable references");
    return 1;
  }
  const auto pose = context.evaluate_pose(*edited);
  if (std::abs(pose.X().value() - 3.5) > 1e-10 ||
      std::abs(pose.Rotation().Radians().value() - 0.5) > 1e-10) {
    std::println(stderr, "offset edit did not convert units correctly");
    return 1;
  }
  const auto rounded = context.edit_geometry_handles(
      source, std::array{wpilib::expression::GeometryComponentEdit{"heading",
                                                                   0.5, true}});
  if (!rounded || rounded->find("angle - 1.352 deg") == std::string::npos ||
      std::abs(context.evaluate_pose(*rounded).Rotation().Degrees().value() -
               28.648) > 1e-9) {
    std::println(stderr, "angular offset was not rounded in degrees");
    return 1;
  }
  const auto direct = context.edit_geometry_handles(
      "Pose(1 m, 2 m, 0 rad)",
      std::array{wpilib::expression::GeometryComponentEdit{
          "heading", 12.3456 * std::numbers::pi / 180.0, true}});
  if (!direct || *direct != "Pose(1 m, 2 m, 12.346 deg)") {
    std::println(stderr, "heading was not rounded in degrees");
    return 1;
  }
  const auto invalid = context.edit_geometry_handles(
      source,
      std::array{wpilib::expression::GeometryComponentEdit{"x", 3.0, true}});
  if (invalid) {
    std::println(stderr, "degree format accepted for a position");
    return 1;
  }
  return 0;
}

int test_ambiguous_geometry_offsets_stay_locked() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  context.set_variable("other", from(1.0, units::precise::m));
  for (const std::string_view expression :
       {"width + other", "width * 2", "width + 1 m + 2 m",
        "width + (other + 1 m)"}) {
    const auto source = "Translation(" + std::string(expression) + ", 0 m)";
    const auto handles = context.analyze_geometry_handles(source);
    const std::array edits{wpilib::expression::GeometryComponentEdit{"x", 4.0}};
    if (!handles || !geometry_component_is_editable(*handles, "x", false) ||
        context.edit_geometry_handles(source, edits)) {
      std::println(stderr, "ambiguous offset '{}' must remain locked",
                   expression);
      return 1;
    }
  }
  return 0;
}

int test_regular_polygon_inscribed_circle() {
  EvaluationContext context;
  const auto polygon =
      context.evaluate_polygon("Inscribed(Pose(1 m, 2 m, 90 deg), 2 m, 4)");
  const auto midpoint = (polygon.at(0) + polygon.at(1)) / 2;
  const wpi::math::Translation2d center{wpi::units::meter_t{1},
                                        wpi::units::meter_t{2}};
  if (polygon.size() != 4 ||
      std::abs(midpoint.Distance(center).value() - 2) > 1e-10 ||
      std::abs(polygon.at(0).X().value() + 1) > 1e-10 ||
      std::abs(polygon.at(0).Y().value() - 4) > 1e-10) {
    std::println(stderr,
                 "inscribed-circle polygon did not preserve its inradius and "
                 "center pose");
    return 1;
  }
  return 0;
}

int test_regular_polygon_circumscribed_circle() {
  EvaluationContext context;
  const std::string source = "Circumscribed(Pose(1 m, 2 m, 90 deg), 2 m, 3)";
  const auto analysis = context.analyze(source);
  const auto polygon = context.evaluate_polygon(source);
  const wpi::math::Translation2d center{wpi::units::meter_t{1},
                                        wpi::units::meter_t{2}};
  if (analysis.type != VariableType::polygon || polygon.size() != 3 ||
      std::abs(polygon.at(0).X().value() - 1) > 1e-10 ||
      std::abs(polygon.at(0).Y().value() - 4) > 1e-10) {
    std::println(stderr,
                 "circumscribed-circle constructor did not return the expected "
                 "Polygon");
    return 1;
  }
  for (std::size_t i = 0; i < polygon.size(); ++i) {
    if (std::abs(polygon.at(i).Distance(center).value() - 2) > 1e-10) {
      std::println(
          stderr,
          "regular polygon vertex does not lie on its circumscribed circle");
      return 1;
    }
  }
  return 0;
}

int test_regular_polygon_geometry_edits() {
  EvaluationContext context;
  context.set_variable("baseRadius", from(1, units::precise::m));
  for (const auto function : {"Inscribed", "Circumscribed"}) {
    const auto source =
        std::string{function} + "(Pose(1 m, 2 m, 0 rad), baseRadius + 1 m, 6 )";
    const auto handles = context.analyze_geometry_handles(source);
    if (!handles || handles->type != VariableType::polygon ||
        handles->can_insert_vertex || handles->components.size() != 5 ||
        !geometry_component_is_editable(*handles, "radius", true) ||
        !geometry_component_is_editable(*handles, "center.heading", true)) {
      std::println(stderr, "regular polygon did not expose parameter handles");
      return 1;
    }
    const std::array edits{
        wpilib::expression::GeometryComponentEdit{"radius", 3},
        wpilib::expression::GeometryComponentEdit{"center.x", 4},
        wpilib::expression::GeometryComponentEdit{"center.heading",
                                                  std::numbers::pi / 2},
        wpilib::expression::GeometryComponentEdit{"vertexCount", 4}};
    const auto edited = context.edit_geometry_handles(source, edits);
    if (!edited || edited->find(function) == std::string::npos ||
        edited->find("baseRadius + 2 m") == std::string::npos ||
        edited->find("4 ") == std::string::npos ||
        context.evaluate_polygon(*edited).size() != 4) {
      std::println(stderr,
                   "regular polygon edit did not preserve its constructor and "
                   "dependencies");
      return 1;
    }
  }
  return 0;
}

int test_regular_polygon_maximum_vertex_count() {
  EvaluationContext context;
  constexpr std::size_t maximum_vertices = 4096;
  for (const auto function : {"Inscribed", "Circumscribed"}) {
    const auto polygon =
        context.evaluate_polygon(std::string{function} + "(Pose(), 1 m, " +
                                 std::to_string(maximum_vertices) + ")");
    if (polygon.size() != maximum_vertices) {
      std::println(stderr, "regular polygon rejected its maximum vertex count");
      return 1;
    }
  }
  return 0;
}

int test_regular_polygon_rejects_invalid_parameters() {
  EvaluationContext context;
  for (const auto arguments :
       {"0 m, 3", "-1 m, 3", "1 m, 2", "1 m, 3.5", "1 m, 4097", "1 m, 3 m",
        "1 s, 3", "1e308 m, 3"}) {
    const auto source = "Inscribed(Pose(), " + std::string{arguments} + ")";
    if (context.analyze(source).value) {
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
    if (context.edit_geometry_handles(source, edits)) {
      std::println(stderr, "invalid regular polygon handle edit was accepted");
      return 1;
    }
  }
  return 0;
}

int test_circle_radius_geometry_edit() {
  EvaluationContext context;
  const std::string source = "Ellipse(Translation(1 m, 2 m), 3 m)";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles || !geometry_component_is_editable(*handles, "radius", true)) {
    std::println(stderr, "circle radius was not exposed");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"radius", 4.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited) {
    std::println(stderr, "circle radius edit failed: {}", edited.error());
    return 1;
  }
  const auto ellipse = context.evaluate_ellipse(*edited);
  if (ellipse.XSemiAxis().value() != 4.0 ||
      ellipse.YSemiAxis().value() != 4.0) {
    std::println(stderr, "circle radius edit did not preserve circularity");
    return 1;
  }
  return 0;
}

int test_locked_circle_retains_representation() {
  EvaluationContext context;
  context.set_variable("width",
                       units::precise_measurement{2.0, units::precise::m});
  const auto handles =
      context.analyze_geometry_handles("Ellipse(Translation(1 m, 2 m), width)");
  if (!handles ||
      handles->representation !=
          wpilib::expression::GeometryRepresentation::circle ||
      !geometry_component_is_editable(*handles, "radius", false) ||
      geometry_component_by_id(*handles, "size.x")) {
    std::println(
        stderr, "a locked circle radius must retain its circle representation");
    return 1;
  }
  return 0;
}

int test_rectangle_corner_geometry_edit() {
  EvaluationContext context;
  const std::string source =
      "Rectangle(Pose(1 m, 2 m, 0 deg), Translation(5 m, 4 m))";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles ||
      !geometry_component_is_editable(*handles, "corner.0.x", true) ||
      !geometry_component_is_editable(*handles, "corner.0.heading", true) ||
      !geometry_component_is_editable(*handles, "size.x", false)) {
    std::println(stderr, "corner rectangle handles are incorrect");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"corner.0.x", 3.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited || edited->find("Translation(5 m, 4 m)") == std::string::npos ||
      context.evaluate_rectangle(*edited).XWidth().value() != 2.0) {
    std::println(stderr,
                 "rectangle corner edit did not preserve the other corner");
    return 1;
  }
  const std::array rotation{wpilib::expression::GeometryComponentEdit{
      "corner.0.heading", std::numbers::pi / 2}};
  const auto rotated = context.edit_geometry_handles(source, rotation);
  if (!rotated) {
    std::println(stderr, "rectangle corner heading edit failed: {}",
                 rotated.error());
    return 1;
  }
  const auto rectangle = context.evaluate_rectangle(*rotated);
  if (std::abs(rectangle.XWidth().value() - 2.0) > 1e-9 ||
      std::abs(rectangle.YWidth().value() - 4.0) > 1e-9 ||
      std::abs(rectangle.Rotation().Radians().value() - std::numbers::pi / 2) >
          1e-9 ||
      std::abs(rectangle.Center().X().value() - 3.0) > 1e-9 ||
      std::abs(rectangle.Center().Y().value() - 3.0) > 1e-9) {
    std::println(stderr,
                 "corner pose heading did not align the rectangle x axis");
    return 1;
  }
  return 0;
}

int test_polygon_geometry_edit_preserves_other_vertices() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const std::string source =
      "[Translation(0 m, 0 m), Translation(width, 1 m ), "
      "Translation(0 m, 2 m)]";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles ||
      !geometry_component_is_editable(*handles, "vertex.1.x", false) ||
      !geometry_component_is_editable(*handles, "vertex.1.y", true)) {
    std::println(stderr, "polygon component editability is incorrect");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"vertex.1.y", 3.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited || edited->find("Translation(0 m, 0 m)") == std::string::npos ||
      edited->find("width") == std::string::npos ||
      context.evaluate_polygon(*edited).at(1).Y().value() != 3.0) {
    std::println(stderr, "polygon edit failed to preserve other vertices");
    return 1;
  }
  return 0;
}

int test_polygon_batch_mixed_edits_preserve_source() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const std::string source =
      "[Translation(width  +  1 m, 0 m), "
      "Translation(1 m-width, width-( 1 m)), "
      "Translation(width, 2 m )]";
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"vertex.1.y", 3.0},
      wpilib::expression::GeometryComponentEdit{"vertex.0.y", -123.5},
      wpilib::expression::GeometryComponentEdit{"vertex.1.x", -3.0},
      wpilib::expression::GeometryComponentEdit{"vertex.0.x", 1.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  const std::string expected =
      "[Translation(width  -  1 m, -123.5 m), "
      "Translation(-1 m-width, width+( 1 m)), "
      "Translation(width, 2 m )]";
  if (!edited || *edited != expected) {
    std::println(stderr, "mixed polygon batch did not preserve source: {}",
                 edited ? *edited : edited.error());
    return 1;
  }
  const auto polygon = context.evaluate_polygon(*edited);
  if (polygon.at(0).X().value() != 1.0 || polygon.at(0).Y().value() != -123.5 ||
      polygon.at(1).X().value() != -3.0 || polygon.at(1).Y().value() != 3.0) {
    std::println(stderr, "mixed polygon batch produced incorrect coordinates");
    return 1;
  }
  return 0;
}

int test_polygon_batch_offsets_retain_variable_dependencies() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const std::string source =
      "[Translation(width+1 m, 1 m-width), "
      "Translation(width-1 m, 0 m), Translation(0 m, 2 m)]";
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"vertex.1.x", 3.0},
      wpilib::expression::GeometryComponentEdit{"vertex.0.y", -3.0},
      wpilib::expression::GeometryComponentEdit{"vertex.0.x", 1.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited) {
    std::println(stderr, "polygon offset batch failed: {}", edited.error());
    return 1;
  }
  context.set_variable("width", from(3.0, units::precise::m));
  const auto polygon = context.evaluate_polygon(*edited);
  if (polygon.at(0).X().value() != 2.0 || polygon.at(0).Y().value() != -4.0 ||
      polygon.at(1).X().value() != 4.0) {
    std::println(stderr, "polygon batch lost an offset variable dependency");
    return 1;
  }
  return 0;
}

int test_polygon_batch_rejects_locked_component() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const std::string source =
      "[Translation(0 m, 0 m), Translation(width, 1 m), "
      "Translation(0 m, 2 m)]";
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"vertex.0.x", 4.0},
      wpilib::expression::GeometryComponentEdit{"vertex.1.x", 5.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (edited) {
    std::println(stderr, "polygon batch accepted a locked component");
    return 1;
  }
  return 0;
}

int test_insert_polygon_vertex_on_first_edge() {
  EvaluationContext context;
  context.set_variable("width", from(4.0, units::precise::m));
  const std::string source =
      "([Translation(0 m, 0 m) , Translation(width, 2 m), "
      "Translation(0 m, 4 m)])";
  const auto handles = context.analyze_geometry_handles(source);
  const auto edited = context.insert_polygon_vertex(source, 0);
  if (!handles || !handles->can_insert_vertex || !edited ||
      edited->find("Translation(width, 2 m)") == std::string::npos) {
    std::println(stderr, "insertion failed to preserve polygon source");
    return 1;
  }
  const auto polygon = context.evaluate_polygon(*edited);
  if (polygon.size() != 4 || polygon.at(1).X().value() != 2.0 ||
      polygon.at(1).Y().value() != 1.0 || polygon.at(2).X().value() != 4.0) {
    std::println(stderr, "first edge insertion produced incorrect vertices");
    return 1;
  }
  const auto updated = context.analyze_geometry_handles(*edited);
  if (!updated ||
      !geometry_component_is_editable(*updated, "vertex.1.x", true) ||
      !geometry_component_is_editable(*updated, "vertex.1.y", true)) {
    std::println(stderr, "inserted vertex must be editable");
    return 1;
  }
  return 0;
}

int test_insert_polygon_vertex_on_closing_edge() {
  EvaluationContext context;
  const std::string source =
      "[Translation(0 m, 0 m), Translation(4 m, 0 m), "
      "Translation(2 m, 4 m) ]";
  const auto edited = context.insert_polygon_vertex(source, 2);
  if (!edited) {
    std::println(stderr, "closing edge insertion failed");
    return 1;
  }
  const auto polygon = context.evaluate_polygon(*edited);
  if (polygon.size() != 4 || polygon.at(3).X().value() != 1.0 ||
      polygon.at(3).Y().value() != 2.0) {
    std::println(stderr, "closing edge insertion produced incorrect midpoint");
    return 1;
  }
  return 0;
}

int test_invalid_polygon_vertex_insertion() {
  EvaluationContext context;
  const std::string source =
      "[Translation(0 m, 0 m), Translation(4 m, 0 m), Translation(0 m, 4 m)]";
  context.set_variable("polygon", context.evaluate_polygon(source));
  const auto reference = context.analyze_geometry_handles("polygon");
  if (!reference || reference->can_insert_vertex ||
      context.insert_polygon_vertex("polygon", 0) ||
      context.insert_polygon_vertex(source, 3) ||
      context.insert_polygon_vertex("Translation(1 m, 2 m)", 0)) {
    std::println(stderr, "invalid polygon insertion was accepted");
    return 1;
  }
  return 0;
}

int test_remove_polygon_vertex_preserves_remaining_source() {
  EvaluationContext context;
  context.set_variable("width", from(4.0, units::precise::m));
  const std::string source =
      "([Translation(0 m, 0 m), "
      "Translation(width, 0 m), "
      "Translation(4 m, 4 m), Translation(0 m, 4 m)])";
  for (const std::size_t index :
       {std::size_t{0}, std::size_t{1}, std::size_t{3}}) {
    const auto edited = context.remove_polygon_vertex(source, index);
    if (!edited) {
      std::println(stderr, "removing vertex {} failed: {}", index,
                   edited.error());
      return 1;
    }
    const auto polygon = context.evaluate_polygon(*edited);
    if (polygon.size() != 3 ||
        (index != 1 &&
         edited->find("Translation(width, 0 m)") == std::string::npos)) {
      std::println(stderr, "removing vertex {} changed the remaining vertices",
                   index);
      return 1;
    }
    const auto original = context.evaluate_polygon(source);
    for (std::size_t i = 0; i < polygon.size(); ++i) {
      if (polygon.at(i) != original.at(i < index ? i : i + 1)) {
        std::println(stderr, "removing vertex {} changed vertex {}", index, i);
        return 1;
      }
    }
  }
  return 0;
}

int test_invalid_polygon_vertex_removal() {
  EvaluationContext context;
  const std::string triangle =
      "[Translation(0 m, 0 m), Translation(4 m, 0 m), Translation(0 m, 4 m)]";
  const std::string quadrilateral =
      "[Translation(0 m, 0 m), Translation(4 m, 0 m), "
      "Translation(4 m, 4 m), Translation(0 m, 4 m)]";
  context.set_variable("polygon", context.evaluate_polygon(quadrilateral));
  if (context.remove_polygon_vertex(triangle, 0) ||
      context.remove_polygon_vertex(quadrilateral, 4) ||
      context.remove_polygon_vertex("polygon", 0) ||
      context.remove_polygon_vertex("Translation(1 m, 2 m)", 0)) {
    std::println(stderr, "invalid polygon vertex removal was accepted");
    return 1;
  }
  return 0;
}

int test_polar_translation_geometry_is_locked() {
  EvaluationContext context;
  for (const auto source :
       {"Translation(2 m, Rotation(90 deg))", "Translation(2 m, 90 deg)"}) {
    const auto handles = context.analyze_geometry_handles(source);
    if (!handles || !geometry_component_is_editable(*handles, "x", false) ||
        !geometry_component_is_editable(*handles, "y", false)) {
      std::println(stderr, "polar translation was treated as Cartesian");
      return 1;
    }
  }
  if (!evaluates_to(context, "Translation(2 m, 90 deg).Y()", 2.0, "m")) {
    std::println(stderr, "flat polar translation returned the wrong value");
    return 1;
  }
  return 0;
}

int test_flat_rectangle_constructors_and_editing() {
  EvaluationContext context;
  const std::string centered = "Rectangle(4 m, 2 m)";
  const auto centered_handles = context.analyze_geometry_handles(centered);
  if (!centered_handles ||
      centered_handles->representation !=
          wpilib::expression::GeometryRepresentation::standard ||
      !geometry_component_is_editable(*centered_handles, "center.x", false) ||
      !geometry_component_is_editable(*centered_handles, "center.y", false) ||
      !geometry_component_is_editable(*centered_handles, "center.heading",
                                      false) ||
      !geometry_component_is_editable(*centered_handles, "size.x", true) ||
      !geometry_component_is_editable(*centered_handles, "size.y", true)) {
    std::println(stderr, "centered rectangle has incorrect geometry handles");
    return 1;
  }
  const auto centered_rectangle = context.evaluate_rectangle(centered);
  if (centered_rectangle.Center().X().value() != 0 ||
      centered_rectangle.Center().Y().value() != 0 ||
      centered_rectangle.Rotation().Radians().value() != 0 ||
      centered_rectangle.XWidth().value() != 4 ||
      centered_rectangle.YWidth().value() != 2) {
    std::println(stderr, "centered rectangle has incorrect dimensions or pose");
    return 1;
  }
  const auto resized = context.edit_geometry_handles(
      centered,
      std::array{wpilib::expression::GeometryComponentEdit{"size.y", 3.0}});
  if (!resized || context.evaluate_rectangle(*resized).YWidth().value() != 3 ||
      *resized != "Rectangle(4 m, 3 m)") {
    std::println(stderr, "centered rectangle could not be resized");
    return 1;
  }
  if (context.analyze("Rectangle(4 s, 2 m)").value) {
    std::println(stderr, "centered rectangle accepted incompatible dimensions");
    return 1;
  }
  const std::string source = "Rectangle(1 m, 2 m, 90 deg, 4 m, 2 m)";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles || !geometry_component_is_editable(*handles, "center.x", true) ||
      !geometry_component_is_editable(*handles, "center.y", true) ||
      !geometry_component_is_editable(*handles, "center.heading", true) ||
      !geometry_component_is_editable(*handles, "size.x", true) ||
      !geometry_component_is_editable(*handles, "size.y", true)) {
    std::println(stderr, "flat rectangle did not expose its scalar components");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"center.x", 3.0},
      wpilib::expression::GeometryComponentEdit{"center.heading", 0.5},
      wpilib::expression::GeometryComponentEdit{"size.x", 6.0}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited) {
    std::println(stderr, "flat rectangle edit failed: {}", edited.error());
    return 1;
  }
  const auto rectangle = context.evaluate_rectangle(*edited);
  if (rectangle.Center().X().value() != 3.0 ||
      rectangle.XWidth().value() != 6.0 ||
      std::abs(rectangle.Rotation().Radians().value() - 0.5) > 1e-10) {
    std::println(stderr, "flat rectangle edits changed the wrong components");
    return 1;
  }
  if (!evaluates_to(context, "Rectangle(1 m, 2 m, 4 m, 2 m).XWidth()", 4.0,
                    "m")) {
    std::println(stderr, "axis-aligned flat rectangle constructor failed");
    return 1;
  }
  return 0;
}

int test_polygon_rectangle_constructor_and_editing() {
  EvaluationContext context;
  for (const auto& [source, expected] : std::array{
           std::pair{"Polygon(Rectangle(4 m, 2 m))",
                     std::array{2.0, 1.0, 2.0, -1.0, -2.0, -1.0, -2.0, 1.0}},
           std::pair{"Polygon(Rectangle(1 m, 2 m, 90 deg, 4 m, 2 m))",
                     std::array{0.0, 4.0, 2.0, 4.0, 2.0, 0.0, 0.0, 0.0}}}) {
    const auto polygon = context.evaluate_polygon(source);
    if (polygon.size() != 4) {
      std::println(stderr, "rectangle polygon has wrong vertex count");
      return 1;
    }
    for (std::size_t i = 0; i < polygon.size(); ++i) {
      if (std::abs(polygon.at(i).X().value() - expected[i * 2]) > 1e-10 ||
          std::abs(polygon.at(i).Y().value() - expected[i * 2 + 1]) > 1e-10) {
        std::println(stderr,
                     "rectangle polygon vertex order or transform is wrong");
        return 1;
      }
    }
  }
  context.set_variables({variable("width", "", "width", "4 m")});
  const std::string source =
      "Polygon(Rectangle(Pose(width, 2 m, 90 deg), 4 m, 2 m))";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles || handles->type != VariableType::polygon ||
      handles->representation !=
          wpilib::expression::GeometryRepresentation::polygon_rectangle ||
      handles->can_insert_vertex ||
      !geometry_component_is_editable(*handles, "center.x", false) ||
      !geometry_component_is_editable(*handles, "center.y", true) ||
      !geometry_component_is_editable(*handles, "size.x", true) ||
      context.insert_polygon_vertex(source, 0)) {
    std::println(stderr, "rectangle polygon handles are incorrect");
    return 1;
  }
  const auto edited = context.edit_geometry_handles(
      source,
      std::array{wpilib::expression::GeometryComponentEdit{"size.x", 6.0}});
  if (!edited ||
      *edited != "Polygon(Rectangle(Pose(width, 2 m, 90 deg), 6 m, 2 m))" ||
      context.edit_geometry_handles(
          source, std::array{wpilib::expression::GeometryComponentEdit{
                      "center.x", 1.0}})) {
    std::println(stderr,
                 "rectangle polygon edits did not preserve source or locks");
    return 1;
  }
  const std::string corner =
      "Polygon(Rectangle(Pose(1 m, 2 m, 0 deg), Translation(5 m, 4 m)))";
  const auto corner_handles = context.analyze_geometry_handles(corner);
  const auto corner_edit = context.edit_geometry_handles(
      corner,
      std::array{wpilib::expression::GeometryComponentEdit{"corner.1.x", 6.0}});
  if (!corner_handles ||
      corner_handles->representation !=
          wpilib::expression::GeometryRepresentation::rectangle_corners ||
      corner_handles->can_insert_vertex ||
      !geometry_component_is_editable(*corner_handles, "corner.1.x", true) ||
      !corner_edit ||
      corner_edit->find("Translation(6 m, 4 m)") == std::string::npos ||
      context.analyze("Polygon(2 m)").value) {
    std::println(stderr, "corner rectangle polygon handling failed");
    return 1;
  }
  context.set_variable("rect",
                       context.evaluate_rectangle("Rectangle(4 m, 2 m)"));
  const auto reference = context.analyze_geometry_handles("Polygon(rect)");
  if (!reference ||
      reference->representation !=
          wpilib::expression::GeometryRepresentation::polygon_rectangle ||
      !geometry_component_is_editable(*reference, "size.x", false)) {
    std::println(stderr, "referenced rectangle polygon must stay locked");
    return 1;
  }
  return 0;
}

int test_flat_ellipse_constructors_and_editing() {
  EvaluationContext context;
  const auto circle =
      context.analyze_geometry_handles("Ellipse(1 m, 2 m, 3 m)");
  if (!circle ||
      circle->representation !=
          wpilib::expression::GeometryRepresentation::circle ||
      !geometry_component_is_editable(*circle, "center.x", true) ||
      !geometry_component_is_editable(*circle, "radius", true)) {
    std::println(stderr, "flat circle did not expose a radius handle");
    return 1;
  }
  const auto circle_edit = context.edit_geometry_handles(
      "Ellipse(1 m, 2 m, 3 m)",
      std::array{wpilib::expression::GeometryComponentEdit{"radius", 4.0}});
  if (!circle_edit ||
      context.evaluate_ellipse(*circle_edit).YSemiAxis().value() != 4.0) {
    std::println(stderr, "flat circle radius edit failed");
    return 1;
  }

  const std::string source = "Ellipse(1 m, 2 m, 90 deg, 3 m, 2 m)";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles ||
      !geometry_component_is_editable(*handles, "center.heading", true) ||
      !geometry_component_is_editable(*handles, "size.x", true) ||
      !geometry_component_is_editable(*handles, "size.y", true)) {
    std::println(stderr, "flat ellipse did not expose its scalar components");
    return 1;
  }
  const auto edited = context.edit_geometry_handles(
      source, std::array{wpilib::expression::GeometryComponentEdit{
                  "center.heading", 0.5}});
  if (!edited ||
      std::abs(context.evaluate_ellipse(*edited).Rotation().Radians().value() -
               0.5) > 1e-10) {
    std::println(stderr, "flat ellipse heading edit failed");
    return 1;
  }
  if (!evaluates_to(context, "Ellipse(1 m, 2 m, 4 m, 2 m).XSemiAxis()", 4.0,
                    "m")) {
    std::println(stderr, "axis-aligned flat ellipse constructor failed");
    return 1;
  }
  return 0;
}

int test_flat_regular_polygon_constructor_and_editing() {
  EvaluationContext context;
  for (const auto function : {"Inscribed", "Circumscribed"}) {
    const auto source = std::string{function} + "(1 m, 2 m, 90 deg, 2 m, 4)";
    const auto handles = context.analyze_geometry_handles(source);
    if (!handles || handles->type != VariableType::polygon ||
        !geometry_component_is_editable(*handles, "center.x", true) ||
        !geometry_component_is_editable(*handles, "center.heading", true) ||
        !geometry_component_is_editable(*handles, "radius", true) ||
        !geometry_component_is_editable(*handles, "vertexCount", true)) {
      std::println(stderr,
                   "flat regular polygon did not expose parameter handles");
      return 1;
    }
    const auto edited = context.edit_geometry_handles(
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
    const auto polygon = context.evaluate_polygon(*edited);
    double center_x = 0.0;
    double center_y = 0.0;
    for (std::size_t index = 0; index < polygon.size(); ++index) {
      center_x += polygon.at(index).X().value() / polygon.size();
      center_y += polygon.at(index).Y().value() / polygon.size();
    }
    if (polygon.size() != 5 || std::abs(center_x - 3.0) > 1e-10 ||
        std::abs(center_y - 2.0) > 1e-10) {
      std::println(stderr, "flat regular polygon edit changed its center");
      return 1;
    }
  }
  return 0;
}

bool planar_constructors_match(std::string_view arguments, double x, double y,
                               double heading) {
  EvaluationContext context;
  for (const auto constructor : {"Pose", "Transform"}) {
    const auto source = std::string{constructor} + std::string{arguments};
    if (!evaluates_to(context, source + ".X()", x, "m") ||
        !evaluates_to(context, source + ".Y()", y, "m") ||
        !evaluates_to(context, source + ".Rotation().Radians()", heading,
                      "rad")) {
      return false;
    }
  }
  return true;
}

int test_planar_angle_only_constructors() {
  return !planar_constructors_match("(90 deg)", 0, 0, std::numbers::pi / 2);
}

int test_planar_rotation_only_constructors() {
  return !planar_constructors_match("(Rotation(-90 deg))", 0, 0,
                                    -std::numbers::pi / 2);
}

int test_planar_length_pair_constructors() {
  return !planar_constructors_match("(-50 cm, 2 m)", -0.5, 2, 0);
}

int test_planar_translation_only_constructors() {
  return !planar_constructors_match("(Translation(-50 cm, 2 m))", -0.5, 2, 0);
}

int test_planar_translation_angle_constructors() {
  return !planar_constructors_match("(Translation(-50 cm, 2 m), 90 deg)", -0.5,
                                    2, std::numbers::pi / 2);
}

int test_planar_explicit_rotation_constructors() {
  const auto heading = std::numbers::pi / 2;
  return !planar_constructors_match("(1 m, 2 m, Rotation(90 deg))", 1, 2,
                                    heading) ||
         !planar_constructors_match("(Translation(1 m, 2 m), Rotation(90 deg))",
                                    1, 2, heading);
}

int test_planar_constructors_reject_invalid_dimensions() {
  EvaluationContext context;
  for (const auto constructor : {"Pose", "Transform"}) {
    for (const auto arguments :
         {"(1 m)", "(1)", "(1 m, 2 s)", "(1 rad, 2 m)", "(Translation(), 1 m)",
          "(1e308 rad * 10)", "(1 m, 1e308 m * 10)"}) {
      const auto source = std::string{constructor} + arguments;
      if (context.analyze(source).value) {
        std::println(stderr, "invalid constructor arguments were accepted: {}",
                     source);
        return 1;
      }
    }
  }
  return 0;
}

int test_planar_shorthand_constructor_metadata() {
  EvaluationContext context;
  const auto metadata = context.get_expression_metadata();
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
                                signature.return_type == constructor &&
                                signature.parameter_types == parameters;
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

int test_geometry_constructor_parameter_names() {
  EvaluationContext context;
  const auto metadata = context.get_expression_metadata();
  const auto has_signature = [&](std::string_view name,
                                 std::vector<std::string> types,
                                 std::vector<std::string> names) {
    return std::any_of(metadata.functions.begin(), metadata.functions.end(),
                       [&](const auto& signature) {
                         return signature.name == name &&
                                signature.parameter_types == types &&
                                signature.parameter_names == names;
                       });
  };
  if (!has_signature("Translation", {"Length", "Angle"}, {"radius", "angle"}) ||
      !has_signature("Polygon", {"Rectangle"}, {"rectangle"}) ||
      !has_signature("Rectangle", {"Length", "Length"}, {"width", "height"}) ||
      !has_signature("Rectangle", {"Length", "Length", "Length", "Length"},
                     {"x", "y", "width", "height"}) ||
      !has_signature("Rectangle",
                     {"Length", "Length", "Angle", "Length", "Length"},
                     {"x", "y", "heading", "width", "height"}) ||
      !has_signature("Ellipse", {"Length", "Length", "Length"},
                     {"x", "y", "radius"}) ||
      !has_signature("Ellipse",
                     {"Length", "Length", "Angle", "Length", "Length"},
                     {"x", "y", "heading", "xSemiAxis", "ySemiAxis"}) ||
      !has_signature("Inscribed",
                     {"Length", "Length", "Angle", "Length", "Quantity"},
                     {"x", "y", "heading", "radius", "vertexCount"})) {
    std::println(stderr, "geometry constructor parameter names are incomplete");
    return 1;
  }
  return 0;
}

int test_planar_shorthand_geometry_edits() {
  EvaluationContext context;
  for (const auto constructor : {"Pose", "Transform"}) {
    for (const auto arguments : {"(90 deg)", "(Rotation(90 deg))"}) {
      const auto source = std::string{constructor} + arguments;
      const auto handles = context.analyze_geometry_handles(source);
      if (!handles || !geometry_component_is_editable(*handles, "x", false) ||
          !geometry_component_is_editable(*handles, "y", false) ||
          !geometry_component_is_editable(*handles, "heading", true)) {
        std::println(stderr, "{} has incorrect heading-only handles", source);
        return 1;
      }
      const std::array edits{
          wpilib::expression::GeometryComponentEdit{"heading", 0.5}};
      const auto edited = context.edit_geometry_handles(source, edits);
      if (!edited || !evaluates_to(context, *edited + ".Rotation().Radians()",
                                   0.5, "rad")) {
        std::println(stderr, "heading-only edit did not preserve {}: {}",
                     source, edited ? *edited : edited.error());
        return 1;
      }
    }
  }
  return 0;
}

int test_planar_translation_shorthand_geometry_edits() {
  EvaluationContext context;
  for (const auto constructor : {"Pose", "Transform"}) {
    for (const auto arguments : {"(1 m, 2 m)", "(Translation(1 m, 2 m))"}) {
      const auto source = std::string{constructor} + arguments;
      const auto handles = context.analyze_geometry_handles(source);
      if (!handles || !geometry_component_is_editable(*handles, "x", true) ||
          !geometry_component_is_editable(*handles, "y", true) ||
          !geometry_component_is_editable(*handles, "heading", false)) {
        std::println(stderr, "{} has incorrect translation-only handles",
                     source);
        return 1;
      }
      const std::array edits{wpilib::expression::GeometryComponentEdit{"x", 3}};
      const auto edited = context.edit_geometry_handles(source, edits);
      if (!edited || edited->find("2 m") == std::string::npos ||
          !evaluates_to(context, *edited + ".X()", 3, "m")) {
        std::println(stderr, "translation-only edit did not preserve {}",
                     source);
        return 1;
      }
    }
  }
  return 0;
}

int test_planar_translation_angle_geometry_edit() {
  EvaluationContext context;
  context.set_variable("width", from(2, units::precise::m));
  for (const auto constructor : {"Pose", "Transform"}) {
    const auto source =
        std::string{constructor} + "(Translation(1 m, width), 90 deg)";
    const auto handles = context.analyze_geometry_handles(source);
    if (!handles || !geometry_component_is_editable(*handles, "x", true) ||
        !geometry_component_is_editable(*handles, "y", false) ||
        !geometry_component_is_editable(*handles, "heading", true)) {
      std::println(stderr, "{} has incorrect translation-angle handles",
                   source);
      return 1;
    }
    const std::array edits{
        wpilib::expression::GeometryComponentEdit{"heading", 0.5}};
    const auto edited = context.edit_geometry_handles(source, edits);
    if (!edited ||
        edited->find("Translation(1 m, width)") == std::string::npos ||
        !evaluates_to(context, *edited + ".Rotation().Radians()", 0.5, "rad")) {
      std::println(stderr, "translation-angle edit did not preserve {}: {}",
                   source, edited ? *edited : edited.error());
      return 1;
    }
  }
  return 0;
}

int test_nested_pose_geometry_heading_edit() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const std::string source = "Pose(Translation(1 m, width), Rotation(90 deg))";
  const auto handles = context.analyze_geometry_handles(source);
  if (!handles || !geometry_component_is_editable(*handles, "x", true) ||
      !geometry_component_is_editable(*handles, "y", false) ||
      !geometry_component_is_editable(*handles, "heading", true)) {
    std::println(stderr, "nested pose component editability is incorrect");
    return 1;
  }
  const std::array edits{
      wpilib::expression::GeometryComponentEdit{"heading", 0.5}};
  const auto edited = context.edit_geometry_handles(source, edits);
  if (!edited || edited->find("width") == std::string::npos ||
      std::abs(context.evaluate_pose(*edited).Rotation().Radians().value() -
               0.5) > 1e-10) {
    std::println(stderr,
                 "nested pose heading edit did not preserve the translation");
    return 1;
  }
  return 0;
}

int test_invalid_geometry_edits_are_rejected() {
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
  if (context.edit_geometry_handles(source, zero) ||
      context.edit_geometry_handles(source, nonfinite) ||
      context.edit_geometry_handles(source, unknown) ||
      context.edit_geometry_handles(source, duplicate) ||
      context.analyze_geometry_handles("Ellipse(Translation(1 m, 2 m), 0 m)") ||
      context.analyze_geometry_handles("Ellipse(")) {
    std::println(stderr, "invalid geometry edit was accepted");
    return 1;
  }
  return 0;
}

int test_draft_analysis_reports_value_and_dependencies() {
  EvaluationContext context;
  context.set_variables({variable("width-id", "", "width", "2 m")});
  const auto analysis = context.analyze("2 * width");
  if (analysis.diagnostic || !analysis.value || !analysis.type ||
      *analysis.type != VariableType::quantity || !analysis.dimension ||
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

int test_incomplete_draft_analysis() {
  EvaluationContext context;
  const auto analysis = context.analyze("2 ^");
  if (!analysis.diagnostic || analysis.value ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::incomplete ||
      analysis.diagnostic->offset != 3) {
    std::println(stderr,
                 "incomplete draft did not report its diagnostic and position");
    return 1;
  }
  return 0;
}

int test_draft_analysis_rejects_mutation() {
  EvaluationContext context;
  context.set_variable("width", from(2.0, units::precise::m));
  const auto analysis = context.analyze("++width");
  if (!analysis.diagnostic || analysis.value ||
      !evaluates_to(context, "width", 2.0, "m")) {
    std::println(stderr,
                 "draft analysis accepted mutation or changed the context");
    return 1;
  }
  return 0;
}

int test_builtin_pi_in_variable_definition() {
  EvaluationContext context;
  context.set_variables(
      {variable("circumference-id", "", "circumference", "2 pi * 3 m")});
  return !evaluates_to(context, "circumference", 6 * std::numbers::pi, "m");
}

int test_project_variable_cannot_override_builtin_pi() {
  EvaluationContext context;
  try {
    context.set_variables({variable("custom-pi-id", "", "pi", "3 m")});
  } catch (const std::invalid_argument& error) {
    if (std::string_view(error.what()).find("reserved") !=
        std::string_view::npos) {
      return !evaluates_to(context, "pi rad", std::numbers::pi, "rad");
    }
    throw;
  }
  std::println(stderr, "A project variable replaced the builtin pi constant");
  return 1;
}

int test_namespace_cannot_override_builtin_pi() {
  EvaluationContext context;
  try {
    context.set_variables({variable("custom-pi-id", "pi", "length", "3 m")});
  } catch (const std::invalid_argument& error) {
    if (std::string_view(error.what()).find("reserved") !=
        std::string_view::npos) {
      return !evaluates_to(context, "pi rad", std::numbers::pi, "rad");
    }
    throw;
  }
  std::println(stderr, "A project namespace replaced the builtin pi constant");
  return 1;
}

int test_namespace_roots_cannot_override_language_globals() {
  EvaluationContext context;
  context.set_variables({variable("existing-id", "field", "length", "2 m")});
  for (const auto* name :
       {"m", "sin", "Pose", "llround", "fpclassify", "Size", "true", "false"}) {
    bool rejected = false;
    try {
      context.set_variables({variable("bad-id", name, "length", "3 m")});
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    if (!rejected || !evaluates_to(context, "field.length", 2.0, "m") ||
        !evaluates_to(context, "sin(90 deg)", 1.0, "") ||
        std::abs(context.evaluate_pose("Pose(1 m, 0 m, 0 rad)").X().value() -
                 1.0) > 1e-10) {
      std::println(stderr, "Reserved namespace root '{}' was not rejected",
                   name);
      return 1;
    }
  }
  return 0;
}

int test_nested_namespaces_may_use_reserved_names() {
  EvaluationContext context;
  context.set_variables(
      {variable("nested-id", "field.m.sin.Pose", "length", "3 m")});
  return !evaluates_to(context, "field.m.sin.Pose.length", 3.0, "m");
}

int test_expression_metadata_uses_registered_overloads() {
  EvaluationContext context;
  context.set_variables({variable("width-id", "", "width", "2 m")});
  const auto metadata = context.get_expression_metadata();
  const auto measurement_sin =
      std::find_if(metadata.functions.begin(), metadata.functions.end(),
                   [](const auto& signature) {
                     return signature.name == "sin" &&
                            signature.parameter_types.size() == 1 &&
                            signature.parameter_types[0] == "Quantity";
                   });
  const auto prohibited = std::find_if(
      metadata.functions.begin(), metadata.functions.end(),
      [](const auto& signature) { return signature.name == "eval"; });
  const auto minute_dimension = metadata.unit_dimensions.find("minute");
  if (metadata.variables.size() != 1 ||
      metadata.variables[0].definition.id != "width-id" ||
      std::find(metadata.units.begin(), metadata.units.end(), "m") ==
          metadata.units.end() ||
      minute_dimension == metadata.unit_dimensions.end() ||
      minute_dimension->second.base_units() != units::precise::s.base_units() ||
      measurement_sin == metadata.functions.end() ||
      prohibited != metadata.functions.end()) {
    std::println(stderr,
                 "expression metadata did not reflect its safe bindings and "
                 "unit dimensions");
    return 1;
  }
  return 0;
}

int test_expression_metadata_uses_readable_geometry_types() {
  EvaluationContext context;
  const auto metadata = context.get_expression_metadata();
  const auto pose = std::find_if(
      metadata.functions.begin(), metadata.functions.end(),
      [](const auto& signature) {
        return signature.name == "Pose" && signature.return_type == "Pose" &&
               signature.parameter_types ==
                   std::vector<std::string>{"Length", "Length", "Angle"};
      });
  if (pose == metadata.functions.end()) {
    std::println(
        stderr, "Pose metadata did not expose readable length and angle types");
    return 1;
  }
  for (const auto& signature : metadata.functions) {
    if (signature.return_type.find('<') != std::string::npos ||
        std::any_of(signature.parameter_types.begin(),
                    signature.parameter_types.end(), [](const auto& type) {
                      return type.find('<') != std::string::npos;
                    })) {
      std::println(stderr, "metadata exposed a C++ template type for {}",
                   signature.name);
      return 1;
    }
  }
  return 0;
}

int test_expression_metadata_exposes_min_max() {
  EvaluationContext context;
  const auto metadata = context.get_expression_metadata();
  for (const auto* name : {"min", "max"}) {
    if (std::none_of(
            metadata.functions.begin(), metadata.functions.end(),
            [name](const auto& signature) { return signature.name == name; })) {
      std::println(stderr, "metadata is missing the {} function", name);
      return 1;
    }
  }
  return 0;
}

int test_draft_analysis_reports_geometry() {
  EvaluationContext context;
  const auto analysis = context.analyze("Pose(1 m, 2 m, 0 rad)");
  if (analysis.diagnostic || !analysis.value ||
      analysis.type != VariableType::pose || analysis.dimension ||
      !std::holds_alternative<wpi::math::Pose2d>(
          std::get<wpilib::expression::VariableValue>(*analysis.value))) {
    std::println(stderr,
                 "draft geometry result did not retain its concrete type");
    return 1;
  }
  return 0;
}

int test_draft_analysis_reports_boolean() {
  EvaluationContext context;
  const auto analysis = context.analyze("2 m > 1 m");
  if (analysis.diagnostic || !analysis.value ||
      !std::holds_alternative<bool>(*analysis.value) ||
      !std::get<bool>(*analysis.value) || analysis.type || analysis.dimension) {
    std::println(stderr, "draft boolean result was not represented correctly");
    return 1;
  }
  return 0;
}

int test_draft_analysis_reports_invalid_syntax() {
  EvaluationContext context;
  const auto analysis = context.analyze("1 + )");
  if (!analysis.diagnostic || analysis.value ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::syntax) {
    std::println(stderr, "invalid draft was not reported as a syntax error");
    return 1;
  }
  return 0;
}

int test_draft_syntax_error_offsets() {
  EvaluationContext context;
  for (const std::string source :
       {"1 +\n  )", "1 +\r\n  )", "\"\xC3\xA9\" + )"}) {
    const auto analysis = context.analyze(source);
    if (!analysis.diagnostic ||
        analysis.diagnostic->kind !=
            wpilib::expression::ExpressionDiagnostic::Kind::syntax ||
        analysis.diagnostic->offset != source.find(')')) {
      std::println(stderr, "draft syntax error had the wrong source offset");
      return 1;
    }
  }
  return 0;
}

int test_draft_validation_error_ranges() {
  auto context = make_namespace_context();
  for (const auto& [source, target] :
       std::array<std::pair<std::string_view, std::string_view>, 3>{
           {{"1 + unknownName", "unknownName"},
            {"field.missing + 1", "field.missing"},
            {"\"\xF0\x9F\x98\x80\" + unknownName", "unknownName"}}}) {
    const auto analysis = context.analyze(source);
    const auto start = source.find(target);
    if (!analysis.diagnostic ||
        analysis.diagnostic->kind !=
            wpilib::expression::ExpressionDiagnostic::Kind::evaluation ||
        analysis.diagnostic->offset != start ||
        analysis.diagnostic->end_offset != start + target.size()) {
      std::println(stderr, "draft validation error had the wrong source range");
      return 1;
    }
  }
  return 0;
}

int test_draft_analysis_reports_dimension_error() {
  EvaluationContext context;
  const auto analysis = context.analyze("1 m + 2 s");
  if (!analysis.diagnostic || analysis.value ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::evaluation ||
      analysis.diagnostic->message.empty()) {
    std::println(
        stderr,
        "incompatible dimensions did not produce an evaluation diagnostic");
    return 1;
  }
  return 0;
}

int test_incomplete_call_draft_analysis() {
  EvaluationContext context;
  const std::string source = "Pose(1 m, ";
  const auto analysis = context.analyze(source);
  if (!analysis.diagnostic ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::incomplete ||
      analysis.diagnostic->offset != source.size()) {
    std::println(stderr,
                 "unfinished call argument was not classified as incomplete");
    return 1;
  }
  return 0;
}

int test_incomplete_array_draft_analysis() {
  EvaluationContext context;
  const std::string source = "[1, ";
  const auto analysis = context.analyze(source);
  if (!analysis.diagnostic ||
      analysis.diagnostic->kind !=
          wpilib::expression::ExpressionDiagnostic::Kind::incomplete ||
      analysis.diagnostic->offset != source.size()) {
    std::println(stderr,
                 "unfinished array element was not classified as incomplete");
    return 1;
  }
  return 0;
}

int test_variable_definitions_evaluate_expression_kinds() {
  EvaluationContext context;
  context.set_variables({
      variable("script-base-id", "", "base", "2 m"),
      variable("script-offset-id", "", "offset", "3 ft"),
      variable("script-total-id", "", "total", "base + offset"),
      variable("script-pose-id", "", "pose", "Pose(3 m, 4 m, 90 deg)"),
      variable("script-heading-id", "", "heading", "pose.Rotation().Degrees()"),
      variable("script-target-x-id", "", "targetX", "pose.X()"),
      variable("script-shared-id", "", "shared", "4 m"),
      variable("script-extra-id", "", "extra", "1 m"),
      variable("script-combined-id", "", "combined", "total + extra"),
      variable("script-target-points-id", "", "target_points",
               "[Translation(0 m, 0 m), Translation(3 m, 4 m)]"),
      variable("script-magnitude-id", "", "magnitude", "abs(-2 m)"),
      variable("script-shorter-id", "", "shorter", "min(3 m, 2 m)"),
      variable("script-longer-id", "", "longer", "max(3 m, 2 m)"),
      variable("script-root-id", "", "root", "sqrt(9 m^2)"),
  });
  if (!evaluates_to(context, "base + offset", 2.9144, "m") ||
      !evaluates_to(context, "target_points[1].Y()", 4.0, "m") ||
      !evaluates_to(context, "Translation(2 m, 4 m).Nearest(target_points).X()",
                    3.0, "m") ||
      !evaluates_to(context, "magnitude", 2.0, "m") ||
      !evaluates_to(context, "shorter", 2.0, "m") ||
      !evaluates_to(context, "longer", 3.0, "m") ||
      !evaluates_to(context, "root", 3.0, "m")) {
    std::println(stderr, "variable definitions returned incorrect values");
    return 1;
  }
  return 0;
}

int test_variable_document_declarations() {
  const auto document = evaluate_variable_document(R"(
    // Explicit scalar dimensions and the parametric quantity type.
    count: Number = 3;
    distance: Length = 4 m;
    speed: LinVel = distance / 2 s;
    heading: Angle = 90 deg;
    custom_speed: Quantity("m/s") = 5 m/s;
    origin: Pose = Pose(1 m, 2 m, heading);
    point: Translation = Translation(distance, 0 m);
  )");
  if (!document.declarations.empty() &&
      std::any_of(document.declarations.begin(), document.declarations.end(),
                  [](const auto& declaration) {
                    return declaration.diagnostic.has_value();
                  })) {
    std::println(stderr, "valid declarations produced diagnostics");
    return 1;
  }
  try {
    if (!evaluates_to(document.context, "count", 3.0, "") ||
        !evaluates_to(document.context, "speed", 2.0, "m/s") ||
        !evaluates_to(document.context, "custom_speed", 5.0, "m/s") ||
        !evaluates_to(document.context, "origin.X()", 1.0, "m") ||
        !evaluates_to(document.context, "point.X()", 4.0, "m") ||
        document.definitions.size() != 7) {
      std::println(stderr, "declaration values or types were incorrect");
      return 1;
    }
  } catch (const std::exception& error) {
    std::println(stderr, "declaration evaluation failed: {}", error.what());
    return 1;
  }
  const auto inferred = evaluate_variable_document(R"(
    width = 4 m;
    namespace robot {
      origin = Pose(width, 0 m);
      speed = width / 2 s;
    }
    bad: Length = 2 s;
    independent = 3 m;
  )");
  if (inferred.declarations.size() != 5 ||
      inferred.declarations[0].diagnostic ||
      inferred.declarations[1].diagnostic ||
      inferred.declarations[2].diagnostic ||
      !inferred.declarations[3].diagnostic ||
      inferred.declarations[4].diagnostic ||
      !evaluates_to(inferred.context, "robot.speed", 2.0, "m/s") ||
      !evaluates_to(inferred.context, "robot.origin.X()", 4.0, "m")) {
    std::println(stderr, "inferred declaration types or diagnostics are wrong");
    return 1;
  }
  wpilib::expression::VariableDocumentEvaluator evaluator;
  const auto first = evaluator.evaluate("value = 1 m; other = 3 m;");
  const auto changed = evaluator.evaluate("value = 1 s; other = 3 m;");
  if (first.declarations[0].diagnostic || changed.declarations[0].diagnostic ||
      evaluator.last_reused_count() != 1 ||
      !evaluates_to(changed.context, "value", 1.0, "s")) {
    std::println(stderr, "inferred type did not update after an edit");
    return 1;
  }
  const auto recovery = evaluate_variable_document(
      "first = 1 m\nnext = 2 m; typed: Length = 3 m;");
  if (recovery.declarations.size() != 3 ||
      !recovery.declarations[0].diagnostic ||
      recovery.declarations[1].diagnostic ||
      recovery.declarations[2].diagnostic) {
    std::println(stderr, "untyped declaration recovery failed");
    return 1;
  }
  return 0;
}

bool same_variable_document(
    const wpilib::expression::VariableDocumentResult& actual,
    const wpilib::expression::VariableDocumentResult& expected) {
  if (actual.declarations.size() != expected.declarations.size() ||
      actual.definitions.size() != expected.definitions.size()) {
    return false;
  }
  for (std::size_t i = 0; i < actual.declarations.size(); ++i) {
    const auto& a = actual.declarations[i];
    const auto& b = expected.declarations[i];
    if (a.id != b.id || a.namespace_path != b.namespace_path ||
        a.name != b.name || a.type_name != b.type_name ||
        a.expression != b.expression || a.range.start != b.range.start ||
        a.range.end != b.range.end ||
        a.diagnostic.has_value() != b.diagnostic.has_value()) {
      return false;
    }
    if (a.diagnostic &&
        (a.diagnostic->kind != b.diagnostic->kind ||
         a.diagnostic->message != b.diagnostic->message ||
         a.diagnostic->range.start != b.diagnostic->range.start ||
         a.diagnostic->range.end != b.diagnostic->range.end)) {
      return false;
    }
  }
  for (std::size_t i = 0; i < actual.definitions.size(); ++i) {
    const auto& a = actual.definitions[i];
    const auto& b = expected.definitions[i];
    if (a.definition.id != b.definition.id ||
        a.definition.namespace_path != b.definition.namespace_path ||
        a.definition.name != b.definition.name ||
        a.definition.expression != b.definition.expression ||
        a.type != b.type ||
        !std::holds_alternative<units::precise_measurement>(a.value) ||
        !std::holds_alternative<units::precise_measurement>(b.value)) {
      return false;
    }
    const auto& av = std::get<units::precise_measurement>(a.value);
    const auto& bv = std::get<units::precise_measurement>(b.value);
    if (av.value() != bv.value() || av.units() != bv.units() ||
        actual.context.find_references(a.definition.id) !=
            expected.context.find_references(b.definition.id)) {
      return false;
    }
  }
  return true;
}

int test_incremental_variable_document() {
  EvaluationContext base;
  base.set_variable("base_length", from(4.0, units::precise::m));
  wpilib::expression::VariableDocumentEvaluator evaluator{base};
  const std::vector<std::string> edits{
      "namespace field { a: Length = base_length; b: Length = field.a + 1 m; }"
      " c: Length = field.b + 1 m; independent: Length = 7 m;",
      "namespace field { a: Length = base_length + 10 m; b: Length = field.a + "
      "1 m; }"
      " c: Length = field.b + 1 m; independent: Length = 7 m;",
      "namespace field { a: Length = base_length + 10 m; b: Length = 2 m; }"
      " c: Length = field.b + 1 m; independent: Length = 7 m;",
      "namespace field { a: Length = base_length + 20 m; b: Length = 2 m; }"
      " c: Length = field.b + 1 m; independent: Length = 7 m;",
      "namespace field { a: Length = 2 s; b: Length = field.a + 1 m; }"
      " c: Length = field.b + 1 m; independent: Length = 7 m;",
      "namespace field { a: Length = ; b: Length = field.a + 1 m; }"
      " c: Length = field.b + 1 m; independent: Length = 7 m;",
      "namespace field { a: Length = 9 m; b: Length = field.a + 1 m; }"
      " c: Length = field.b + 1 m; independent: Length = 7 m;",
      "namespace field { a: Length = 9 m; b: Length = field.newname; }"
      " c: Length = field.b + 1 m; independent: Length = 7 m;",
      "namespace field { a: Length = 9 m; newname: Length = field.a; }"
      " c: Length = field.newname; independent: Length = 7 m;",
      "namespace field { newname: Length = field.a; a: Length = 9 m; }"
      " c: Length = field.newname; independent: Length = 7 m;",
      "namespace field { a: Time = 9 s; } independent: Length = 7 m;",
      "namespace base_length { item: Length = 3 m; } independent: Length = 7 "
      "m;",
      "independent: Length = base_length; other: Length = 2 m;",
      "independent: Length = base_length; other: Length = 20 m;",
      "independent: Quantity(\"s\") = 2 s; other: Length = 20 m;",
      "independent: Quantity(\"m\") = 2 m; other: Length = 20 m;",
      "value: Length = base_length;",
      "namespace base_length {} value: Length = base_length;"};
  const auto original = evaluator.evaluate(edits.front());
  base.set_variable("base_length", from(30.0, units::precise::m));
  EvaluationContext original_base;
  original_base.set_variable("base_length", from(4.0, units::precise::m));
  const std::vector<std::size_t> reuse_counts{4, 1, 2, 3, 0, 0, 1, 0, 0,
                                              0, 0, 0, 0, 1, 0, 0, 0, 0};
  for (std::size_t index = 0; index < edits.size(); ++index) {
    const auto& source = edits[index];
    const auto actual = evaluator.evaluate(source);
    const auto expected = evaluate_variable_document(source, original_base);
    if (!same_variable_document(actual, expected) ||
        evaluator.last_reused_count() != reuse_counts[index]) {
      std::println(stderr, "incremental document differs for: {}", source);
      return 1;
    }
  }
  if (!evaluates_to(original.context, "c", 6.0, "m") ||
      !evaluates_to(base, "base_length", 30.0, "m")) {
    std::println(stderr, "incremental evaluation changed a published snapshot");
    return 1;
  }

  wpilib::expression::VariableDocumentEvaluator geometry;
  auto geometry_snapshot = geometry.evaluate(
      "anchor: Translation = Translation(3 m, 4 m);"
      " distance: Length = anchor.Norm();"
      " untouched: Pose = Pose(7 m, 0 m, 0 deg);");
  geometry_snapshot.context.set_variable(
      "anchor", wpi::math::Translation2d{wpi::units::meter_t{99},
                                         wpi::units::meter_t{0}});
  const auto geometry_edit = geometry.evaluate(
      "anchor: Translation = Translation(6 m, 8 m);"
      " distance: Length = anchor.Norm();"
      " untouched: Pose = Pose(7 m, 0 m, 0 deg);");
  if (geometry.last_reused_count() != 1 ||
      !evaluates_to(geometry_edit.context, "distance", 10.0, "m") ||
      !evaluates_to(geometry_edit.context, "untouched.X()", 7.0, "m")) {
    std::println(stderr,
                 "geometry dependencies or snapshots were not isolated");
    return 1;
  }
  const auto geometry_unchanged = geometry.evaluate(
      "anchor: Translation = Translation(6 m, 8 m);"
      " distance: Length = anchor.Norm() + 1 m;"
      " untouched: Pose = Pose(7 m, 0 m, 0 deg);");
  if (geometry.last_reused_count() != 2 ||
      !evaluates_to(geometry_unchanged.context, "anchor.X()", 6.0, "m") ||
      !evaluates_to(geometry_unchanged.context, "distance", 11.0, "m")) {
    std::println(stderr, "cached geometry was not reused safely");
    return 1;
  }
  return 0;
}

int test_incremental_variable_document_published_base() {
  EvaluationContext base;
  base.set_variable("zone", from(7.0, units::precise::m));
  base.set_variable("base_length", from(5.0, units::precise::m));
  wpilib::expression::VariableDocumentEvaluator evaluator{base};
  wpilib::expression::VariableDocumentResult result;
  auto check = [&](std::string_view source, const EvaluationContext& current,
                   std::size_t reused) {
    const auto expected = evaluate_variable_document(source, current);
    auto actual = evaluator.evaluate(source, current);
    if (!same_variable_document(actual, expected) ||
        evaluator.last_reused_count() != reused) {
      std::println(stderr, "published-base evaluation differs for: {}", source);
      return false;
    }
    result = std::move(actual);
    return true;
  };
  constexpr std::string_view initial =
      "namespace zone { member: Length = 2 m; }"
      " kept: Length = base_length; other: Length = 3 m;";
  constexpr std::string_view edit =
      "namespace zone { member: Length = 2 m; }"
      " kept: Length = base_length + 1 m; other: Length = 3 m;";
  constexpr std::string_view removed =
      "kept: Length = zone; other: Length = 3 m;";
  constexpr std::string_view valid =
      "kept: Length = base_length; other: Length = 3 m;";
  constexpr std::string_view invalid =
      "kept: Length = 2 s; other: Length = 3 m;";
  constexpr std::string_view changed =
      "kept: Length = base_length; other: Length = 4 m;";

  if (!check(initial, base, 0) || !check(edit, result.context, 2) ||
      !evaluates_to(result.context, "kept", 6.0, "m") ||
      !check(removed, result.context, 0) ||
      !result.declarations[0].diagnostic ||
      !result.context.analyze("zone").diagnostic ||
      !check(valid, result.context, 0) || !check(invalid, result.context, 0) ||
      !result.declarations[0].diagnostic ||
      !evaluates_to(result.context, "other", 3.0, "m") ||
      !check(valid, result.context, 0) || !check(changed, result.context, 1)) {
    std::println(stderr, "published base or invalid draft handling failed");
    return 1;
  }

  auto fork = evaluator;
  constexpr std::string_view fork_edit =
      "kept: Length = base_length; other: Length = 100 m;";
  const auto fork_result = fork.evaluate(fork_edit, result.context);
  if (!same_variable_document(
          fork_result, evaluate_variable_document(fork_edit, result.context)) ||
      fork.last_reused_count() != 1 ||
      !evaluates_to(fork_result.context, "other", 100.0, "m") ||
      !check(changed, result.context, 2)) {
    std::println(stderr, "copied evaluators did not isolate their histories");
    return 1;
  }

  auto externally_changed = result.context;
  externally_changed.set_variable("base_length", from(30.0, units::precise::m));
  if (!check(changed, externally_changed, 0) ||
      !evaluates_to(result.context, "kept", 30.0, "m") ||
      !check(changed, result.context, 2)) {
    std::println(stderr, "externally changed base reused stale values");
    return 1;
  }

  const auto fixed = evaluator.evaluate(changed);
  if (!same_variable_document(fixed,
                              evaluate_variable_document(changed, base)) ||
      evaluator.last_reused_count() != 0 ||
      !evaluates_to(fixed.context, "kept", 5.0, "m") ||
      !check(changed, fixed.context, 2)) {
    std::println(stderr, "switching base modes changed their semantics");
    return 1;
  }

  std::atomic<bool> failed{false};
  auto concurrent_evaluator = evaluator;
  auto current = result.context;
  std::thread edits([&] {
    try {
      for (int i = 0; i < 12; ++i) {
        const auto text =
            "kept: Length = base_length; other: Length = " + std::to_string(i) +
            " m;";
        auto next = concurrent_evaluator.evaluate(text, current);
        if (concurrent_evaluator.last_reused_count() != 1 ||
            !evaluates_to(next.context, "other", static_cast<double>(i), "m")) {
          failed = true;
        }
        current = std::move(next.context);
      }
    } catch (const std::exception&) {
      failed = true;
    }
  });
  std::thread reads([&] {
    try {
      for (int i = 0; i < 12; ++i) {
        if (!evaluates_to(base, "base_length", 5.0, "m")) {
          failed = true;
        }
      }
    } catch (const std::exception&) {
      failed = true;
    }
  });
  edits.join();
  reads.join();
  if (failed) {
    std::println(stderr, "shared cached interpreter leaked concurrent state");
    return 1;
  }
  return 0;
}

int test_variable_document_recovery_and_duplicates() {
  const auto document = evaluate_variable_document(R"(
    owned: Length = ;
    unsupported: Bogus = 1;
    unsupported: Length = 2 m;
    missing_terminator: Length = 1 m
      recovered: Length = 3 m;
    after: Length = 6 m;
  )");
  if (document.declarations.size() != 6 ||
      document.declarations[0].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::syntax ||
      document.declarations[1].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::invalid_type ||
      document.declarations[2].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::duplicate ||
      document.declarations[3].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::syntax ||
      document.declarations[4].diagnostic ||
      document.declarations[5].diagnostic ||
      !evaluates_to(document.context, "recovered", 3.0, "m") ||
      !evaluates_to(document.context, "after", 6.0, "m")) {
    std::println(stderr,
                 "malformed declarations were not recovered as expected");
    return 1;
  }
  const auto& range = document.declarations[0].diagnostic->range;
  if (range.start >= range.end || range.end > std::string_view{R"(
    owned: Length = ;
    unsupported: Bogus = 1;
    unsupported: Length = 2 m;
    missing_terminator: Length = 1 m
      recovered: Length = 3 m;
    after: Length = 6 m;
  )"}
                                                  .size()) {
    std::println(stderr, "declaration diagnostic range was invalid");
    return 1;
  }
  return 0;
}

int test_variable_document_partial_dependencies() {
  const auto document = evaluate_variable_document(R"(
    invalid: Length = 3 s;
    dependent: Length = invalid + 1 m;
    independent: Number = 42;
    downstream: Length = dependent + 2 m;
  )");
  if (document.declarations.size() != 4 ||
      document.declarations[0].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::evaluation ||
      document.declarations[1].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::unavailable_dependency ||
      document.declarations[3].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::unavailable_dependency ||
      !evaluates_to(document.context, "independent", 42.0, "") ||
      document.definitions.size() != 1) {
    std::println(stderr,
                 "partial declaration evaluation lost independent values");
    return 1;
  }
  return 0;
}

int test_variable_document_replaces_previous_definitions() {
  EvaluationContext base;
  base.set_variable("base_length", from(3.0, units::precise::m));
  base.set_variables({variable("old-id", "", "old", "1 m")});
  const auto replaced =
      evaluate_variable_document("current: Length = base_length + 2 m;", base);
  if (!evaluates_to(replaced.context, "current", 5.0, "m") ||
      !evaluates_to(replaced.context, "base_length", 3.0, "m") ||
      replaced.context.analyze("old").diagnostic == std::nullopt ||
      replaced.definitions.size() != 1) {
    std::println(stderr, "document replacement retained stale definitions");
    return 1;
  }
  const auto invalid =
      evaluate_variable_document("current: Length = 2 s;", base);
  if (!invalid.definitions.empty() || invalid.declarations.size() != 1 ||
      !invalid.declarations[0].diagnostic ||
      !evaluates_to(invalid.context, "base_length", 3.0, "m")) {
    std::println(stderr, "invalid replacement restored stale definitions");
    return 1;
  }
  const auto changed =
      evaluate_variable_document("current: Time = 2 s;", replaced.context);
  const auto empty = evaluate_variable_document("", replaced.context);
  if (changed.declarations[0].diagnostic ||
      !evaluates_to(changed.context, "current", 2.0, "s") ||
      !empty.definitions.empty() ||
      !evaluates_to(replaced.context, "current", 5.0, "m")) {
    std::println(stderr,
                 "replacement preserved a previous type or changed base");
    return 1;
  }
  EvaluationContext globals;
  globals.set_variable("owned", from(7.0, units::precise::m));
  const auto no_fallback = evaluate_variable_document(
      "owned: Length = 3 s; dependent: Length = owned;", globals);
  if (!no_fallback.context.analyze("owned").diagnostic ||
      no_fallback.definitions.size() != 0 ||
      !no_fallback.declarations[1].diagnostic ||
      !evaluates_to(globals, "owned", 7, "m")) {
    std::println(stderr, "failed declaration fell back to a base global");
    return 1;
  }
  return 0;
}

int test_variable_document_namespaces_and_builtins() {
  const auto document = evaluate_variable_document(R"(
    base: Length = 100 m;
    namespace robot {
      /* namespace declarations may span lines */
      local: Length = 2 m;
      namespace arm {
        inherited: Length = base * 2;
      }
      spacing: Length = 3 m;
      qualified_spacing: Length = robot.spacing + 1 m;
      builtin_unit: Length = 3 m;
    }
  )");
  if (std::any_of(document.declarations.begin(), document.declarations.end(),
                  [](const auto& declaration) {
                    return declaration.diagnostic.has_value();
                  }) ||
      !evaluates_to(document.context, "robot.arm.inherited", 200.0, "m") ||
      !evaluates_to(document.context, "robot.qualified_spacing", 4.0, "m")) {
    std::println(stderr, "qualified namespace lookup failed");
    return 1;
  }
  return 0;
}

bool document_has_diagnostic(
    const wpilib::expression::VariableDocumentResult& document,
    std::string_view name, VariableDocumentDiagnostic::Kind kind) {
  const auto found = std::find_if(
      document.declarations.begin(), document.declarations.end(),
      [&](const auto& declaration) { return declaration.name == name; });
  if (found != document.declarations.end() && found->diagnostic &&
      found->diagnostic->kind == kind) {
    return true;
  }
  std::println(stderr, "missing expected diagnostic for '{}'", name);
  return false;
}

int test_variable_document_qualified_members() {
  const auto document = evaluate_variable_document(R"(
    width: Length = 28 in;
    namespace field {
      target: Pose = Pose(width, 2 m, 90 deg);
      coordinate: Length = field.target.X();
      namespace corners {
        offset: Length = 1 m;
        start: Pose = Pose(3 m, 4 m, 0 deg);
        marker: Number = 100;
      }
      relative: Length = field.corners.offset;
      relative_member: Length = field.corners.start.X();
      qualified_marker: Number = field.corners.marker;
      namespace deeper {
        inherited: Length = field.target.Translation().Norm();
        method_argument: Length = field.target.Distance(Pose(width, 2 m, 0 deg));
      }
      e3: Length = 7 m;
      scientific: Length = 2e3 m;
    }
  )");
  for (const auto& declaration : document.declarations) {
    if (declaration.diagnostic) {
      std::println(stderr, "{}: {}", declaration.name,
                   declaration.diagnostic->message);
      return 1;
    }
  }
  if (!evaluates_to(document.context, "field.coordinate", 0.7112, "m") ||
      !evaluates_to(document.context, "field.relative", 1, "m") ||
      !evaluates_to(document.context, "field.relative_member", 3, "m") ||
      !evaluates_to(document.context, "field.qualified_marker", 100, "") ||
      !evaluates_to(document.context, "field.deeper.method_argument", 0, "m") ||
      !evaluates_to(document.context, "field.scientific", 2000, "m")) {
    return 1;
  }
  const auto invalid = evaluate_variable_document(R"(
    namespace field {
      target: Pose = 3 m;
      coordinate: Length = field.target.X();
      chained: Length = field.coordinate + 1 m;
      valid: Length = 4 m;
    }
  )");
  const auto unqualified = evaluate_variable_document(R"(
    width: Length = 5 m;
    namespace field {
      target: Length = 2 m;
      bare: Length = target;
      root_value: Length = width;
      namespace corners { offset: Length = 3 m; }
      relative: Length = corners.offset;
      qualified: Length = field.corners.offset;
      self: Length = field.self;
      future: Length = field.later;
      later: Length = 4 m;
    }
  )");
  return document_has_diagnostic(
             invalid, "coordinate",
             VariableDocumentDiagnostic::Kind::unavailable_dependency) &&
                 document_has_diagnostic(invalid, "chained",
                                         VariableDocumentDiagnostic::Kind::
                                             unavailable_dependency) &&
                 evaluates_to(invalid.context, "field.valid", 4, "m") &&
                 document_has_diagnostic(
                     unqualified, "bare",
                     VariableDocumentDiagnostic::Kind::evaluation) &&
                 document_has_diagnostic(
                     unqualified, "relative",
                     VariableDocumentDiagnostic::Kind::evaluation) &&
                 document_has_diagnostic(
                     unqualified, "self",
                     VariableDocumentDiagnostic::Kind::forward_reference) &&
                 document_has_diagnostic(
                     unqualified, "future",
                     VariableDocumentDiagnostic::Kind::forward_reference) &&
                 evaluates_to(unqualified.context, "field.root_value", 5,
                              "m") &&
                 evaluates_to(unqualified.context, "field.qualified", 3, "m") &&
                 evaluates_to(unqualified.context, "field.later", 4, "m")
             ? 0
             : 1;
}

int test_variable_document_nested_names_and_fallback() {
  const auto document = evaluate_variable_document(R"(
    namespace child {
      width: Length = 2 m;
      explicit_value: Length = child.width;
      root_forward: Length = width;
      namespace grandchild {
        width: Length = 3 m;
        value: Length = child.grandchild.width;
      }
    }
    width: Length = 4 m;
    root_value: Length = width;
    namespace child { root_after: Length = width; }
    first: Bogus = 2;
    first: Length = 8 m;
    dependent: Length = first;
    valid: Number = 9;
  )");
  return document_has_diagnostic(
             document, "dependent",
             VariableDocumentDiagnostic::Kind::unavailable_dependency) &&
                 document_has_diagnostic(
                     document, "root_forward",
                     VariableDocumentDiagnostic::Kind::forward_reference) &&
                 evaluates_to(document.context, "child.width", 2, "m") &&
                 evaluates_to(document.context, "child.explicit_value", 2,
                              "m") &&
                 evaluates_to(document.context, "child.grandchild.width", 3,
                              "m") &&
                 evaluates_to(document.context, "child.grandchild.value", 3,
                              "m") &&
                 evaluates_to(document.context, "width", 4, "m") &&
                 evaluates_to(document.context, "root_value", 4, "m") &&
                 evaluates_to(document.context, "child.root_after", 4, "m") &&
                 evaluates_to(document.context, "valid", 9, "")
             ? 0
             : 1;
}

int test_variable_document_quantity_units() {
  const auto document = evaluate_variable_document(R"(
    speed: Quantity(/* distance */ "m/s" /* duration */) = 3 m / s;
    invalid: Quantity("not_a_real_unit_xyz") = 1;
    dependent: Number = invalid;
    inertia: Quantity("kg*m^2") = 2 kg * m^2;
    density: Quantity("kg/m^3") = 5 kg / m^3;
    current: Current = 2 A;
    torque_constant: KT = 3 Nm / A;
    velocity_constant: KV = 4 V / (rad / s);
    valid: Number = 4;
  )");
  return document_has_diagnostic(
             document, "invalid",
             VariableDocumentDiagnostic::Kind::invalid_type) &&
                 document_has_diagnostic(document, "dependent",
                                         VariableDocumentDiagnostic::Kind::
                                             unavailable_dependency) &&
                 evaluates_to(document.context, "speed", 3, "m/s") &&
                 evaluates_to(document.context, "inertia", 2, "kg*m^2") &&
                 evaluates_to(document.context, "density", 5, "kg/m^3") &&
                 evaluates_to(document.context, "current", 2, "A") &&
                 evaluates_to(document.context, "torque_constant", 3, "Nm/A") &&
                 evaluates_to(document.context, "velocity_constant", 4,
                              "V*s/rad")
             ? 0
             : 1;
}

int test_variable_document_cycles_and_recovery() {
  const auto document = evaluate_variable_document(R"(
    namespace field {
      left: Length = field.right;
      right: Length = field.left;
      dependent: Length = field.left;
      missing: Length = 2 m
    }
    missing: Length = field.missing;
    valid: Length = 3 m;
    malformed: Length = { 1 m;
    after: Length = 4 m;
  )");
  return document_has_diagnostic(
             document, "left",
             VariableDocumentDiagnostic::Kind::forward_reference) &&
                 document_has_diagnostic(document, "right",
                                         VariableDocumentDiagnostic::Kind::
                                             unavailable_dependency) &&
                 document_has_diagnostic(document, "dependent",
                                         VariableDocumentDiagnostic::Kind::
                                             unavailable_dependency) &&
                 evaluates_to(document.context, "valid", 3, "m") &&
                 evaluates_to(document.context, "after", 4, "m")
             ? 0
             : 1;
}

int test_variable_document_namespace_collisions() {
  const auto document = evaluate_variable_document(R"(
    namespace pi { unavailable: Length = 2 m; }
    namespace conflict { member: Length = 3 m; }
    conflict: Length = 2 m;
    dependent: Length = conflict.member;
    var: Number = 2;
    valid: Number = 5;
    )"
                                                   "/"
                                                   "* unterminated\n");
  const auto nested = evaluate_variable_document(R"(
    namespace robot {
      m: Length = 3 m;
      pi: Number = 2;
      X: Number = 4;
      dependent: Length = robot.m;
      namespace sin { blocked: Length = 2 m; }
      namespace m { blocked_unit: Length = 2 m; }
      valid: Length = 3 m;
    }
  )");
  return document_has_diagnostic(
             document, "unavailable",
             VariableDocumentDiagnostic::Kind::evaluation) &&
                 document_has_diagnostic(document, "member",
                                         VariableDocumentDiagnostic::Kind::
                                             unavailable_dependency) &&
                 document_has_diagnostic(document, "dependent",
                                         VariableDocumentDiagnostic::Kind::
                                             unavailable_dependency) &&
                 document_has_diagnostic(
                     document, "var",
                     VariableDocumentDiagnostic::Kind::evaluation) &&
                 evaluates_to(document.context, "valid", 5, "") &&
                 document_has_diagnostic(
                     nested, "m",
                     VariableDocumentDiagnostic::Kind::evaluation) &&
                 document_has_diagnostic(
                     nested, "pi",
                     VariableDocumentDiagnostic::Kind::evaluation) &&
                 document_has_diagnostic(
                     nested, "X",
                     VariableDocumentDiagnostic::Kind::evaluation) &&
                 document_has_diagnostic(nested, "dependent",
                                         VariableDocumentDiagnostic::Kind::
                                             unavailable_dependency) &&
                 document_has_diagnostic(
                     nested, "blocked",
                     VariableDocumentDiagnostic::Kind::evaluation) &&
                 document_has_diagnostic(
                     nested, "blocked_unit",
                     VariableDocumentDiagnostic::Kind::evaluation) &&
                 evaluates_to(nested.context, "robot.valid", 3, "m")
             ? 0
             : 1;
}

int test_variable_document_explicit_types() {
  const auto document = evaluate_variable_document(R"(
    acceleration: LinAcc = 2 m / s^2;
    angular_speed: AngVel = 3 rad / s;
    angular_acceleration: AngAcc = 4 rad / s^2;
    duration: Time = 5 s;
    mass: Mass = 6 kg;
    torque: Torque = 7 Nm;
    inertia: MoI = 8 kg * m^2;
    rotation: Rotation = Rotation(90 deg);
    transform: Transform = Transform(1 m, 2 m, 0 deg);
    rectangle: Rectangle = Rectangle(Pose(), 2 m, 3 m);
    ellipse: Ellipse = Ellipse(0 m, 0 m, 1 m);
    polygon: Polygon = [Translation(), Translation(1 m, 0 m),
                       Translation(0 m, 1 m)];
  )");
  for (const auto& declaration : document.declarations) {
    if (declaration.diagnostic) {
      std::println(stderr, "{}: {}", declaration.name,
                   declaration.diagnostic->message);
      return 1;
    }
  }
  return document.definitions.size() == 12 &&
                 evaluates_to(document.context, "acceleration", 2, "m/s^2") &&
                 evaluates_to(document.context, "angular_speed", 3, "rad/s") &&
                 evaluates_to(document.context, "angular_acceleration", 4,
                              "rad/s^2") &&
                 evaluates_to(document.context, "duration", 5, "s") &&
                 evaluates_to(document.context, "mass", 6, "kg") &&
                 evaluates_to(document.context, "torque", 7, "Nm") &&
                 evaluates_to(document.context, "inertia", 8, "kg*m^2")
             ? 0
             : 1;
}

int test_variable_document_first_invalid_and_ranges() {
  constexpr std::string_view source =
      "// comment\nnamespace field { width: Length = ; width: Length = 2 m; "
      "dependent: Length = field.width; }\nvalid: Length = 3 m;";
  const auto document = evaluate_variable_document(source);
  if (document.declarations.size() != 4 ||
      document.declarations[0].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::syntax ||
      document.declarations[1].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::duplicate ||
      document.declarations[2].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::unavailable_dependency ||
      document.definitions.size() != 1) {
    return 1;
  }
  const auto& range = document.declarations[0].diagnostic->range;
  if (source.substr(range.start, range.end - range.start) !=
      "width: Length = ;") {
    std::println(stderr, "document range did not match original source");
    return 1;
  }
  const auto missing_type = evaluate_variable_document(
      "owned: = 1; owned: Length = 2 m; dependent: Length = owned; "
      "valid: Length = 3 m;");
  if (!document_has_diagnostic(missing_type, "owned",
                               VariableDocumentDiagnostic::Kind::syntax) ||
      missing_type.declarations[1].diagnostic->kind !=
          VariableDocumentDiagnostic::Kind::duplicate ||
      !document_has_diagnostic(
          missing_type, "dependent",
          VariableDocumentDiagnostic::Kind::unavailable_dependency) ||
      !evaluates_to(missing_type.context, "valid", 3, "m")) {
    return 1;
  }
  const auto missing_quote = evaluate_variable_document(
      "broken: Quantity(\"m/s; valid: Length = 2 m;");
  if (!document_has_diagnostic(missing_quote, "broken",
                               VariableDocumentDiagnostic::Kind::syntax) ||
      !evaluates_to(missing_quote.context, "valid", 2, "m")) {
    return 1;
  }
  EvaluationContext globals;
  globals.set_variable("later", from(9, units::precise::m));
  const auto forward = evaluate_variable_document(R"(
    early: Length = later;
    self: Length = self;
    namespace field {
      before: Length = field.after;
      after: Length = 2 m;
      previous: Length = field.after;
    }
    later: Length = 3 m;
    independent: Length = 4 m;
  )",
                                                  globals);
  if (!document_has_diagnostic(
          forward, "early",
          VariableDocumentDiagnostic::Kind::forward_reference) ||
      !document_has_diagnostic(
          forward, "self",
          VariableDocumentDiagnostic::Kind::forward_reference) ||
      !document_has_diagnostic(
          forward, "before",
          VariableDocumentDiagnostic::Kind::forward_reference) ||
      !evaluates_to(forward.context, "field.previous", 2, "m") ||
      !evaluates_to(forward.context, "later", 3, "m") ||
      !evaluates_to(forward.context, "independent", 4, "m")) {
    return 1;
  }
  return 0;
}

int test_namespaced_geometry_definitions() {
  EvaluationContext setup;
  try {
    setup.set_variables({
        variable("base-id", "", "base", "2 m"),
        variable("offset-id", "", "offset", "3 ft"),
        variable("total-id", "", "total", "base + offset"),
        variable("pose-id", "", "pose", "Pose(3 m, 4 m, 90 deg)"),
        variable("gain-id", "", "gain", "2"),
        variable("heading-id", "", "heading", "pose.Rotation().Degrees()"),
        variable("targetX-id", "", "targetX", "pose.X()"),
        variable("shared-id", "", "shared", "4 m"),
        variable("extra-id", "", "extra", "1 m"),
        variable("combined-id", "", "combined", "total + extra"),
        variable("origin-id", "field.points", "origin",
                 "Pose(0 m, 0 m, 0 deg)"),
        variable("center-box-id", "field.points", "center_box",
                 "[Translation(-1 m, -1 m), Translation(1 m, -1 m), "
                 "Translation(1 m, 1 m)]"),
        variable("box-id", "field.points", "box",
                 "Rectangle(field.points.origin, 2 m, 2 m)"),
    });
  } catch (const std::exception& error) {
    std::println(stderr, "variable load failed: {}", error.what());
    return 1;
  }
  auto setup_variables = setup.get_variables();
  auto polygon = std::find_if(
      setup_variables.begin(), setup_variables.end(),
      [](const auto& value) { return value.definition.id == "center-box-id"; });
  if (polygon == setup_variables.end() ||
      polygon->type != VariableType::polygon ||
      !std::holds_alternative<wpi::math::Polygon2d>(polygon->value) ||
      std::get<wpi::math::Polygon2d>(polygon->value).size() != 3) {
    std::println(stderr, "translation vertex list was not exposed as Polygon");
    return 1;
  }
  auto check_setup_expression = [&](std::string_view expression,
                                    double expected, std::string_view unit) {
    try {
      return evaluates_to(setup, expression, expected, unit);
    } catch (const std::exception& error) {
      std::println(stderr, "setup expression '{}' threw: {}", expression,
                   error.what());
      throw;
    }
  };
  try {
    if (!check_setup_expression("base + offset", 2.9144, "m") ||
        !check_setup_expression("total", 2.9144, "m") ||
        !check_setup_expression("pose.X()", 3.0, "m") ||
        !check_setup_expression("pose.Rotation().Degrees()", 90.0, "deg") ||
        !check_setup_expression("pose.Rotation().Degrees() / deg", 90.0, "") ||
        !check_setup_expression("heading", 90.0, "deg") ||
        !check_setup_expression("targetX", 3.0, "m") ||
        !check_setup_expression("gain", 2.0, "") ||
        !check_setup_expression("shared", 4.0, "m") ||
        !check_setup_expression("combined", 3.9144, "m") ||
        !check_setup_expression("field.points.center_box[0].Y()", -1.0, "m") ||
        !check_setup_expression("field.points.center_box.Size()", 3.0, "") ||
        !check_setup_expression(
            "field.points.center_box.Nearest(Translation(3 m, 1 m)).X()", 1.0,
            "m") ||
        !check_setup_expression("field.points.box.XWidth()", 2.0, "m")) {
      std::println(stderr, "setup script returned incorrect variables");
      return 1;
    }
  } catch (const std::exception& error) {
    std::println(stderr, "setup expression evaluation threw: {}", error.what());
    return 1;
  }
  return 0;
}

int test_variable_definition_replacement_is_atomic() {
  EvaluationContext setup;
  setup.set_variables({variable("base-id", "", "base", "2 m")});
  bool setup_failure_rejected = false;
  try {
    auto definitions = get_definitions(setup);
    definitions.push_back(variable("invalid-id", "", "invalid", "1 m + 2 s"));
    setup.set_variables(std::move(definitions));
  } catch (const std::exception&) {
    setup_failure_rejected = true;
  }
  if (!setup_failure_rejected || !evaluates_to(setup, "base", 2.0, "m")) {
    std::println(stderr, "failed variable replacement changed the context");
    return 1;
  }
  return 0;
}

int test_quantity_dimension_is_preserved_across_updates() {
  EvaluationContext setup;
  setup.set_variables({variable("base-id", "", "base", "2 m")});
  bool quantity_type_change_rejected = false;
  try {
    auto definitions = get_definitions(setup);
    for (auto& definition : definitions) {
      if (definition.id == "base-id") {
        definition.expression = "2 s";
      }
    }
    setup.set_variables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    quantity_type_change_rejected = true;
  }
  if (!quantity_type_change_rejected ||
      !evaluates_to(setup, "base", 2.0, "m")) {
    std::println(stderr,
                 "quantity dimension changed or its cached value was lost");
    return 1;
  }
  bool variable_type_change_rejected = false;
  try {
    auto definitions = get_definitions(setup);
    for (auto& definition : definitions) {
      if (definition.id == "base-id") {
        definition.expression = "1 s";
      }
    }
    setup.set_variables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    variable_type_change_rejected = true;
  }
  if (!variable_type_change_rejected ||
      !evaluates_to(setup, "base", 2.0, "m")) {
    std::println(
        stderr,
        "set_variable changed a declared dimension or its cached value");
    return 1;
  }
  return 0;
}

int test_variable_dependency_cycles_are_rejected() {
  EvaluationContext setup;
  setup.set_variables({variable("base-id", "", "base", "2 m")});
  bool cyclic_setup_rejected = false;
  try {
    setup.set_variables({variable("left-id", "", "left", "right"),
                         variable("right-id", "", "right", "left")});
  } catch (const std::invalid_argument&) {
    cyclic_setup_rejected = true;
  }
  if (!cyclic_setup_rejected || !evaluates_to(setup, "base", 2.0, "m")) {
    std::println(
        stderr,
        "cyclic variable dependency was accepted or changed the context");
    return 1;
  }
  return 0;
}

int test_unsupported_variable_values_are_rejected() {
  EvaluationContext setup;
  setup.set_variables({variable("base-id", "", "base", "2 m")});
  bool unsupported_setup_rejected = false;
  try {
    auto definitions = get_definitions(setup);
    definitions.push_back(variable("bad-id", "", "bad", "[1, 2]"));
    setup.set_variables(std::move(definitions));
  } catch (const std::exception&) {
    unsupported_setup_rejected = true;
  }
  if (!unsupported_setup_rejected || !evaluates_to(setup, "base", 2.0, "m")) {
    std::println(stderr,
                 "unsupported setup value was accepted or changed the context");
    return 1;
  }
  return 0;
}

int test_variable_initializers_are_read_only() {
  EvaluationContext setup;
  setup.set_variables({variable("base-id", "", "base", "2 m")});
  for (const char* expression :
       {"eval(\"1\")", "use(\"missing.chai\")", "load_module(\"missing\")",
        "(fun() { return 1; })()", "get_objects()", "1; print(\"no\")"}) {
    bool rejected = false;
    try {
      auto definitions = get_definitions(setup);
      definitions.push_back(variable("unsafe-id", "", "unsafe", expression));
      setup.set_variables(std::move(definitions));
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    if (!rejected || !evaluates_to(setup, "base", 2.0, "m")) {
      std::println(stderr, "unsafe setup was accepted or changed the context");
      return 1;
    }
  }
  return 0;
}

int test_reserved_variable_names_are_rejected() {
  EvaluationContext setup;
  setup.set_variables({variable("base-id", "", "base", "2 m")});
  bool reserved_setup_rejected = false;
  try {
    auto definitions = get_definitions(setup);
    definitions.push_back(variable("reserved-id", "", "m", "2"));
    setup.set_variables(std::move(definitions));
  } catch (const std::exception&) {
    reserved_setup_rejected = true;
  }
  if (!reserved_setup_rejected || !evaluates_to(setup, "base", 2.0, "m")) {
    std::println(stderr,
                 "reserved setup name was accepted or changed the context");
    return 1;
  }
  return 0;
}

int test_geometry_method_names_cannot_be_variables() {
  EvaluationContext setup;
  for (const char* name : {"Cos", "Degrees"}) {
    bool method_name_rejected = false;
    try {
      setup.set_variable(name, from(1.0, units::precise::m));
    } catch (const std::invalid_argument&) {
      method_name_rejected = true;
    }
    if (!method_name_rejected) {
      std::println(stderr, "geometry method name was accepted as a variable");
      return 1;
    }
  }
  return 0;
}

int test_variable_set_replacement_removes_previous_variables() {
  EvaluationContext setup;
  setup.set_variables({variable("base-id", "", "base", "2 m")});
  setup.set_variables({variable("replacement-id", "", "replacement", "5 m")});
  bool old_setup_rejected = false;
  try {
    setup.evaluate("base");
  } catch (const std::exception&) {
    old_setup_rejected = true;
  }
  if (!old_setup_rejected || !evaluates_to(setup, "replacement", 5.0, "m")) {
    std::println(stderr, "setup did not replace previous variables");
    return 1;
  }
  const auto snapshot = setup;
  setup.set_variables({});
  if (!setup.get_variables().empty() ||
      !setup.analyze("replacement").diagnostic ||
      !evaluates_to(snapshot, "replacement", 5.0, "m")) {
    std::println(stderr, "empty replacement did not isolate the snapshot");
    return 1;
  }
  setup.set_variables({variable("new-id", "", "replacement", "3 s")});
  if (!evaluates_to(setup, "replacement", 3.0, "s")) {
    std::println(stderr, "empty replacement retained an old declared type");
    return 1;
  }
  setup.set_variable("direct", from(4.0, units::precise::m));
  setup.set_variables({});
  if (!evaluates_to(setup, "direct", 4.0, "m") ||
      !setup.analyze("replacement").diagnostic) {
    std::println(stderr, "empty replacement lost a directly assigned global");
    return 1;
  }
  return 0;
}

int test_variable_reference_rename_preserves_source() {
  const auto expression = wpilib::expression::rename_variable_references(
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
    if (wpilib::expression::rename_variable_references(source, "base",
                                                       "width") != expected) {
      std::println(stderr, "variable rename failed for '{}': {}", source,
                   expected);
      return 1;
    }
  }
  return 0;
}

int test_variable_rename_rejects_incomplete_expression() {
  for (std::string_view source : {"", "base +", "base + \"unfinished base"}) {
    try {
      wpilib::expression::rename_variable_references(source, "base", "width");
      std::println(stderr,
                   "variable rename accepted incomplete expression '{}'",
                   source);
      return 1;
    } catch (const std::invalid_argument&) {
    }
  }
  return 0;
}

int test_qualified_variable_rename_rejects_incomplete_expression() {
  try {
    wpilib::expression::rename_qualified_variable_references(
        "field.width +", "field.width", "span");
    std::println(stderr, "qualified rename accepted an incomplete expression");
    return 1;
  } catch (const std::invalid_argument&) {
    return 0;
  }
}

int test_variable_rename_rejects_invalid_syntax() {
  try {
    wpilib::expression::rename_variable_references("base + )", "base", "width");
    std::println(stderr, "variable rename accepted invalid syntax");
    return 1;
  } catch (const std::invalid_argument&) {
    return 0;
  }
}

int test_variable_reference_rename_rejects_invalid_names() {
  for (std::string_view invalid_name : {"m", "var", "not valid"}) {
    bool rejected = false;
    try {
      wpilib::expression::rename_variable_references("base", "base",
                                                     invalid_name);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    if (!rejected) {
      std::println(stderr, "invalid rename target was accepted: {}",
                   invalid_name);
      return 1;
    }
  }
  return 0;
}

int test_variable_references_and_rename() {
  EvaluationContext context;
  auto definitions = std::vector{
      variable("distance-id", "field", "distance", "2 m"),
      variable("twice-id", "field", "twice", "field.distance * 2"),
      variable("result-id", "", "result", "field.distance + field.twice"),
  };
  context.set_variables(definitions);
  auto references = context.find_references("distance-id");
  if (references.size() != 2 ||
      std::find(references.begin(), references.end(), "twice-id") ==
          references.end() ||
      std::find(references.begin(), references.end(), "result-id") ==
          references.end()) {
    std::println(stderr,
                 "reference scan did not return dependent variable IDs");
    return 1;
  }
  if (!evaluates_to(context, "result", 6.0, "m")) {
    return 1;
  }

  context.rename_variable("distance-id", "length");
  if (!evaluates_to(context, "field.length", 2.0, "m") ||
      !evaluates_to(context, "field.twice", 4.0, "m") ||
      !evaluates_to(context, "result", 6.0, "m")) {
    std::println(stderr,
                 "renaming a namespaced variable did not preserve dependents");
    return 1;
  }
  auto updated = context.get_variables();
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

int test_variable_dependency_graph_refreshes_on_definition_update() {
  EvaluationContext context;
  context.set_variables({
      variable("distance-id", "field", "distance", "2 m"),
      variable("twice-id", "field", "twice", "field.distance * 2"),
      variable("result-id", "", "result", "field.distance + field.twice"),
  });
  auto definitions = get_definitions(context);
  for (auto& definition : definitions) {
    if (definition.id == "twice-id") {
      definition.expression = "6 m";
    }
  }
  context.set_variables(std::move(definitions));
  const auto references = context.find_references("distance-id");
  if (references.size() != 1 || references.front() != "result-id") {
    std::println(
        stderr, "dependency graph retained stale edges after variable updates");
    return 1;
  }
  return 0;
}

int test_quantity_dimension_persists_across_definition_updates() {
  EvaluationContext context;
  context.set_variables({
      variable("distance-id", "field", "distance", "2 m"),
      variable("twice-id", "field", "twice", "field.distance * 2"),
      variable("result-id", "", "result", "field.distance + field.twice"),
  });
  auto definitions = get_definitions(context);
  for (auto& definition : definitions) {
    if (definition.id == "distance-id") {
      definition.expression = "3 s";
    }
  }
  bool type_change_rejected = false;
  try {
    context.set_variables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    type_change_rejected = true;
  }
  if (!type_change_rejected || !evaluates_to(context, "result", 6.0, "m")) {
    std::println(stderr,
                 "incompatible dependency update corrupted cached values");
    return 1;
  }

  EvaluationContext restored;
  restored.set_variables(get_definitions(context));
  auto restored_variables = restored.get_variables();
  auto restored_distance =
      std::find_if(restored_variables.begin(), restored_variables.end(),
                   [](const auto& variable) {
                     return variable.definition.id == "distance-id";
                   });
  if (restored_distance == restored_variables.end() ||
      restored_distance->definition.expected_type != VariableType::quantity ||
      !restored_distance->definition.expected_dimension ||
      restored_distance->definition.expected_dimension->base_units() !=
          units::precise::m.base_units()) {
    std::println(
        stderr,
        "restored variable did not preserve its declared scalar dimension");
    return 1;
  }
  definitions = get_definitions(restored);
  for (auto& definition : definitions) {
    if (definition.id == "distance-id") {
      definition.expression = "3 s";
    }
  }
  bool restored_dimension_change_rejected = false;
  try {
    restored.set_variables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    restored_dimension_change_rejected = true;
  }
  if (!restored_dimension_change_rejected ||
      !evaluates_to(restored, "result", 6.0, "m")) {
    std::println(stderr,
                 "persisted scalar dimension was not enforced after reload");
    return 1;
  }
  return 0;
}

int test_geometry_variable_type_persists_across_definition_reload() {
  EvaluationContext geometry;
  geometry.set_variables(
      {variable("pose-id", "", "pose", "Pose(1 m, 2 m, 0 deg)")});
  EvaluationContext restored_geometry;
  restored_geometry.set_variables(get_definitions(geometry));
  auto definitions = get_definitions(restored_geometry);
  definitions.front().expression = "Translation(1 m, 2 m)";
  bool type_change_rejected = false;
  try {
    restored_geometry.set_variables(std::move(definitions));
  } catch (const std::invalid_argument&) {
    type_change_rejected = true;
  }
  if (!type_change_rejected ||
      std::abs(restored_geometry.evaluate_pose("pose").X().value() - 1.0) >
          1e-10) {
    std::println(stderr,
                 "persisted geometry type was not enforced after reload");
    return 1;
  }
  return 0;
}

int test_setup_replacement_with_many_expressions() {
  constexpr std::size_t expression_count = 512;
  auto make_variables = [](int offset) {
    std::vector<VariableDefinition> variables;
    variables.reserve(expression_count);
    for (std::size_t i = 0; i < expression_count; ++i) {
      auto name = "value" + std::to_string(i);
      variables.push_back(variable(
          name, "", name, std::to_string(offset + static_cast<int>(i)) + " m"));
    }
    return variables;
  };

  EvaluationContext context;
  context.set_variables(make_variables(0));
  for (std::size_t i = 0; i < expression_count; ++i) {
    if (!evaluates_to(context, "value" + std::to_string(i),
                      static_cast<double>(i), "m")) {
      std::println(stderr,
                   "initial setup returned the wrong value for expression {}",
                   i);
      return 1;
    }
  }

  context.set_variables(make_variables(1000));
  for (std::size_t i = 0; i < expression_count; ++i) {
    if (!evaluates_to(context, "value" + std::to_string(i),
                      static_cast<double>(1000 + i), "m")) {
      std::println(
          stderr,
          "replacement setup returned the wrong value for expression {}", i);
      return 1;
    }
  }
  return 0;
}

int test_arithmetic_and_variables() {
  EvaluationContext context;
  auto length = from(1.0, units::precise::m).units();
  auto mixed_length = context.evaluate("2 * m + 3 * ft", length);
  if (std::abs(in(mixed_length, units::precise::m).value() - 2.9144) > 1e-10) {
    std::println(stderr, "mixed-unit addition returned the wrong value");
    return 1;
  }

  bool incompatible_addition_rejected = false;
  try {
    context.evaluate("2 * m + 3 * s");
  } catch (const std::exception&) {
    incompatible_addition_rejected = true;
  }
  if (!incompatible_addition_rejected) {
    std::println(stderr, "incompatible addition was accepted");
    return 1;
  }

  bool expected_dimension_rejected = false;
  try {
    context.evaluate("2 * m * 3 * m", length);
  } catch (const std::invalid_argument&) {
    expected_dimension_rejected = true;
  }
  if (!expected_dimension_rejected) {
    std::println(stderr, "unexpected result dimension was accepted");
    return 1;
  }

  context.set_variable(
      "offset", from(3.0, units::precise_unit(0.3048, units::precise::m)));
  auto with_variable = context.evaluate("2 * m + offset", length);
  if (std::abs(in(with_variable, units::precise::m).value() - 2.9144) > 1e-10) {
    std::println(stderr, "registered variable returned the wrong value");
    return 1;
  }
  context.set_variable("offset", from(1.0, units::precise::m));
  if (!evaluates_to(context, "offset", 1.0, "m")) {
    std::println(stderr, "updated variable returned the wrong value");
    return 1;
  }
  return 0;
}

int test_read_only_expressions() {
  EvaluationContext context;
  context.set_variable("offset", from(1.0, units::precise::m));
  for (const char* expression :
       {"var temporary = 2; 2 * m", "offset = 5 * m",
        "def temporaryFunction() { return 2 * m; } temporaryFunction()",
        "eval(\"1 * m\")", "++offset", "++2", "--2",
        "set_global(2 * m, \"offset\")", "(fun() { return 2 * m; })()",
        "1 * m; 2 * m", "quantity(1, \"${set_global(2, 1)}\")"}) {
    bool rejected = false;
    try {
      context.evaluate(expression);
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected || !evaluates_to(context, "offset", 1.0, "m")) {
      std::println(
          stderr,
          "state-changing evaluation was accepted or changed the context");
      return 1;
    }
  }
  if (!context.evaluate_boolean("1 m == 100 cm") ||
      !context.evaluate_boolean("1 m < 2 m && 2 m > 1 m")) {
    std::println(stderr, "read-only comparison was rejected");
    return 1;
  }
  return 0;
}

int test_error_messages() {
  EvaluationContext context;
  for (const char* expression :
       {"2 * (", "Pose().Norm()", "Pose().SquaredNorm()",
        "Translation(1 m, 2 m).Distance(Pose())"}) {
    try {
      context.evaluate(expression);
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
    context.evaluate("Translation(1 m, 2 m).Distance(Pose())");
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
      context.set_variables({variable("value-id", "", "value", expression)});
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

int test_context_copies() {
  EvaluationContext original;
  original.set_variable("distance", from(1.0, units::precise::m));
  EvaluationContext changed = original;
  changed.set_variable("distance", from(2.0, units::precise::m));
  if (!evaluates_to(original, "distance", 1.0, "m") ||
      !evaluates_to(changed, "distance", 2.0, "m")) {
    std::println(stderr,
                 "changing a copied populated context changed the original");
    return 1;
  }
  EvaluationContext first;
  EvaluationContext second = first;
  first.set_variable("distance", from(1.0, units::precise::m));
  second.set_variable("distance", from(2.0, units::precise::m));
  std::atomic<bool> concurrent_failed{false};
  auto evaluate_repeatedly = [&](const EvaluationContext& current,
                                 double expected) {
    try {
      for (int iteration = 0; iteration < 5; ++iteration) {
        if (!evaluates_to(current, "distance", expected, "m")) {
          concurrent_failed = true;
        }
      }
    } catch (const std::exception&) {
      concurrent_failed = true;
    }
  };
  std::thread first_thread(evaluate_repeatedly, std::cref(first), 1.0);
  std::thread second_thread(evaluate_repeatedly, std::cref(second), 2.0);
  first_thread.join();
  second_thread.join();
  if (concurrent_failed) {
    std::println(stderr, "concurrent copied contexts returned the wrong value");
    return 1;
  }
  EvaluationContext moved = std::move(first);
  if (!evaluates_to(moved, "distance", 1.0, "m") ||
      !evaluates_to(first, "1 m", 1.0, "m")) {
    std::println(
        stderr, "moved context or moved-from context returned the wrong value");
    return 1;
  }
  return 0;
}

int test_unit_expressions() {
  EvaluationContext context;
  if (!evaluates_to(context, "2 m", 2.0, "m")) {
    std::println(stderr, "bare length suffix returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "90 deg", std::acos(-1.0) / 2.0, "rad")) {
    std::println(stderr, "bare angle suffix returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "6000 RPM", 200.0 * std::acos(-1.0), "rad/s",
                    1e-9)) {
    std::println(stderr,
                 "rotational speed conversion returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "1 in", 0.0254, "m") ||
      !evaluates_to(context, "100 cm", 1.0, "m")) {
    std::println(stderr, "alternate length units returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "1 minute", 60.0, "s") ||
      !evaluates_to(context, "1 ms", 1e-3, "s")) {
    std::println(stderr, "alternate time units returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "1 lb", 0.45359237, "kg") ||
      !evaluates_to(context, "500 mA", 0.5, "A")) {
    std::println(stderr,
                 "alternate mass or current units returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "1 turn", 2.0 * std::acos(-1.0), "rad") ||
      !evaluates_to(context, "2 kV", 2000.0, "V")) {
    std::println(stderr,
                 "alternate angle or voltage units returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "1 kW", 1000.0, "W") ||
      !evaluates_to(context, "1 kPa", 1000.0, "Pa")) {
    std::println(stderr,
                 "derived power or pressure units returned the wrong value");
    return 1;
  }
  auto feet = try_as<wpi::units::foot_t>(from(1.0, units::precise::m));
  if (!feet || std::abs(feet->value() - (1.0 / 0.3048)) > 1e-10) {
    std::println(stderr, "WPILib foot conversion returned the wrong value");
    return 1;
  }
  auto radians = try_as<wpi::units::radian_t>(
      from(90.0,
           units::precise_unit(std::numbers::pi / 180.0, units::precise::rad)));
  if (!radians || std::abs(radians->value() - std::acos(-1.0) / 2.0) > 1e-10) {
    std::println(stderr, "WPILib radian conversion returned the wrong value");
    return 1;
  }
  if (try_as<wpi::units::meter_t>(from(1.0, units::precise::s))) {
    std::println(stderr, "incompatible WPILib unit conversion succeeded");
    return 1;
  }
  wpi::units::meter_t output;
  if (!try_as(from(2.0, units::precise::m), output) ||
      std::abs(output.value() - 2.0) > 1e-10) {
    std::println(stderr,
                 "WPILib output-parameter conversion returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "2 m/s^2", 2.0, "m/s^2")) {
    std::println(stderr, "compound acceleration unit returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "0.018 N*m/A", 0.018, "N*m/A")) {
    std::println(stderr, "compound motor constant returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "(2e0 m + 3 ft)", 2.9144, "m")) {
    std::println(stderr,
                 "scientific notation or grouping returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "quantity(2, \"m\")", 2.0, "m")) {
    std::println(stderr,
                 "quantity constructor function returned the wrong value");
    return 1;
  }
  return 0;
}

int test_in_dimension_mismatch_returns_error() {
  const auto result = in(from(1.0, units::precise::m), units::precise::s);
  if (result ||
      !std::holds_alternative<wpilib::expression::incompatible_dimension_error>(
          result.error())) {
    std::println(stderr, "in() did not return its dimension mismatch error");
    return 1;
  }
  return 0;
}

int test_try_as_non_linear_unit_returns_no_value() {
  static_assert(!wpi::units::traits::has_linear_scale_v<wpi::units::dB_t>);
  const auto result = try_as<wpi::units::dB_t>(from(20.0, units::precise::one));
  if (result) {
    std::println(stderr, "try_as converted to a non-linear unit");
    return 1;
  }
  return 0;
}

int test_try_as_failure_preserves_output() {
  wpi::units::meter_t output{42.0};
  if (try_as(from(1.0, units::precise::s), output) || output.value() != 42.0) {
    std::println(stderr,
                 "failed output-parameter conversion changed the result");
    return 1;
  }
  return 0;
}

int test_identifiers() {
  EvaluationContext context;
  bool unknown_suffix_rejected = false;
  try {
    context.evaluate("2 furlong");
  } catch (const std::invalid_argument&) {
    unknown_suffix_rejected = true;
  }
  if (!unknown_suffix_rejected) {
    std::println(stderr, "unknown unit suffix was accepted");
    return 1;
  }

  bool unit_name_collision_rejected = false;
  try {
    context.set_variable("m", from(1.0, units::precise::m));
  } catch (const std::invalid_argument&) {
    unit_name_collision_rejected = true;
  }
  if (!unit_name_collision_rejected) {
    std::println(stderr, "unit name was accepted as a variable");
    return 1;
  }
  bool constructor_name_collision_rejected = false;
  try {
    context.set_variable("Pose", from(1.0, units::precise::m));
  } catch (const std::invalid_argument&) {
    constructor_name_collision_rejected = true;
  }
  if (!constructor_name_collision_rejected) {
    std::println(stderr,
                 "geometry constructor name was accepted as a variable");
    return 1;
  }
  return 0;
}

int test_measurement_math() {
  EvaluationContext context;
  auto area = context.evaluate("(2 m)^2");
  if (std::abs(in(area, units::precise::m.pow(2)).value() - 4.0) > 1e-10) {
    std::println(stderr, "integer quantity power returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "((2 m)^2) * 3 m", 12.0, "m^3") ||
      !evaluates_to(context, "3 m * ((2 m)^2)", 12.0, "m^3") ||
      !evaluates_to(context, "10000000000 * m", 1e10, "m", 1e-3)) {
    std::println(stderr,
                 "compound quantity arithmetic returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "sin(90 deg)", 1.0, "")) {
    std::println(stderr, "angle-aware sine returned the wrong value");
    return 1;
  }
  auto math_value_is = [&](const char* expression, double expected,
                           std::string_view unit) {
    try {
      return evaluates_to(context, expression, expected, unit);
    } catch (const std::exception& error) {
      std::println(stderr, "Math expression '{}' failed: {}", expression,
                   error.what());
      return false;
    }
  };
  if (!math_value_is("abs(-2)", 2.0, "") ||
      !math_value_is("min(3, 2)", 2.0, "") ||
      !math_value_is("max(3, 2)", 3.0, "") ||
      !math_value_is("abs(-2 m)", 2.0, "m") ||
      !math_value_is("min(3 m, 200 cm)", 2.0, "m") ||
      !math_value_is("max(3 m, 200 cm)", 3.0, "m") ||
      !math_value_is("sqrt(9)", 3.0, "") ||
      !math_value_is("sqrt(9 m^2)", 3.0, "m") ||
      !math_value_is("cbrt(8 m^3)", 2.0, "m") ||
      !math_value_is("hypot(3 m, 4 m)", 5.0, "m") ||
      !math_value_is("atan2(1 m, 1 m)", 45.0, "deg") ||
      !math_value_is("exp(1.0)", std::exp(1.0), "") ||
      !math_value_is("floor(2.9 m)", 2.0, "m") ||
      !math_value_is("fmod(5 m, 2 m)", 1.0, "m") ||
      !math_value_is("fmax(2 m, 3 m)", 3.0, "m") ||
      !math_value_is("pow(3 m, 2)", 9.0, "m^2") ||
      !math_value_is("fma(2 m, 3 m, 4 m^2)", 10.0, "m^2") ||
      !math_value_is("copysign(2 m, -1 m)", -2.0, "m") ||
      !math_value_is("scalbn(2 m, 2)", 8.0, "m") ||
      !math_value_is("llround(2.4)", 2.0, "") ||
      !math_value_is("exp(1 m / 1 m)", std::exp(1.0), "") ||
      !math_value_is("9 m^2", 9.0, "m^2") ||
      !context.evaluate_boolean("isfinite(1 m) && isgreater(2 m, 1 m)")) {
    std::println(stderr,
                 "convenience math functions returned incorrect results");
    return 1;
  }
  bool incompatible_minimum_rejected = false;
  try {
    context.evaluate("min(1 m, 1 s)");
  } catch (const std::invalid_argument&) {
    incompatible_minimum_rejected = true;
  }
  if (!incompatible_minimum_rejected) {
    std::println(stderr, "minimum across incompatible dimensions was accepted");
    return 1;
  }
  for (const char* expression : {"log(1 m)", "sqrt(1 m)", "hypot(1 m, 1 s)"}) {
    bool invalid_math_rejected = false;
    try {
      context.evaluate(expression);
    } catch (const std::exception&) {
      invalid_math_rejected = true;
    }
    if (!invalid_math_rejected) {
      std::println(stderr,
                   "math function accepted incompatible quantity dimensions");
      return 1;
    }
  }
  if (!context.evaluate_boolean("2 ft < 1 m")) {
    std::println(stderr,
                 "comparison across compatible units returned the wrong value");
    return 1;
  }
  bool incompatible_comparison_rejected = false;
  try {
    context.evaluate_boolean("2 m < 3 s");
  } catch (const std::exception&) {
    incompatible_comparison_rejected = true;
  }
  if (!incompatible_comparison_rejected) {
    std::println(stderr,
                 "comparison across incompatible dimensions was accepted");
    return 1;
  }
  for (const char* expression : {"1 m / 0 m", "0 m / 0 m"}) {
    bool division_by_zero_rejected = false;
    try {
      context.evaluate(expression);
    } catch (const std::domain_error&) {
      division_by_zero_rejected = true;
    }
    if (!division_by_zero_rejected) {
      std::println(stderr, "measurement division by zero was accepted");
      return 1;
    }
  }
  return 0;
}

int test_dimensionless_math_wrappers() {
  EvaluationContext context;
  struct math_case {
    std::string_view expression;
    double expected;
  };
  const std::array cases{
      math_case{"sinh(1)", std::sinh(1.0)},
      math_case{"cosh(1)", std::cosh(1.0)},
      math_case{"tanh(1)", std::tanh(1.0)},
      math_case{"asinh(1)", std::asinh(1.0)},
      math_case{"acosh(2)", std::acosh(2.0)},
      math_case{"atanh(0.5)", std::atanh(0.5)},
      math_case{"exp(1)", std::exp(1.0)},
      math_case{"exp2(3.0)", std::exp2(3.0)},
      math_case{"expm1(1)", std::expm1(1.0)},
      math_case{"log(2)", std::log(2.0)},
      math_case{"log10(10)", std::log10(10.0)},
      math_case{"log1p(1)", std::log1p(1.0)},
      math_case{"log2(8)", std::log2(8.0)},
      math_case{"logb(8)", std::logb(8.0)},
      math_case{"ilogb(8)", static_cast<double>(std::ilogb(8.0))},
      math_case{"erf(1)", std::erf(1.0)},
      math_case{"erfc(1)", std::erfc(1.0)},
      math_case{"tgamma(5)", std::tgamma(5.0)},
      math_case{"lgamma(5)", std::lgamma(5.0)}};
  for (const auto& test : cases) {
    if (!evaluates_to(context, test.expression, test.expected, "")) {
      return 1;
    }
  }
  return 0;
}

int test_dimension_preserving_math_wrappers() {
  EvaluationContext context;
  struct math_case {
    std::string_view expression;
    double expected;
  };
  const std::array cases{
      math_case{"fabs(-2 m)", 2.0},   math_case{"ceil(2.4 m)", 3.0},
      math_case{"round(2.4 m)", 2.0}, math_case{"trunc(-2.9 m)", -2.0},
      math_case{"rint(2.6 m)", 3.0},  math_case{"nearbyint(2.6 m)", 3.0}};
  for (const auto& test : cases) {
    if (!evaluates_to(context, test.expression, test.expected, "m")) {
      return 1;
    }
  }
  return 0;
}

int test_integer_rounding_math_wrappers() {
  EvaluationContext context;
  struct math_case {
    std::string_view expression;
    double expected;
  };
  const std::array cases{
      math_case{"lrint(2.6)", 3.0}, math_case{"lround(2.4)", 2.0},
      math_case{"llrint(2.6)", 3.0}, math_case{"llround(2.4)", 2.0}};
  for (const auto& test : cases) {
    if (!evaluates_to(context, test.expression, test.expected, "")) {
      return 1;
    }
  }
  return 0;
}

int test_binary_math_wrappers() {
  EvaluationContext context;
  struct math_case {
    std::string_view expression;
    double expected;
  };
  const std::array cases{
      math_case{"remainder(7 m, 2 m)", -1.0}, math_case{"fmin(3 m, 2 m)", 2.0},
      math_case{"fdim(5 m, 2 m)", 3.0}, math_case{"ldexp(2 m, 2)", 8.0},
      math_case{"scalbln(2 m, 2)", 8.0}};
  for (const auto& test : cases) {
    if (!evaluates_to(context, test.expression, test.expected, "m")) {
      return 1;
    }
  }
  if (!evaluates_to(context, "pow(3 m, 2.0)", 9.0, "m^2")) {
    std::println(stderr,
                 "pow double-exponent overload returned the wrong value");
    return 1;
  }

  const auto next_after =
      in(context.evaluate("nextafter(1 m, 2 m)"), units::precise::m);
  if (!next_after || *next_after != std::nextafter(1.0, 2.0)) {
    std::println(stderr,
                 "nextafter did not return the next representable value");
    return 1;
  }
  const auto next_toward =
      in(context.evaluate("nexttoward(1 m, 2 m)"), units::precise::m);
  if (!next_toward || *next_toward != std::nextafter(1.0, 2.0)) {
    std::println(stderr,
                 "nexttoward did not return the next representable value");
    return 1;
  }
  return 0;
}

int test_trigonometric_math_wrappers() {
  EvaluationContext context;
  const auto half_pi = std::numbers::pi / 2.0;
  if (!evaluates_to(context, "cos(60 deg)", 0.5, "") ||
      !evaluates_to(context, "tan(45 deg)", 1.0, "") ||
      !evaluates_to(context, "cos(0)", 1.0, "") ||
      !evaluates_to(context, "asin(1)", half_pi, "rad") ||
      !evaluates_to(context, "acos(0)", half_pi, "rad") ||
      !evaluates_to(context, "atan(1)", std::numbers::pi / 4.0, "rad")) {
    std::println(stderr, "trigonometric math wrapper returned the wrong value");
    return 1;
  }
  return 0;
}

int test_quantity_predicate_math_wrappers() {
  EvaluationContext context;
  context.set_variable(
      "positiveInfinity",
      from(std::numeric_limits<double>::infinity(), units::precise::one));
  context.set_variable(
      "quietNaN",
      from(std::numeric_limits<double>::quiet_NaN(), units::precise::one));
  struct predicate_case {
    std::string_view expression;
    bool expected;
  };
  const std::array cases{predicate_case{"isfinite(1 m)", true},
                         predicate_case{"isinf(positiveInfinity)", true},
                         predicate_case{"isnan(quietNaN)", true},
                         predicate_case{"isnormal(1)", true},
                         predicate_case{"signbit(-1)", true},
                         predicate_case{"isgreater(2 m, 1 m)", true},
                         predicate_case{"isgreaterequal(1 m, 1 m)", true},
                         predicate_case{"isless(1 m, 2 m)", true},
                         predicate_case{"islessequal(1 m, 1 m)", true},
                         predicate_case{"islessgreater(1 m, 2 m)", true},
                         predicate_case{"isunordered(quietNaN, 1)", true}};
  for (const auto& test : cases) {
    if (context.evaluate_boolean(test.expression) != test.expected) {
      std::println(stderr, "predicate '{}' returned the wrong value",
                   test.expression);
      return 1;
    }
  }
  if (!evaluates_to(context, "fpclassify(1)", FP_NORMAL, "")) {
    std::println(stderr, "fpclassify returned the wrong classification");
    return 1;
  }
  return 0;
}

int test_quantity_comparison_operators() {
  EvaluationContext context;
  if (!context.evaluate_boolean("1 m != 2 m") ||
      !context.evaluate_boolean("1 m <= 1 m") ||
      !context.evaluate_boolean("2 m >= 1 m")) {
    std::println(stderr,
                 "quantity comparison operator returned the wrong value");
    return 1;
  }
  return 0;
}

int test_math_wrapper_dimension_errors() {
  EvaluationContext context;
  for (const auto* expression :
       {"sinh(1 m)", "ilogb(1 m)", "lrint(1 m)", "cos(1 m)", "asin(1 m)",
        "atan2(1 m, 1 s)", "remainder(1 m, 1 s)", "fma(2 m, 3 m, 4 m)",
        "pow(2 m, 2 s)", "pow(2 m, 0.5)", "cbrt(1 m^2)"}) {
    bool rejected = false;
    try {
      context.evaluate(expression);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    if (!rejected) {
      std::println(stderr, "invalid dimension use was accepted: {}",
                   expression);
      return 1;
    }
  }
  return 0;
}

int test_geometry_constructors() {
  EvaluationContext context;
  auto length = from(1.0, units::precise::m).units();
  Pose pose;
  try {
    pose = context.evaluate_pose("Pose(3 m, 4 m, 90 deg)");
  } catch (const std::exception& error) {
    std::println(stderr, "pose constructor failed: {}", error.what());
    return 1;
  }
  context.set_variable("pose", pose);
  auto translation_from_pose =
      context.evaluate_translation("Translation(pose.X(), 2 ft)");
  if (std::abs(translation_from_pose.X().value() - 3.0) > 1e-10 ||
      std::abs(translation_from_pose.Y().value() - 0.6096) > 1e-10) {
    std::println(stderr,
                 "typed Translation conversion returned the wrong value");
    return 1;
  }
  bool invalid_translation_rejected = false;
  try {
    context.evaluate_translation("Translation(pose.X(), 2 s)");
  } catch (const std::exception&) {
    invalid_translation_rejected = true;
  }
  if (!invalid_translation_rejected) {
    std::println(stderr,
                 "typed Translation accepted an incompatible dimension");
    return 1;
  }
  if (!evaluates_to(context, "Rotation(90 deg).Radians()", 90.0, "deg") ||
      !evaluates_to(context, "Transform(3 ft, 4 m, 90 deg).X()", 0.9144, "m") ||
      !evaluates_to(context, "Transform(3 ft, 4 m, 90 deg).Y()", 4.0, "m") ||
      !evaluates_to(context, "pose.X() + pose.Y()", 7.0, "m") ||
      !context.evaluate_boolean("pose.X() == 3 m")) {
    std::println(stderr, "typed geometry conversion returned the wrong value");
    return 1;
  }
  if (!evaluates_to(context, "Pose().X()", 0.0, "m") ||
      !evaluates_to(context, "Translation().Y()", 0.0, "m") ||
      !evaluates_to(context, "Rotation().Radians()", 0.0, "rad") ||
      !evaluates_to(context, "Transform().X()", 0.0, "m") ||
      !evaluates_to(context, "Rotation(0.0, 1.0).Degrees()", 90.0, "deg") ||
      !evaluates_to(context,
                    "Pose(Translation(3 m, 4 m), Rotation(90 deg)).X()", 3.0,
                    "m") ||
      !evaluates_to(context,
                    "Transform(Translation(3 m, 4 m), Rotation(90 deg)).Y()",
                    4.0, "m") ||
      !evaluates_to(context, "Transform(Pose(), Pose(3 m, 4 m, 90 deg)).X()",
                    3.0, "m")) {
    std::println(stderr,
                 "geometry constructor overload returned the wrong value");
    return 1;
  }
  context.set_variable(
      "nonfiniteLength",
      units::precise_measurement{std::numeric_limits<double>::infinity(),
                                 units::precise::m});
  for (const char* expression :
       {"Translation(1 s, 2 m).X()", "Translation(nonfiniteLength, 2 m).X()",
        "Rotation(1 s).Radians()", "Transform(1 m, 2 m, 3 s).X()",
        "Transform().Log()", "Twist(1 m, 2 m, 0 deg).dx()"}) {
    bool rejected = false;
    try {
      context.evaluate(expression);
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
bool rejects_non_finite_components(
    const Geometry& initial, const std::vector<Geometry>& invalid_values,
    Geometry (EvaluationContext::*evaluate)(std::string_view) const) {
  EvaluationContext context;
  context.set_variable("shape", initial);
  for (std::size_t index = 0; index < invalid_values.size(); ++index) {
    bool rejected = false;
    try {
      context.set_variable("shape", invalid_values[index]);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    const auto actual = (context.*evaluate)("shape");
    bool unchanged;
    if constexpr (std::is_same_v<Geometry, wpi::math::Polygon2d>) {
      unchanged = actual.vertices() == initial.vertices();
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

int test_non_finite_planar_geometry_is_rejected() {
  using wpi::math::Rotation2d;
  using wpi::math::Transform2d;
  using wpi::math::Translation2d;
  using wpi::units::meter_t;
  using wpi::units::radian_t;
  for (double bad : {std::numeric_limits<double>::quiet_NaN(),
                     std::numeric_limits<double>::infinity()}) {
    const meter_t invalid{bad};
    const meter_t zero{0.0};
    const Rotation2d invalid_rotation{radian_t{bad}};
    if (!rejects_non_finite_components(
            Translation2d{},
            std::vector{Translation2d{invalid, zero},
                        Translation2d{zero, invalid}},
            &EvaluationContext::evaluate_translation) ||
        !rejects_non_finite_components(Rotation2d{},
                                       std::vector{invalid_rotation},
                                       &EvaluationContext::evaluate_rotation) ||
        !rejects_non_finite_components(
            Pose{},
            std::vector{Pose{invalid, zero, Rotation2d{}},
                        Pose{zero, invalid, Rotation2d{}},
                        Pose{zero, zero, invalid_rotation}},
            &EvaluationContext::evaluate_pose) ||
        !rejects_non_finite_components(
            Transform2d{},
            std::vector{Transform2d{invalid, zero, Rotation2d{}},
                        Transform2d{zero, invalid, Rotation2d{}},
                        Transform2d{zero, zero, invalid_rotation}},
            &EvaluationContext::evaluate_transform)) {
      return 1;
    }
  }
  return 0;
}

int test_non_finite_shapes_are_rejected() {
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
    if (!rejects_non_finite_components(
            Rectangle2d{Pose{}, one, one}, rectangles,
            &EvaluationContext::evaluate_rectangle) ||
        !rejects_non_finite_components(Ellipse2d{Pose{}, one, one}, ellipses,
                                       &EvaluationContext::evaluate_ellipse) ||
        !rejects_non_finite_components(
            Polygon2d{std::vector{Translation2d{zero, zero}}},
            std::vector{Polygon2d{std::vector{Translation2d{zero, zero},
                                              Translation2d{invalid, zero}}},
                        Polygon2d{std::vector{Translation2d{zero, zero},
                                              Translation2d{zero, invalid}}}},
            &EvaluationContext::evaluate_polygon)) {
      return 1;
    }
  }
  return 0;
}

int test_typed_geometry_evaluation_rejects_overflow() {
  EvaluationContext context;
  for (const auto* source : {"Translation(1e308 m, 1 m) * 2",
                             "(Translation(1e308 m, 1 m) * 2) - "
                             "(Translation(1e308 m, 1 m) * 2)"}) {
    bool rejected = false;
    try {
      context.evaluate_translation(source);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    const auto analysis = context.analyze(source);
    if (!rejected || !analysis.diagnostic || analysis.value) {
      std::println(stderr, "Typed evaluation or analysis accepted '{}'",
                   source);
      return 1;
    }
  }
  return 0;
}

int test_non_finite_geometry_definitions_are_rejected_atomically() {
  EvaluationContext context;
  context.set_variables({variable("existing-id", "", "distance", "2 m")});
  try {
    context.set_variables(
        {variable("bad-id", "", "shape", "Translation(1e308 m, 1 m) * 2")});
  } catch (const wpilib::expression::VariableEvaluationError&) {
    return !evaluates_to(context, "distance", 2.0, "m");
  }
  std::println(stderr, "Non-finite geometry definition was accepted");
  return 1;
}

int test_geometry_operations() {
  EvaluationContext context;
  auto length = from(1.0, units::precise::m).units();
  auto pose = context.evaluate_pose("Pose(3 m, 4 m, 90 deg)");
  context.set_variable("pose", pose);
  context.set_variable(
      "nonfiniteLength",
      units::precise_measurement{std::numeric_limits<double>::infinity(),
                                 units::precise::m});
  auto origin = context.evaluate_pose("Pose(0 m, 0 m, 0 deg)");
  context.set_variable("origin", origin);
  auto rotation = context.evaluate_rotation("Rotation(90 deg)");
  context.set_variable("rotation", rotation);
  if (!evaluates_to(context, "pose.X()", 3.0, "m")) {
    std::println(stderr, "Pose::X returned the wrong value");
    return 1;
  }

  auto relative_pose =
      context.evaluate_pose("pose.RotateBy(rotation).RelativeTo(origin)");
  if (std::abs(relative_pose.X().value() + 4.0) > 1e-10 ||
      std::abs(relative_pose.Y().value() - 3.0) > 1e-10) {
    std::println(stderr,
                 "WPILib pose method chain returned the wrong translation");
    return 1;
  }

  auto translation = context.evaluate_translation("Translation(3 m, 4 m)");
  auto other_translation =
      context.evaluate_translation("Translation(0 m, 0 m)");
  context.set_variable("translation", translation);
  context.set_variable("other", other_translation);
  context.set_variable(
      "target_points",
      wpi::math::Polygon2d{std::vector<wpi::math::Translation2d>{
          wpi::math::Translation2d{wpi::units::meter_t{0.0},
                                   wpi::units::meter_t{0.0}},
          wpi::math::Translation2d{wpi::units::meter_t{3.0},
                                   wpi::units::meter_t{4.0}}}});
  if (!evaluates_to(context, "translation.Distance(other)", 5.0, "m") ||
      !evaluates_to(context, "translation.Norm()", 5.0, "m") ||
      !evaluates_to(context, "translation.Y()", 4.0, "m") ||
      !evaluates_to(context, "target_points[1].Y()", 4.0, "m") ||
      !evaluates_to(context, "Translation(2 m, 4 m).Nearest(target_points).X()",
                    3.0, "m")) {
    std::println(stderr, "Translation::Distance returned the wrong value");
    return 1;
  }
  bool array_index_rejected = false;
  try {
    context.evaluate("target_points[2].X()");
  } catch (const std::out_of_range&) {
    array_index_rejected = true;
  }
  if (!array_index_rejected) {
    std::println(stderr, "out-of-range translation array index was accepted");
    return 1;
  }

  if (!evaluates_to(context, "translation.SquaredNorm()", 25.0, "m^2") ||
      !evaluates_to(context, "translation.SquaredDistance(other)", 25.0,
                    "m^2") ||
      !evaluates_to(context, "translation.Dot(Translation(2 m, 1 m))", 10.0,
                    "m^2") ||
      !evaluates_to(context, "translation.Cross(Translation(2 m, 1 m))", -(5.0),
                    "m^2") ||
      !evaluates_to(context, "Translation(2 m, Rotation(90 deg)).Y()", 2.0,
                    "m") ||
      !evaluates_to(context, "Translation(0 m, 1 m).Angle().Degrees()", 90.0,
                    "deg") ||
      !evaluates_to(context,
                    "Translation(2 m, 0 m).RotateAround(Translation(1 m, 0 m), "
                    "rotation).Y()",
                    1.0, "m") ||
      !evaluates_to(context,
                    "Pose(2 m, 0 m, 0 deg).RotateAround(Translation(1 m, 0 m), "
                    "rotation).Y()",
                    1.0, "m")) {
    std::println(stderr,
                 "translation or pose operation returned the wrong value");
    return 1;
  }
  bool undefined_angle_rejected = false;
  try {
    context.evaluate_rotation("Translation().Angle()");
  } catch (const std::exception&) {
    undefined_angle_rejected = true;
  }
  if (!undefined_angle_rejected) {
    std::println(stderr, "undefined translation angle was accepted");
    return 1;
  }
  context.set_variable("factor",
                       units::precise_measurement{2.0, units::precise::one});
  context.set_variable(
      "nonfiniteFactor",
      units::precise_measurement{std::numeric_limits<double>::infinity(),
                                 units::precise::one});
  if (!evaluates_to(context, "(translation + Translation(1 m, 2 m)).X()", 4.0,
                    "m") ||
      !evaluates_to(context, "(translation - Translation(1 m, 2 m)).Y()", 2.0,
                    "m") ||
      !evaluates_to(context, "(-translation).X()", -(3.0), "m") ||
      !evaluates_to(context, "(translation * factor).X()", 6.0, "m") ||
      !evaluates_to(context, "(translation * 2).X()", 6.0, "m") ||
      !evaluates_to(context, "(translation / 2.0).Y()", 2.0, "m") ||
      !evaluates_to(context, "(translation / factor).Y()", 2.0, "m") ||
      !evaluates_to(context, "(Rotation(60 deg) - Rotation(30 deg)).Degrees()",
                    30.0, "deg") ||
      !evaluates_to(context, "(Rotation(60 deg) + Rotation(30 deg)).Degrees()",
                    90.0, "deg") ||
      !evaluates_to(context, "(Rotation(60 deg) * factor).Degrees()", 120.0,
                    "deg") ||
      !evaluates_to(context, "(rotation / 2.0).Degrees()", 45.0, "deg") ||
      !evaluates_to(context, "(-rotation).Degrees()", -(90.0), "deg") ||
      !evaluates_to(context, "(Pose() + Transform(2 m, 0 m, 0 deg)).X()", 2.0,
                    "m") ||
      !evaluates_to(context, "(pose - origin).X()", 3.0, "m") ||
      !evaluates_to(context, "(pose * 2.0).X()", 6.0, "m") ||
      !evaluates_to(context, "(pose / factor).X()", 1.5, "m") ||
      !evaluates_to(context, "(Transform(2 m, 0 m, 0 deg) * 2.0).X()", 4.0,
                    "m") ||
      !evaluates_to(context, "(Transform(2 m, 0 m, 0 deg) / factor).X()", 1.0,
                    "m") ||
      !evaluates_to(
          context,
          "(Transform(2 m, 0 m, 0 deg) + Transform(1 m, 0 m, 0 deg)).X()", 3.0,
          "m") ||
      !context.evaluate_boolean(
          "Translation(1 m, 2 m) == Translation(1 m, 2 m)") ||
      !context.evaluate_boolean("Rotation(0 deg) != Rotation(90 deg)") ||
      !context.evaluate_boolean("Pose() == Pose()") ||
      !context.evaluate_boolean("Transform() == Transform()") ||
      !context.evaluate_boolean("Pose() != Pose(1 m, 0 m, 0 deg)") ||
      !context.evaluate_boolean("Transform() != Transform(1 m, 0 m, 0 deg)") ||
      !evaluates_to(context, "Pose(1 m, 2 m, rotation).Rotation().Degrees()",
                    90.0, "deg") ||
      !evaluates_to(context,
                    "Transform(1 m, 2 m, rotation).Rotation().Degrees()", 90.0,
                    "deg") ||
      !evaluates_to(context,
                    "translation.Nearest([Translation(9 m, 9 m), Translation(4 "
                    "m, 4 m)]).X()",
                    4.0, "m") ||
      !evaluates_to(
          context,
          "origin.Nearest([Pose(5 m, 0 m, 0 deg), Pose(1 m, 0 m, 0 deg)]).X()",
          1.0, "m") ||
      !evaluates_to(context,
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
      context.evaluate(expression);
    } catch (const std::exception&) {
      rejected = true;
    }
    if (!rejected) {
      std::println(stderr, "invalid geometry scalar was accepted");
      return 1;
    }
  }

  bool invalid_geometry_rejected = false;
  try {
    context.evaluate_pose("Pose(3 s, 4 m, 90 deg)");
  } catch (const std::exception&) {
    invalid_geometry_rejected = true;
  }
  if (!invalid_geometry_rejected || context.evaluate_pose("pose") != pose) {
    std::println(
        stderr, "invalid geometry input was accepted or corrupted the context");
    return 1;
  }
  return 0;
}

int test_shapes() {
  EvaluationContext context;
  if (wpilib::expression::rename_qualified_variable_references(
          "field .  width + 2 m + other.field.width ", "field.width", "span") !=
      "field .  span + 2 m + other.field.width ") {
    std::println(stderr, "qualified rename did not preserve source");
    return 1;
  }
  if (wpilib::expression::rename_qualified_variable_references(
          "1e3 + .5E-2 + e3 + R\"(e3)\" + other.e3", "e3", "count") !=
      "1e3 + .5E-2 + count + R\"(e3)\" + other.e3") {
    std::println(stderr, "qualified rename changed a literal or member");
    return 1;
  }
  if (wpilib::expression::rename_qualified_variable_references(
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
  auto polygon = context.evaluate_polygon(
      "[Translation(0 m, 0 m), Translation(1 m, 0 m), Translation(0 m, 1 m)]");
  if (polygon.size() != 3 || polygon.at(1).X().value() != 1.0) {
    std::println(stderr, "polygon expression returned the wrong vertices");
    return 1;
  }
  context.set_variable("polygon", polygon);
  if (context.evaluate_polygon("polygon").size() != 3) {
    std::println(stderr, "polygon variable did not evaluate");
    return 1;
  }
  try {
    context.evaluate_polygon("[Translation(), 1]");
    std::println(stderr, "invalid polygon expression was accepted");
    return 1;
  } catch (const std::exception&) {
  }
  if (!context.evaluate_boolean(
          "Rectangle(Pose(), 4 m, 2 m).Contains(Translation(1 m, 0 m))") ||
      !context.evaluate_boolean(
          "Ellipse(Pose(), 2 m, 1 m).Intersects(Translation(2 m, 0 m))") ||
      !evaluates_to(context, "Rectangle(Pose(), 4 m, 2 m).XWidth()", 4.0,
                    "m") ||
      !evaluates_to(context,
                    "Ellipse(Pose(), 2 m, 1 m).Distance(Translation(3 m, 0 m))",
                    1.0, "m", 1e-8)) {
    std::println(stderr,
                 "rectangle or ellipse binding returned the wrong value");
    return 1;
  }

  EvaluationContext shapes;
  shapes.set_variables({
      variable("rect-id", "", "rect", "Rectangle(Pose(), 4 m, 2 m)"),
      variable("ellipse-id", "", "ellipse", "Ellipse(Pose(), 2 m, 1 m)"),
      variable("focus-id", "", "focus", "ellipse.FocalPoints()[0]"),
  });
  auto rectangle = shapes.evaluate_rectangle("rect");
  auto ellipse = shapes.evaluate_ellipse("ellipse");
  shapes.set_variable("otherRect", rectangle);
  shapes.set_variable("otherEllipse", ellipse);
  if (!shapes.evaluate_boolean("rect == otherRect") ||
      !shapes.evaluate_boolean("ellipse == otherEllipse") ||
      !shapes.evaluate_boolean("rect != Rectangle(Pose(), 2 m, 2 m)") ||
      !shapes.evaluate_boolean("ellipse != Ellipse(Pose(), 1 m, 1 m)") ||
      !shapes.evaluate_boolean("rect.Intersects(Translation(2 m, 0 m))") ||
      !shapes.evaluate_boolean("ellipse.Contains(Translation(1 m, 0 m))") ||
      !evaluates_to(shapes, "rect.YWidth()", 2.0, "m") ||
      !evaluates_to(shapes, "ellipse.XSemiAxis()", 2.0, "m") ||
      !evaluates_to(shapes, "ellipse.YSemiAxis()", 1.0, "m") ||
      !evaluates_to(shapes, "focus.X()", -(std::sqrt(3.0)), "m") ||
      !evaluates_to(shapes, "ellipse.FocalPoints()[1].X()", std::sqrt(3.0),
                    "m") ||
      !evaluates_to(shapes, "rect.Nearest(Translation(3 m, 0 m)).X()", 2.0,
                    "m") ||
      !evaluates_to(shapes, "ellipse.Nearest(Translation(3 m, 0 m)).X()", 2.0,
                    "m", 1e-8) ||
      !evaluates_to(shapes, "rect.Distance(Translation(3 m, 0 m))", 1.0, "m") ||
      !evaluates_to(shapes,
                    "rect.TransformBy(Transform(1 m, 0 m, 0 deg)).Center().X()",
                    1.0, "m") ||
      !evaluates_to(
          shapes,
          "ellipse.TransformBy(Transform(1 m, 0 m, 0 deg)).Center().X()", 1.0,
          "m") ||
      !evaluates_to(shapes,
                    "rect.RotateBy(Rotation(90 deg)).Rotation().Degrees()",
                    90.0, "deg") ||
      !evaluates_to(shapes,
                    "ellipse.RotateBy(Rotation(90 deg)).Rotation().Degrees()",
                    90.0, "deg") ||
      !evaluates_to(shapes,
                    "Rectangle(Pose(0 m, 0 m, 0 deg), Translation(4 m, 2 "
                    "m)).Center().X()",
                    2.0, "m") ||
      !evaluates_to(shapes, "Ellipse(Translation(0 m, 0 m), 2.0).YSemiAxis()",
                    2.0, "m") ||
      !evaluates_to(shapes, "Ellipse(Translation(0 m, 0 m), 2 ft).YSemiAxis()",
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
      shapes.evaluate(expression);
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

int test_implicit_multiplication() {
  EvaluationContext context;
  context.set_variables({variable("scale-id", "", "scale", "2"),
                         variable("width-id", "", "width", "3")});
  return !(evaluates_to(context, "scale width", 6.0, "") &&
           evaluates_to(context, "2width", 6.0, "") &&
           evaluates_to(context, "(scale + 1) width", 9.0, "") &&
           evaluates_to(context, "(scale + 1)2", 6.0, "") &&
           evaluates_to(context, "2(scale + 1)", 6.0, "") &&
           evaluates_to(context, "abs(-2)(width)", 6.0, ""));
}

int test_implicit_multiplication_precedence() {
  EvaluationContext context;
  context.set_variables({variable("scale-id", "", "scale", "2"),
                         variable("width-id", "", "width", "3")});
  return !(evaluates_to(context, "scale/3 m", 2.0 / 3.0, "1/m") &&
           evaluates_to(context, "2/3 m", 2.0 / 3.0, "1/m") &&
           evaluates_to(context, "(2.0/3) m", 2.0 / 3.0, "m") &&
           evaluates_to(context, "(-2.0/3) m", -2.0 / 3.0, "m") &&
           evaluates_to(context, "(2.0/3)(m + m)", 4.0 / 3.0, "m") &&
           evaluates_to(context, "12 / scale width", 2.0, "") &&
           evaluates_to(context, "scale width^2", 18.0, ""));
}

int test_implicit_multiplication_units() {
  EvaluationContext context;
  context.set_variables({variable("scale-id", "", "scale", "2")});
  return !(
      evaluates_to(context, "Pose(scale m, 4.719 m, 0 rad).X()", 2.0, "m") &&
      evaluates_to(context, "scale m/s^2", 2.0, "m/s^2") &&
      evaluates_to(context, "(scale + 1) m", 3.0, "m"));
}

int test_implicit_multiplication_rename() {
  const auto renamed = wpilib::expression::rename_variable_references(
      "2width m * width m", "width", "e3");
  if (renamed != "2 e3 m * e3 m") {
    std::println(stderr, "renaming a multiplied variable produced '{}'",
                 renamed);
    return 1;
  }
  EvaluationContext context;
  context.set_variables({variable("area-id", "", "area", renamed),
                         variable("width-id", "", "e3", "3")});
  return !evaluates_to(context, "area", 18.0, "m^2");
}

struct test_case {
  std::string_view name;
  int (*run)();
};

constexpr test_case tests[]{
    {"namespace_values_evaluate", test_namespace_values_evaluate},
    {"namespace_mutations_rejected", test_namespace_mutations_are_rejected},
    {"namespace_definitions_reject_invalid_paths",
     test_namespace_definitions_reject_invalid_paths},
    {"namespace_snapshots_are_isolated", test_namespace_snapshots_are_isolated},
    {"namespace_geometry_type_is_stable",
     test_namespace_geometry_variable_type_is_stable},
    {"variable_definition_dependency_order",
     test_variable_definitions_evaluate_in_dependency_order},
    {"method_argument_dependencies", test_method_argument_dependencies},
    {"method_argument_rename", test_method_argument_rename},
    {"rectangle_geometry_edit_preserves_variable",
     test_rectangle_geometry_edit_preserves_variable},
    {"geometry_offset_variable_plus_literal",
     test_variable_plus_literal_offset},
    {"geometry_offset_literal_plus_variable",
     test_literal_plus_variable_offset},
    {"geometry_offset_variable_minus_literal",
     test_variable_minus_literal_offset},
    {"geometry_offset_literal_minus_variable",
     test_literal_minus_variable_offset},
    {"geometry_edit_avoids_added_parentheses",
     test_geometry_edits_avoid_added_parentheses},
    {"geometry_edit_preserves_existing_parentheses",
     test_geometry_edits_preserve_existing_parentheses},
    {"geometry_offset_negative_avoids_added_parentheses",
     test_geometry_negative_offsets_avoid_added_parentheses},
    {"geometry_offset_operator_changes_across_zero",
     test_geometry_offset_changes_operator_across_zero},
    {"geometry_offset_units_and_namespaces",
     test_geometry_offsets_use_units_and_namespaces},
    {"geometry_offset_ambiguous_locked",
     test_ambiguous_geometry_offsets_stay_locked},
    {"circle_radius_geometry_edit", test_circle_radius_geometry_edit},
    {"flat_rectangle_constructor_edits",
     test_flat_rectangle_constructors_and_editing},
    {"polygon_rectangle_constructor_edits",
     test_polygon_rectangle_constructor_and_editing},
    {"flat_ellipse_constructor_edits",
     test_flat_ellipse_constructors_and_editing},
    {"regular_polygon_inscribed_circle", test_regular_polygon_inscribed_circle},
    {"regular_polygon_circumscribed_circle",
     test_regular_polygon_circumscribed_circle},
    {"regular_polygon_geometry_edits", test_regular_polygon_geometry_edits},
    {"flat_regular_polygon_constructor_edits",
     test_flat_regular_polygon_constructor_and_editing},
    {"regular_polygon_maximum_vertices",
     test_regular_polygon_maximum_vertex_count},
    {"regular_polygon_invalid_parameters",
     test_regular_polygon_rejects_invalid_parameters},
    {"locked_circle_retains_representation",
     test_locked_circle_retains_representation},
    {"rectangle_corner_geometry_edit", test_rectangle_corner_geometry_edit},
    {"polygon_geometry_edit_preserves_vertices",
     test_polygon_geometry_edit_preserves_other_vertices},
    {"polygon_batch_mixed_edits_preserve_source",
     test_polygon_batch_mixed_edits_preserve_source},
    {"polygon_batch_offsets_retain_dependencies",
     test_polygon_batch_offsets_retain_variable_dependencies},
    {"polygon_batch_rejects_locked_component",
     test_polygon_batch_rejects_locked_component},
    {"polygon_insert_first_edge", test_insert_polygon_vertex_on_first_edge},
    {"polygon_insert_closing_edge", test_insert_polygon_vertex_on_closing_edge},
    {"polygon_insert_invalid", test_invalid_polygon_vertex_insertion},
    {"polygon_remove_preserves_source",
     test_remove_polygon_vertex_preserves_remaining_source},
    {"polygon_remove_invalid", test_invalid_polygon_vertex_removal},
    {"polar_translation_geometry_locked",
     test_polar_translation_geometry_is_locked},
    {"geometry_constructor_parameter_names",
     test_geometry_constructor_parameter_names},
    {"nested_pose_geometry_heading_edit",
     test_nested_pose_geometry_heading_edit},
    {"planar_angle_only_constructors", test_planar_angle_only_constructors},
    {"planar_rotation_only_constructors",
     test_planar_rotation_only_constructors},
    {"planar_length_pair_constructors", test_planar_length_pair_constructors},
    {"planar_translation_only_constructors",
     test_planar_translation_only_constructors},
    {"planar_translation_angle_constructors",
     test_planar_translation_angle_constructors},
    {"planar_explicit_rotation_constructors",
     test_planar_explicit_rotation_constructors},
    {"planar_constructor_invalid_dimensions",
     test_planar_constructors_reject_invalid_dimensions},
    {"planar_shorthand_constructor_metadata",
     test_planar_shorthand_constructor_metadata},
    {"planar_heading_shorthand_geometry_edits",
     test_planar_shorthand_geometry_edits},
    {"planar_translation_shorthand_geometry_edits",
     test_planar_translation_shorthand_geometry_edits},
    {"planar_translation_angle_geometry_edit",
     test_planar_translation_angle_geometry_edit},
    {"invalid_geometry_edits_rejected",
     test_invalid_geometry_edits_are_rejected},
    {"draft_analysis_value_dependencies",
     test_draft_analysis_reports_value_and_dependencies},
    {"draft_analysis_incomplete", test_incomplete_draft_analysis},
    {"draft_analysis_rejects_mutation", test_draft_analysis_rejects_mutation},
    {"expression_metadata_registered_overloads",
     test_expression_metadata_uses_registered_overloads},
    {"builtin_pi_variable_definition", test_builtin_pi_in_variable_definition},
    {"project_variable_cannot_override_builtin_pi",
     test_project_variable_cannot_override_builtin_pi},
    {"namespace_cannot_override_builtin_pi",
     test_namespace_cannot_override_builtin_pi},
    {"namespace_roots_reject_language_globals",
     test_namespace_roots_cannot_override_language_globals},
    {"nested_namespaces_allow_reserved_names",
     test_nested_namespaces_may_use_reserved_names},
    {"expression_metadata_readable_geometry_types",
     test_expression_metadata_uses_readable_geometry_types},
    {"expression_metadata_min_max", test_expression_metadata_exposes_min_max},
    {"draft_analysis_geometry", test_draft_analysis_reports_geometry},
    {"draft_analysis_boolean", test_draft_analysis_reports_boolean},
    {"draft_analysis_invalid_syntax",
     test_draft_analysis_reports_invalid_syntax},
    {"draft_syntax_error_offsets", test_draft_syntax_error_offsets},
    {"draft_validation_error_ranges", test_draft_validation_error_ranges},
    {"draft_analysis_dimension_error",
     test_draft_analysis_reports_dimension_error},
    {"draft_analysis_incomplete_call", test_incomplete_call_draft_analysis},
    {"draft_analysis_incomplete_array", test_incomplete_array_draft_analysis},
    {"variable_definition_expression_kinds",
     test_variable_definitions_evaluate_expression_kinds},
    {"variable_document_declarations", test_variable_document_declarations},
    {"incremental_variable_document", test_incremental_variable_document},
    {"incremental_variable_document_published_base",
     test_incremental_variable_document_published_base},
    {"variable_document_recovery_and_duplicates",
     test_variable_document_recovery_and_duplicates},
    {"variable_document_partial_dependencies",
     test_variable_document_partial_dependencies},
    {"variable_document_replaces_previous_definitions",
     test_variable_document_replaces_previous_definitions},
    {"variable_document_namespaces_and_builtins",
     test_variable_document_namespaces_and_builtins},
    {"variable_document_lexical_members",
     test_variable_document_qualified_members},
    {"variable_document_no_shadowing_or_fallback",
     test_variable_document_nested_names_and_fallback},
    {"variable_document_quantity_units", test_variable_document_quantity_units},
    {"variable_document_cycles_and_recovery",
     test_variable_document_cycles_and_recovery},
    {"variable_document_namespace_collisions",
     test_variable_document_namespace_collisions},
    {"variable_document_explicit_types", test_variable_document_explicit_types},
    {"variable_document_first_invalid_and_ranges",
     test_variable_document_first_invalid_and_ranges},
    {"namespaced_geometry_definitions", test_namespaced_geometry_definitions},
    {"variable_definition_replacement_is_atomic",
     test_variable_definition_replacement_is_atomic},
    {"quantity_dimension_is_preserved",
     test_quantity_dimension_is_preserved_across_updates},
    {"variable_dependency_cycles_are_rejected",
     test_variable_dependency_cycles_are_rejected},
    {"unsupported_variable_values_are_rejected",
     test_unsupported_variable_values_are_rejected},
    {"variable_initializers_are_read_only",
     test_variable_initializers_are_read_only},
    {"reserved_variable_names_are_rejected",
     test_reserved_variable_names_are_rejected},
    {"geometry_method_names_cannot_be_variables",
     test_geometry_method_names_cannot_be_variables},
    {"variable_set_replacement_removes_old_variables",
     test_variable_set_replacement_removes_previous_variables},
    {"variable_reference_rename_preserves_source",
     test_variable_reference_rename_preserves_source},
    {"variable_rename_rejects_incomplete",
     test_variable_rename_rejects_incomplete_expression},
    {"qualified_variable_rename_rejects_incomplete",
     test_qualified_variable_rename_rejects_incomplete_expression},
    {"variable_rename_rejects_invalid_syntax",
     test_variable_rename_rejects_invalid_syntax},
    {"variable_reference_rename_rejects_invalid_names",
     test_variable_reference_rename_rejects_invalid_names},
    {"variable_references_and_rename", test_variable_references_and_rename},
    {"variable_dependency_graph_refreshes",
     test_variable_dependency_graph_refreshes_on_definition_update},
    {"quantity_dimension_persists",
     test_quantity_dimension_persists_across_definition_updates},
    {"geometry_variable_type_persists",
     test_geometry_variable_type_persists_across_definition_reload},
    {"setup_replacement_many_expressions",
     test_setup_replacement_with_many_expressions},
    {"arithmetic_and_variables", test_arithmetic_and_variables},
    {"read_only_expressions", test_read_only_expressions},
    {"error_messages", test_error_messages},
    {"context_copies", test_context_copies},
    {"unit_expressions", test_unit_expressions},
    {"in_dimension_mismatch_returns_error",
     test_in_dimension_mismatch_returns_error},
    {"try_as_non_linear_unit_returns_no_value",
     test_try_as_non_linear_unit_returns_no_value},
    {"try_as_failure_preserves_output", test_try_as_failure_preserves_output},
    {"implicit_multiplication", test_implicit_multiplication},
    {"implicit_multiplication_precedence",
     test_implicit_multiplication_precedence},
    {"implicit_multiplication_units", test_implicit_multiplication_units},
    {"implicit_multiplication_rename", test_implicit_multiplication_rename},
    {"identifiers", test_identifiers},
    {"measurement_math", test_measurement_math},
    {"dimensionless_math_wrappers", test_dimensionless_math_wrappers},
    {"dimension_preserving_math_wrappers",
     test_dimension_preserving_math_wrappers},
    {"integer_rounding_math_wrappers", test_integer_rounding_math_wrappers},
    {"binary_math_wrappers", test_binary_math_wrappers},
    {"trigonometric_math_wrappers", test_trigonometric_math_wrappers},
    {"quantity_predicate_math_wrappers", test_quantity_predicate_math_wrappers},
    {"quantity_comparison_operators", test_quantity_comparison_operators},
    {"math_wrapper_dimension_errors", test_math_wrapper_dimension_errors},
    {"geometry_constructors", test_geometry_constructors},
    {"nonfinite_planar_geometry_rejected",
     test_non_finite_planar_geometry_is_rejected},
    {"nonfinite_shapes_rejected", test_non_finite_shapes_are_rejected},
    {"typed_geometry_evaluation_rejects_overflow",
     test_typed_geometry_evaluation_rejects_overflow},
    {"nonfinite_geometry_definition_rejected",
     test_non_finite_geometry_definitions_are_rejected_atomically},
    {"geometry_operations", test_geometry_operations},
    {"shapes", test_shapes},
};

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  if (argc > 2) {
    std::println(stderr, "Usage: choreo_expression_evaluation_test [case]");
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
