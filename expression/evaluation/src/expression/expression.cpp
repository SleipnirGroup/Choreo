// Copyright (c) Choreo contributors

#include "choreo/expression/evaluation/expression.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <choreo/expression/quantity_bindings.hpp>
#include <choreo/expression/syntax.hpp>
#include <wpi/units/angle.hpp>
#include <wpi/units/area.hpp>
#include <wpi/units/length.hpp>

#include "expression_ast.hpp"
#include "expression_engine.hpp"

namespace wpilib::expression {
namespace {

using detail::Ellipse;
using detail::get_member_path;
using detail::Pose;
using detail::Rectangle;
using detail::Rotation;
using detail::Transform;
using detail::Translation;

/// Keep source-shape nodes for editing and classify registered units as values.
using ExpressionParser =
    chaiscript::parser::ChaiScript_Parser<chaiscript::eval::Noop_Tracer,
                                          chaiscript::optimizer::No_Optimizer,
                                          512, true, true>;

ExpressionParser make_expression_parser() {
  /// Reuse the quantity library's unit-name rule in editing and evaluation
  /// parses.
  ExpressionParser parser;
  auto options = choreo::expression::quantity_parse_options();
  parser.set_expression_units(std::move(options.is_unit));
  return parser;
}

/// Holds the reusable interpreter and its pristine state for one context cache.
struct CachedEngine {
  chaiscript::ChaiScript engine{{},
                                {},
                                {chaiscript::Options::No_Load_Modules,
                                 chaiscript::Options::No_External_Scripts},
                                {chaiscript::Library_Options::No_IO}};
  chaiscript::ChaiScript::State initial_state;
  std::map<std::string, chaiscript::Boxed_Value> initial_locals;
  ExpressionParser parser = make_expression_parser();

  CachedEngine() {
    detail::configure_engine(engine, {});
    initial_state = engine.get_state();
    initial_locals = engine.get_locals();
  }
};

using NamespacePaths = std::set<std::string>;

/// Tracks both dependency directions: evaluation uses prerequisites, while
/// edits use dependents.
struct ExpressionDependencyGraph {
  using Names = std::set<std::string>;

  void add_node(std::string_view name) {
    m_dependencies.try_emplace(std::string(name));
    m_dependents.try_emplace(std::string(name));
  }

  void set_dependencies(std::string_view name, Names dependencies) {
    /// Keep reverse links synchronized when a variable's prerequisites change.
    const std::string key{name};
    add_node(key);
    auto& previous = m_dependencies[key];
    for (const auto& dependency : previous) {
      m_dependents[dependency].erase(key);
    }
    previous = std::move(dependencies);
    for (const auto& dependency : previous) {
      add_node(dependency);
      m_dependents[dependency].insert(key);
    }
  }

  const Names& dependencies_of(std::string_view name) const {
    auto found = m_dependencies.find(std::string(name));
    return found == m_dependencies.end() ? empty_names() : found->second;
  }

  const Names& dependents_of(std::string_view name) const {
    auto found = m_dependents.find(std::string(name));
    return found == m_dependents.end() ? empty_names() : found->second;
  }

 private:
  static const Names& empty_names() {
    static const Names empty;
    return empty;
  }

  std::map<std::string, Names> m_dependencies;
  std::map<std::string, Names> m_dependents;
};

std::invalid_argument syntax_error(
    const chaiscript::exception::eval_error& error) {
  /// Hide ChaiScript's dispatch wording behind an expression-facing diagnostic.
  constexpr std::string_view dispatch_prefix =
      "Error with function dispatch for function '";
  std::string reason = error.reason;
  if (reason.starts_with(dispatch_prefix)) {
    auto end = reason.find('\'', dispatch_prefix.size());
    if (end != std::string::npos) {
      reason =
          "invalid arguments for '" +
          reason.substr(dispatch_prefix.size(), end - dispatch_prefix.size()) +
          "'";
    }
  }
  return std::invalid_argument("Syntax error: " + reason);
}

chaiscript::Boxed_Value evaluate_ast(chaiscript::ChaiScript& engine,
                                     const chaiscript::AST_Node& expression) {
  /// Evaluation errors use the same public error shape as parser failures.
  try {
    return engine.eval(expression);
  } catch (const chaiscript::Boxed_Value& error) {
    throw syntax_error(
        chaiscript::boxed_cast<const chaiscript::exception::eval_error&>(
            error));
  }
}

void collect_namespace_paths(const detail::Variables& variables,
                             const std::string& prefix, NamespacePaths& paths) {
  // Record namespace roots and their members from the frozen context snapshot.
  for (const auto& [name, value] : variables) {
    auto path = prefix.empty() ? name : prefix + "." + name;
    if (!prefix.empty() ||
        std::holds_alternative<detail::NamespacePtr>(value.value)) {
      paths.insert(path);
    }
    if (const auto* nested = std::get_if<detail::NamespacePtr>(&value.value)) {
      collect_namespace_paths((*nested)->members, path, paths);
    }
  }
}

const detail::VariableRecord* find_variable_by_id(
    const detail::Variables& variables, std::string_view id) {
  /// Namespace contents are stored recursively, so ID lookups recurse too.
  for (const auto& [_, record] : variables) {
    if (record.id == id && !id.empty()) {
      return &record;
    }
    if (const auto* nested = std::get_if<detail::NamespacePtr>(&record.value);
        nested != nullptr && *nested) {
      if (auto* found = find_variable_by_id((*nested)->members, id)) {
        return found;
      }
    }
  }
  return nullptr;
}

const detail::VariableRecord* find_variable_record(
    const detail::Variables& variables, std::string_view path) {
  /// Resolve a dotted path one namespace at a time without flattening storage.
  const detail::Variables* current = &variables;
  const detail::VariableRecord* record = nullptr;
  std::size_t start = 0;
  while (start < path.size()) {
    auto separator = path.find('.', start);
    auto name = path.substr(start, separator == std::string_view::npos
                                       ? path.size() - start
                                       : separator - start);
    auto found = current->find(std::string(name));
    if (found == current->end()) {
      return nullptr;
    }
    record = &found->second;
    if (separator == std::string_view::npos) {
      return record;
    }
    const auto* nested = std::get_if<detail::NamespacePtr>(&record->value);
    if (nested == nullptr || !*nested) {
      return nullptr;
    }
    current = &(*nested)->members;
    start = separator + 1;
  }
  return nullptr;
}

void collect_variable_info(const detail::Variables& variables,
                           const std::string& namespace_path,
                           std::vector<VariableInfo>& result) {
  /// Public APIs expose a flat list, while the context stores nested
  /// namespaces.
  for (const auto& [name, record] : variables) {
    if (const auto* nested = std::get_if<detail::NamespacePtr>(&record.value);
        nested != nullptr && *nested) {
      auto child_path =
          namespace_path.empty() ? name : namespace_path + "." + name;
      collect_variable_info((*nested)->members, child_path, result);
      continue;
    }
    if (record.id.empty()) {
      continue;
    }
    VariableInfo info;
    info.definition = {record.id, namespace_path, name, record.expression};
    info.type = static_cast<VariableType>(record.declared_type->type);
    info.definition.expected_type = info.type;
    if (record.declared_type->type == detail::VariableType::quantity) {
      info.dimension = record.declared_type->dimension;
      info.definition.expected_dimension = info.dimension;
    }
    std::visit(
        [&](const auto& value) {
          using Value = std::decay_t<decltype(value)>;
          if constexpr (!std::is_same_v<Value, detail::NamespacePtr>) {
            info.value = value;
          }
        },
        record.value);
    result.push_back(std::move(info));
  }
}

void collect_declared_paths(const std::vector<VariableDefinition>& definitions,
                            std::map<std::string, std::size_t>& indices,
                            NamespacePaths& namespace_paths,
                            std::set<std::string>& declared_variables) {
  /// Build qualified-name indexes and reject collisions before parsing or
  /// evaluation.
  std::set<std::string> namespace_prefixes;
  std::set<std::string> ids;
  detail::Variables identifiers;
  for (std::size_t index = 0; index < definitions.size(); ++index) {
    const auto& definition = definitions[index];
    if (definition.id.empty() || definition.name.empty() ||
        definition.expression.empty()) {
      throw std::invalid_argument(
          "variable id, name, and expression must not be empty");
    }
    if (!ids.insert(definition.id).second) {
      throw std::invalid_argument("duplicate variable id: " + definition.id);
    }
    detail::store_variable(identifiers, definition.name,
                           units::precise_measurement{}, nullptr, {}, {},
                           !definition.namespace_path.empty());
    identifiers.clear();
    if (!definition.namespace_path.empty() &&
        definition.namespace_path.back() == '.') {
      throw std::invalid_argument("invalid namespace path");
    }
    std::string path;
    std::size_t start = 0;
    while (start < definition.namespace_path.size()) {
      auto end = definition.namespace_path.find('.', start);
      auto part = definition.namespace_path.substr(
          start, end == std::string::npos ? std::string::npos : end - start);
      if (part.empty()) {
        throw std::invalid_argument("invalid namespace path");
      }
      detail::store_variable(identifiers, part, units::precise_measurement{},
                             nullptr, {}, {}, start != 0);
      identifiers.clear();
      path = path.empty() ? part : path + "." + part;
      namespace_prefixes.insert(path);
      namespace_paths.insert(path);
      if (end == std::string::npos) {
        break;
      }
      start = end + 1;
    }
    auto qualified_name =
        definition.namespace_path.empty()
            ? definition.name
            : definition.namespace_path + "." + definition.name;
    if (!indices.emplace(qualified_name, index).second) {
      throw std::invalid_argument("duplicate variable name: " + qualified_name);
    }
    namespace_paths.insert(qualified_name);
    if (definition.namespace_path.empty()) {
      declared_variables.insert(definition.name);
    }
  }
  for (const auto& [path, index] : indices) {
    if (namespace_prefixes.contains(path)) {
      throw std::invalid_argument("variable conflicts with namespace: " + path);
    }
  }
}

void collect_references(const chaiscript::AST_Node& node,
                        const std::map<std::string, std::size_t>& indices,
                        std::set<std::size_t>& dependencies,
                        bool call_target = false) {
  /// AST references feed both dependency ordering and analysis results.
  using Type = chaiscript::AST_Node_Type;
  auto children = node.get_children();
  if (node.identifier == Type::Dot_Access && children.size() == 2) {
    std::string path;
    if (!call_target && get_member_path(node, path)) {
      if (auto found = indices.find(path); found != indices.end()) {
        dependencies.insert(found->second);
      }
    }
    collect_references(children[0].get(), indices, dependencies);
    if (children[1].get().identifier != Type::Id) {
      collect_references(children[1].get(), indices, dependencies);
    }
    return;
  }
  if (node.identifier == Type::Id) {
    if (call_target) {
      return;
    }
    if (auto found = indices.find(node.text); found != indices.end()) {
      dependencies.insert(found->second);
    }
    return;
  }
  const bool is_call = node.identifier == Type::Fun_Call ||
                       node.identifier == Type::Unused_Return_Fun_Call;
  for (std::size_t index = 0; index < children.size(); ++index) {
    collect_references(children[index].get(), indices, dependencies,
                       is_call && index == 0);
  }
}

std::size_t source_offset(std::string_view source,
                          const chaiscript::File_Position& position);

struct SourceEdit {
  std::size_t start;
  std::size_t length;
  std::string replacement;
  bool qualified;
};

/// Preserve parser-derived spans so rewrites leave surrounding source intact.
void add_reference_edit(const chaiscript::AST_Node& node,
                        std::string_view source, std::string_view replacement,
                        bool qualified, std::vector<SourceEdit>& edits) {
  /// Verify the parser span before recording an edit, so offsets are not
  /// guessed.
  auto start = source_offset(source, node.start());
  if (source.substr(start, node.text.size()) != node.text) {
    throw std::invalid_argument(
        "AST source location does not match identifier");
  }
  edits.push_back(
      {start, node.text.size(), std::string(replacement), qualified});
}

void collect_reference_edits(const chaiscript::AST_Node& node,
                             std::string_view source, std::string_view target,
                             std::string_view replacement,
                             std::vector<SourceEdit>& edits,
                             bool call_target = false) {
  /// Walk parsed identifiers rather than replacing text, preserving unrelated
  /// source.
  using Type = chaiscript::AST_Node_Type;
  auto children = node.get_children();
  if (node.identifier == Type::Dot_Access && children.size() == 2) {
    std::string path;
    if (!call_target && get_member_path(node, path) && path == target) {
      add_reference_edit(children[1].get(), source, replacement, true, edits);
    }
    collect_reference_edits(children[0].get(), source, target, replacement,
                            edits);
    if (children[1].get().identifier != Type::Id) {
      collect_reference_edits(children[1].get(), source, target, replacement,
                              edits);
    }
    return;
  }
  if (node.identifier == Type::Id) {
    if (!call_target && node.text == target) {
      add_reference_edit(node, source, replacement, false, edits);
    }
    return;
  }

  const bool is_call = node.identifier == Type::Fun_Call ||
                       node.identifier == Type::Unused_Return_Fun_Call;
  for (std::size_t index = 0; index < children.size(); ++index) {
    collect_reference_edits(children[index].get(), source, target, replacement,
                            edits, is_call && index == 0);
  }
}

detail::VariableValue unbox_variable_value(chaiscript::ChaiScript& engine,
                                           const chaiscript::Boxed_Value& value,
                                           std::string_view name) {
  /// Convert runtime results into the variant stored by EvaluationContext.
  /// Plain numeric values become dimensionless quantities; geometry is
  /// type-checked.
  auto type = value.get_type_info();
  if (type.bare_equal(chaiscript::user_type<units::precise_measurement>())) {
    return chaiscript::boxed_cast<units::precise_measurement>(value);
  }
  if (type.bare_equal(chaiscript::user_type<Pose>())) {
    return chaiscript::boxed_cast<Pose>(value);
  }
  if (type.bare_equal(chaiscript::user_type<Translation>())) {
    return chaiscript::boxed_cast<Translation>(value);
  }
  if (type.bare_equal(chaiscript::user_type<detail::Polygon>())) {
    return chaiscript::boxed_cast<detail::Polygon>(value);
  }
  if (type.bare_equal(
          chaiscript::user_type<std::vector<chaiscript::Boxed_Value>>())) {
    std::vector<Translation> vertices;
    const auto& values =
        chaiscript::boxed_cast<const std::vector<chaiscript::Boxed_Value>&>(
            value);
    vertices.reserve(values.size());
    for (const auto& item : values) {
      try {
        vertices.push_back(chaiscript::boxed_cast<Translation>(item));
      } catch (const chaiscript::exception::bad_boxed_cast&) {
        throw std::invalid_argument(
            "polygon vertices must be Translation values: " +
            std::string(name));
      }
    }
    return detail::Polygon{std::move(vertices)};
  }
  if (type.bare_equal(chaiscript::user_type<Rotation>())) {
    return chaiscript::boxed_cast<Rotation>(value);
  }
  if (type.bare_equal(chaiscript::user_type<Transform>())) {
    return chaiscript::boxed_cast<Transform>(value);
  }
  if (type.bare_equal(chaiscript::user_type<Rectangle>())) {
    return chaiscript::boxed_cast<Rectangle>(value);
  }
  if (type.bare_equal(chaiscript::user_type<Ellipse>())) {
    return chaiscript::boxed_cast<Ellipse>(value);
  }
  if (type.bare_equal(chaiscript::user_type<double>())) {
    return units::precise_measurement{chaiscript::boxed_cast<double>(value),
                                      {}};
  }
  if (type.bare_equal(chaiscript::user_type<int>())) {
    return units::precise_measurement{
        static_cast<double>(chaiscript::boxed_cast<int>(value)), {}};
  }
  if (type.bare_equal(chaiscript::user_type<std::int64_t>())) {
    return units::precise_measurement{
        static_cast<double>(chaiscript::boxed_cast<std::int64_t>(value)), {}};
  }
  try {
    return engine.boxed_cast<units::precise_measurement>(value);
  } catch (const chaiscript::exception::bad_boxed_cast&) {
    throw std::invalid_argument("unsupported variable value type: " +
                                std::string(name));
  }
}

const std::set<std::string_view>& safe_functions() {
  /// Validation and metadata share this allowlist so advertised calls are
  /// callable.
  static const std::set<std::string_view> safe_functions{"quantity",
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
                                                         "fma",
                                                         "floor",
                                                         "fmax",
                                                         "fmin",
                                                         "fmod",
                                                         "fpclassify",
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
                                                         "min",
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
                                                         "Pose",
                                                         "Translation",
                                                         "Rotation",
                                                         "Transform",
                                                         "Rectangle",
                                                         "Polygon",
                                                         "Ellipse",
                                                         "Inscribed",
                                                         "Circumscribed",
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
                                                         "Size"};
  return safe_functions;
}

std::string expression_type_name(const chaiscript::ChaiScript& engine,
                                 const chaiscript::Type_Info& type) {
  /// Normalize implementation types to the names used by expression metadata.
  if (type.bare_equal(chaiscript::user_type<wpi::units::meter_t>())) {
    return "Length";
  }
  if (type.bare_equal(chaiscript::user_type<wpi::units::radian_t>()) ||
      type.bare_equal(chaiscript::user_type<wpi::units::degree_t>())) {
    return "Angle";
  }
  if (type.bare_equal(chaiscript::user_type<wpi::units::square_meter_t>())) {
    return "Area";
  }
  if (type.bare_equal(chaiscript::user_type<units::precise_measurement>())) {
    return "Quantity";
  }
  return engine.get_type_name(type);
}

std::vector<std::string> expression_parameter_names(
    std::string_view name, const std::vector<std::string>& parameter_types) {
  /// Map registered overload signatures to labels suitable for UI call hints.
  const auto matches = [&](std::initializer_list<std::string_view> expected) {
    return parameter_types.size() == expected.size() &&
           std::equal(parameter_types.begin(), parameter_types.end(),
                      expected.begin(),
                      [](const std::string& actual, std::string_view wanted) {
                        return actual == wanted;
                      });
  };
  if (name == "Pose" || name == "Transform") {
    if (matches({"Angle"})) {
      return {"heading"};
    }
    if (matches({"Rotation"})) {
      return {"rotation"};
    }
    if (matches({"Translation"})) {
      return {"translation"};
    }
    if (matches({"Length", "Length"})) {
      return {"x", "y"};
    }
    if (matches({"Translation", "Angle"})) {
      return {"translation", "heading"};
    }
    if (matches({"Translation", "Rotation"})) {
      return {"translation", "rotation"};
    }
    if (matches({"Length", "Length", "Angle"})) {
      return {"x", "y", "heading"};
    }
    if (matches({"Length", "Length", "Rotation"})) {
      return {"x", "y", "rotation"};
    }
    if (name == "Transform" && matches({"Pose", "Pose"})) {
      return {"initialPose", "finalPose"};
    }
  } else if (name == "Translation") {
    if (matches({"Length", "Length"})) {
      return {"x", "y"};
    }
    if (matches({"Length", "Angle"})) {
      return {"radius", "angle"};
    }
    if (matches({"Length", "Rotation"})) {
      return {"radius", "rotation"};
    }
  } else if (name == "Rotation") {
    if (matches({"Angle"})) {
      return {"angle"};
    }
    if (matches({"double", "double"})) {
      return {"cos", "sin"};
    }
  } else if (name == "Rectangle") {
    if (matches({"Length", "Length"})) {
      return {"width", "height"};
    }
    if (matches({"Pose", "Length", "Length"})) {
      return {"center", "width", "height"};
    }
    if (matches({"Pose", "Translation"})) {
      return {"corner", "oppositeCorner"};
    }
    if (matches({"Length", "Length", "Length", "Length"})) {
      return {"x", "y", "width", "height"};
    }
    if (matches({"Length", "Length", "Angle", "Length", "Length"})) {
      return {"x", "y", "heading", "width", "height"};
    }
  } else if (name == "Polygon" && matches({"Rectangle"})) {
    return {"rectangle"};
  } else if (name == "Ellipse") {
    if (matches({"Pose", "Length", "Length"})) {
      return {"center", "xSemiAxis", "ySemiAxis"};
    }
    if (matches({"Translation", "double"}) ||
        matches({"Translation", "Length"})) {
      return {"center", "radius"};
    }
    if (matches({"Length", "Length", "Length"})) {
      return {"x", "y", "radius"};
    }
    if (matches({"Length", "Length", "Length", "Length"})) {
      return {"x", "y", "xSemiAxis", "ySemiAxis"};
    }
    if (matches({"Length", "Length", "Angle", "Length", "Length"})) {
      return {"x", "y", "heading", "xSemiAxis", "ySemiAxis"};
    }
  } else if ((name == "Inscribed" || name == "Circumscribed") &&
             matches({"Pose", "Length", "Quantity"})) {
    return {"center", "radius", "vertexCount"};
  } else if ((name == "Inscribed" || name == "Circumscribed") &&
             matches({"Length", "Length", "Angle", "Length", "Quantity"})) {
    return {"x", "y", "heading", "radius", "vertexCount"};
  }
  return {};
}

class LocatedExpressionError : public std::invalid_argument {
 public:
  LocatedExpressionError(std::string message, const chaiscript::AST_Node& node)
      : std::invalid_argument{std::move(message)},
        start{node.start()},
        end{node.end()} {}

  chaiscript::File_Position start;
  chaiscript::File_Position end;
};

void validate_expression(const chaiscript::AST_Node& node,
                         const detail::Variables& variables,
                         const NamespacePaths& namespace_paths,
                         const std::set<std::string>& declared_variables) {
  // Calls and operators are restricted to the library's read-only expression
  // surface.
  const auto& allowed_functions = safe_functions();
  static const std::set<std::string_view> safe_operators{
      "+", "-", "*", "/", "^", "==", "!=", "<", "<=", ">", ">=", "!"};
  using Type = chaiscript::AST_Node_Type;
  auto children = node.get_children();
  std::string path;
  // Resolve namespace member chains against declared paths; method calls are
  // checked below.
  if (node.identifier == Type::Dot_Access && get_member_path(node, path)) {
    auto separator = path.find('.');
    if (separator != std::string::npos &&
        namespace_paths.contains(path.substr(0, separator))) {
      if (!namespace_paths.contains(path)) {
        throw LocatedExpressionError("unknown namespace member: " + path, node);
      }
      return;
    }
  }
  switch (node.identifier) {
    case Type::File:
      // Multiple top-level statements would permit scripts instead of one
      // expression.
      if (children.size() != 1) {
        throw LocatedExpressionError("expected a single read-only expression",
                                     node);
      }
      break;
    case Type::Id:
      // Bare identifiers must be context values, units, allowed functions, or
      // booleans.
      if (!variables.contains(node.text) &&
          !declared_variables.contains(node.text) &&
          !choreo::expression::unit_registry().contains(node.text) &&
          !choreo::expression::constant_registry().contains(node.text) &&
          !allowed_functions.contains(node.text) && node.text != "true" &&
          node.text != "false") {
        throw LocatedExpressionError(
            "unknown expression identifier: " + node.text, node);
      }
      break;
    case Type::Fun_Call:
      // Reject indirect calls and built-ins such as eval, use, and namespace.
      if (children.empty() || children.front().get().identifier != Type::Id ||
          !allowed_functions.contains(children.front().get().text)) {
        throw LocatedExpressionError(
            "function is not permitted in an expression", node);
      }
      break;
    case Type::Binary:
    case Type::Prefix:
      // Exclude mutation operators such as increment and compound assignment.
      if (!safe_operators.contains(node.text)) {
        throw LocatedExpressionError(
            "operator is not permitted in an expression", node);
      }
      break;
    case Type::Constant:
    case Type::Arg_List:
    case Type::Dot_Access:
    case Type::Array_Call:
    case Type::Inline_Array:
    case Type::Logical_And:
    case Type::Logical_Or:
    case Type::Parenthesized:
    case Type::Power:
    case Type::Implicit_Multiply:
      // These expression nodes are allowed only after all of their children are
      // validated.
      break;
    default:
      // Reject assignments, declarations, control flow, lambdas, and other
      // script nodes.
      throw LocatedExpressionError("only read-only expressions are permitted",
                                   node);
  }
  for (const auto& child : children) {
    validate_expression(child.get(), variables, namespace_paths,
                        declared_variables);
  }
}

std::size_t source_offset(std::string_view source,
                          const chaiscript::File_Position& position) {
  /// Translate ChaiScript's one-based line and column into a string offset.
  if (position.line <= 0 || position.column <= 0) {
    throw std::invalid_argument("invalid setup source location");
  }
  std::size_t offset = 0;
  for (int line = 1; line < position.line; ++line) {
    auto newline = source.find('\n', offset);
    if (newline == std::string_view::npos) {
      throw std::invalid_argument("invalid setup source location");
    }
    offset = newline + 1;
  }
  offset += static_cast<std::size_t>(position.column - 1);
  if (offset > source.size()) {
    throw std::invalid_argument("invalid setup source location");
  }
  return offset;
}

bool needs_rename_separator(std::string_view source, const SourceEdit& edit) {
  /// Prevent a renamed identifier from merging into a numeric exponent, e.g.
  /// 2e3.
  if (edit.qualified || edit.start == 0 || edit.length == 0 ||
      edit.start + edit.length > source.size() || edit.replacement.size() < 2) {
    return false;
  }
  const char previous = source[edit.start - 1];
  const char first = edit.replacement.front();
  return (std::isdigit(static_cast<unsigned char>(previous)) ||
          previous == '.') &&
         (first == 'e' || first == 'E') &&
         std::isdigit(static_cast<unsigned char>(edit.replacement[1]));
}

std::string apply_reference_edits(std::string_view source,
                                  std::vector<SourceEdit> edits) {
  /// Apply validated, non-overlapping spans while copying untouched text
  /// verbatim.
  std::sort(edits.begin(), edits.end(), [](const auto& lhs, const auto& rhs) {
    return lhs.start < rhs.start;
  });

  std::string result;
  std::size_t copied = 0;
  for (const auto& edit : edits) {
    if (edit.start < copied || edit.start + edit.length > source.size()) {
      throw std::invalid_argument("overlapping or invalid AST source edits");
    }
    result.append(source.substr(copied, edit.start - copied));
    if (needs_rename_separator(source, edit)) {
      result += ' ';
    }
    result.append(edit.replacement);
    copied = edit.start + edit.length;
  }
  result.append(source.substr(copied));
  return result;
}

bool is_rename_identifier(std::string_view name) {
  if (name.empty() ||
      !(std::isalpha(static_cast<unsigned char>(name.front())) ||
        name.front() == '_')) {
    return false;
  }
  return std::all_of(name.begin() + 1, name.end(), [](unsigned char ch) {
    return std::isalnum(ch) || ch == '_';
  });
}

void validate_qualified_rename(std::string_view target,
                               std::string_view replacement) {
  if (!is_rename_identifier(replacement)) {
    throw std::invalid_argument("invalid variable name");
  }
  for (std::size_t start = 0;;) {
    const auto end = target.find('.', start);
    if (!is_rename_identifier(target.substr(
            start, end == std::string_view::npos ? end : end - start))) {
      throw std::invalid_argument("invalid qualified variable name");
    }
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1;
  }
}

std::string rename_references_with_ast(std::string_view source,
                                       std::string_view target,
                                       std::string_view replacement) {
  /// Parsing supplies exact identifier spans; the edit pass preserves
  /// formatting.
  if (std::all_of(source.begin(), source.end(),
                  [](unsigned char ch) { return std::isspace(ch) != 0; })) {
    throw std::invalid_argument("expression is empty");
  }
  auto parser = make_expression_parser();
  chaiscript::AST_NodePtr parsed;
  try {
    parsed = parser.parse(std::string(source), "expression");
  } catch (const chaiscript::exception::eval_error& error) {
    throw syntax_error(error);
  }
  std::vector<SourceEdit> edits;
  collect_reference_edits(*parsed, source, target, replacement, edits);
  return apply_reference_edits(source, std::move(edits));
}

template <typename Result, typename Cache>
Result evaluate_result(Cache& engine_cache, const detail::Variables& variables,
                       std::string_view source) {
  /// Typed entry points share this parse, validate, execute, and convert
  /// pipeline.
  std::lock_guard lock(engine_cache.mutex);
  if (!engine_cache.cache) {
    engine_cache.cache.emplace();
  }
  auto& cache = *engine_cache.cache;
  chaiscript::AST_NodePtr parsed;
  try {
    parsed = cache.parser.parse(std::string(source), "expression");
  } catch (const chaiscript::exception::eval_error& error) {
    throw syntax_error(error);
  }
  NamespacePaths namespace_paths;
  collect_namespace_paths(variables, "", namespace_paths);
  std::set<std::string> declared_variables;
  for (const auto& [name, _] : variables) {
    declared_variables.insert(name);
  }
  validate_expression(*parsed, variables, namespace_paths, declared_variables);
  /// Reset the interpreter before installing this context's globals to prevent
  /// locals or state from one evaluation leaking into the next.
  cache.engine.set_state(cache.initial_state);
  cache.engine.set_locals(cache.initial_locals);
  detail::configure_globals(cache.engine, variables);
  auto result = [&]() -> Result {
    try {
      auto boxed = evaluate_ast(cache.engine, *parsed);
      if constexpr (std::is_same_v<Result, detail::Polygon>) {
        auto value = unbox_variable_value(cache.engine, boxed, "expression");
        if (auto* polygon = std::get_if<detail::Polygon>(&value)) {
          return std::move(*polygon);
        }
        throw std::invalid_argument("expression result is not a polygon");
      } else if constexpr (std::is_same_v<Result,
                                          std::variant<bool, VariableValue>>) {
        if (boxed.get_type_info().bare_equal(chaiscript::user_type<bool>())) {
          return chaiscript::boxed_cast<bool>(boxed);
        }
        auto value = unbox_variable_value(cache.engine, boxed, "expression");
        detail::validate_geometry(value);
        return std::visit(
            [](auto&& item) -> Result {
              using T = std::decay_t<decltype(item)>;
              if constexpr (std::is_same_v<T, detail::NamespacePtr>) {
                throw std::invalid_argument("expression result is a namespace");
              } else {
                return VariableValue{std::forward<decltype(item)>(item)};
              }
            },
            std::move(value));
      } else {
        return cache.engine.template boxed_cast<Result>(boxed);
      }
    } catch (const chaiscript::exception::eval_error& error) {
      throw syntax_error(error);
    }
  }();
  if constexpr (std::is_constructible_v<detail::VariableValue, Result> &&
                !std::is_same_v<Result, units::precise_measurement> &&
                !std::is_same_v<Result, bool>) {
    detail::VariableValue geometry{std::move(result)};
    detail::validate_geometry(geometry);
    return std::get<Result>(std::move(geometry));
  }
  return result;
}

}  // namespace

struct EvaluationContext::Impl {
  /// Values and ID-based dependencies form one copy-on-write context snapshot.
  detail::Variables variables;
  ExpressionDependencyGraph dependency_graph;
};

struct EvaluationContext::EngineCache {
  /// Serializes access to the reusable interpreter shared by context copies.
  std::mutex mutex;
  std::optional<CachedEngine> cache;
};

EvaluationContext::EvaluationContext()
    : m_engine_cache(std::make_shared<EngineCache>()) {}

EvaluationContext::EvaluationContext(EvaluationContext&& other) noexcept
    : m_impl(std::move(other.m_impl)), m_engine_cache(other.m_engine_cache) {}

EvaluationContext& EvaluationContext::operator=(
    EvaluationContext&& other) noexcept {
  if (this != &other) {
    m_impl = std::move(other.m_impl);
    m_engine_cache = other.m_engine_cache;
  }
  return *this;
}

static void validate_variable_rename(std::string_view old_name,
                                     std::string_view new_name) {
  /// Variable names must satisfy both ChaiScript syntax and reserved-name
  /// rules.
  static const std::set<std::string> reserved_names = [] {
    CachedEngine engine;
    std::set<std::string> names;
    for (const auto& [name, value] : engine.engine.get_scripting_objects()) {
      names.insert(name);
    }
    return names;
  }();
  for (auto name : {old_name, new_name}) {
    detail::Variables variable;
    detail::store_variable(variable, std::string(name),
                           units::precise_measurement{});
    if (!chaiscript::Name_Validator::valid_object_name(name) ||
        reserved_names.contains(std::string(name))) {
      throw std::invalid_argument("invalid variable name: " +
                                  std::string(name));
    }
  }
}

std::string rename_variable_references(std::string_view source,
                                       std::string_view old_name,
                                       std::string_view new_name) {
  /// The standalone rename API validates one unqualified identifier pair.
  validate_variable_rename(old_name, new_name);
  return rename_references_with_ast(source, old_name, new_name);
}

void EvaluationContext::set_variables(
    std::vector<VariableDefinition> definitions) {
  set_variables_impl(std::move(definitions), nullptr, {});
}

std::size_t EvaluationContext::set_variables_reusing(
    std::vector<VariableDefinition> definitions,
    const EvaluationContext& previous, std::span<const unsigned char> changed) {
  return set_variables_impl(std::move(definitions), &previous, changed);
}

std::size_t EvaluationContext::set_variables_impl(
    std::vector<VariableDefinition> definitions,
    const EvaluationContext* previous_context,
    std::span<const unsigned char> changed) {
  /// Stage the replacement so invalid definitions cannot partially update the
  /// context.
  std::map<std::string, std::size_t> indices;
  NamespacePaths namespace_paths;
  std::set<std::string> declared_variables;
  collect_declared_paths(definitions, indices, namespace_paths,
                         declared_variables);

  auto parser = make_expression_parser();
  std::vector<chaiscript::AST_NodePtr> expressions;
  expressions.reserve(definitions.size());
  for (const auto& definition : definitions) {
    try {
      expressions.push_back(parser.parse(definition.expression, "expression"));
    } catch (const chaiscript::exception::eval_error& error) {
      throw VariableEvaluationError{definition.id, syntax_error(error).what()};
    } catch (const std::logic_error& error) {
      throw VariableEvaluationError{definition.id, error.what()};
    }
  }

  /// Parse each definition once, then use its AST to order dependency
  /// evaluation.
  std::vector<std::set<std::size_t>> dependents(definitions.size());
  std::vector<std::size_t> dependency_counts(definitions.size());
  std::vector<std::string> variable_ids;
  variable_ids.reserve(definitions.size());
  ExpressionDependencyGraph dependency_graph;
  for (const auto& definition : definitions) {
    dependency_graph.add_node(definition.id);
    variable_ids.push_back(definition.id);
  }
  for (std::size_t index = 0; index < definitions.size(); ++index) {
    std::set<std::size_t> dependencies;
    collect_references(*expressions[index], indices, dependencies);
    dependency_counts[index] = dependencies.size();
    ExpressionDependencyGraph::Names dependency_names;
    for (auto dependency : dependencies) {
      dependents[dependency].insert(index);
      dependency_names.insert(variable_ids[dependency]);
    }
    dependency_graph.set_dependencies(variable_ids[index],
                                      std::move(dependency_names));
  }
  std::set<std::size_t> ready;
  for (std::size_t index = 0; index < definitions.size(); ++index) {
    if (dependency_counts[index] == 0) {
      ready.insert(index);
    }
  }
  std::vector<std::size_t> order;
  order.reserve(definitions.size());
  while (!ready.empty()) {
    auto index = *ready.begin();
    ready.erase(ready.begin());
    order.push_back(index);
    for (auto dependent : dependents[index]) {
      if (--dependency_counts[dependent] == 0) {
        ready.insert(dependent);
      }
    }
  }
  if (order.size() != definitions.size()) {
    throw std::invalid_argument("cyclic variable dependency");
  }
  std::vector<unsigned char> affected(definitions.size(), 1);
  if (previous_context) {
    if (changed.size() != definitions.size() || !previous_context->m_impl) {
      throw std::invalid_argument("invalid incremental evaluation state");
    }
    affected.assign(changed.begin(), changed.end());
    for (auto index : order) {
      if (affected[index]) {
        for (auto dependent : dependents[index]) {
          affected[dependent] = 1;
        }
      }
    }
  }

  static const detail::Variables empty_variables;
  const auto& old_variables = m_impl ? m_impl->variables : empty_variables;
  auto replacement = std::make_shared<Impl>();
  replacement->dependency_graph = std::move(dependency_graph);
  for (const auto& [name, record] : old_variables) {
    if (record.id.empty() &&
        !std::holds_alternative<detail::NamespacePtr>(record.value)) {
      replacement->variables.emplace(name, record);
      declared_variables.insert(name);
    }
  }
  if (definitions.empty() && replacement->variables.empty()) {
    m_impl = std::move(replacement);
    return 0;
  }
  std::map<std::string, std::shared_ptr<detail::NamespaceValues>> namespaces;
  std::function<void(const std::string&)> ensure_namespace;
  ensure_namespace = [&](const std::string& path) {
    auto existing = namespaces.find(path);
    if (existing != namespaces.end()) {
      return;
    }
    auto separator = path.rfind('.');
    auto parent_path = separator == std::string::npos
                           ? std::string{}
                           : path.substr(0, separator);
    auto name =
        separator == std::string::npos ? path : path.substr(separator + 1);
    detail::Variables* members = &replacement->variables;
    if (!parent_path.empty()) {
      ensure_namespace(parent_path);
      members = &namespaces.at(parent_path)->members;
    }
    auto value = std::make_shared<detail::NamespaceValues>();
    detail::store_variable(*members, name, detail::NamespacePtr{value}, nullptr,
                           {}, {}, !parent_path.empty());
    namespaces.emplace(path, std::move(value));
  };
  for (const auto& definition : definitions) {
    std::size_t start = 0;
    while (start < definition.namespace_path.size()) {
      auto end = definition.namespace_path.find('.', start);
      auto path = definition.namespace_path.substr(
          0, end == std::string::npos ? definition.namespace_path.size() : end);
      ensure_namespace(path);
      if (end == std::string::npos) {
        break;
      }
      start = end + 1;
    }
  }

  /// Build namespaces and values in temporary storage; publish only after all
  /// checks pass.
  const auto evaluate_definitions = [&](chaiscript::ChaiScript& evaluator) {
    for (auto index : order) {
      const auto& definition = definitions[index];
      auto qualified_name =
          definition.namespace_path.empty()
              ? definition.name
              : definition.namespace_path + "." + definition.name;
      if (previous_context && !affected[index]) {
        const auto* cached = find_variable_record(
            previous_context->m_impl->variables, qualified_name);
        if (!cached || cached->id.empty()) {
          throw std::logic_error("missing incremental evaluation value");
        }
        detail::Variables* destination = &replacement->variables;
        if (!definition.namespace_path.empty()) {
          destination = &namespaces.at(definition.namespace_path)->members;
        }
        detail::store_variable(*destination, definition.name, cached->value,
                               nullptr, definition.id, definition.expression,
                               !definition.namespace_path.empty());
        continue;
      }
      try {
        validate_expression(*expressions[index], replacement->variables,
                            namespace_paths, declared_variables);
        detail::configure_globals(evaluator, replacement->variables);
        chaiscript::Boxed_Value boxed;
        try {
          boxed = evaluate_ast(evaluator, *expressions[index]);
        } catch (const chaiscript::exception::eval_error& error) {
          throw syntax_error(error);
        }
        auto value = unbox_variable_value(evaluator, boxed, qualified_name);
        const auto actual_type = detail::get_declared_type(value);
        if (definition.expected_type) {
          const auto expected_type =
              static_cast<detail::VariableType>(*definition.expected_type);
          if (expected_type != actual_type.type) {
            throw std::invalid_argument(
                "variable type does not match its persisted declaration: " +
                qualified_name);
          }
          if (expected_type == detail::VariableType::quantity) {
            if (!definition.expected_dimension ||
                definition.expected_dimension->base_units() !=
                    actual_type.dimension.base_units()) {
              throw std::invalid_argument(
                  "variable dimension does not match its persisted "
                  "declaration: " +
                  qualified_name);
            }
          } else if (definition.expected_dimension) {
            throw std::invalid_argument(
                "geometry variable cannot declare a scalar dimension: " +
                qualified_name);
          }
        } else if (definition.expected_dimension) {
          throw std::invalid_argument(
              "variable dimension requires a declared quantity type: " +
              qualified_name);
        }
        const auto* previous =
            find_variable_by_id(old_variables, definition.id);
        detail::Variables* destination = &replacement->variables;
        if (!definition.namespace_path.empty()) {
          destination = &namespaces.at(definition.namespace_path)->members;
        }
        detail::store_variable(*destination, definition.name, std::move(value),
                               previous, definition.id, definition.expression,
                               !definition.namespace_path.empty());
      } catch (const std::logic_error& error) {
        throw VariableEvaluationError{definition.id, error.what()};
      }
    }
  };
  if (previous_context) {
    // The shared interpreter is reset before every use, including after a
    // failed prior edit, and remains locked while staged globals are installed.
    std::lock_guard lock(m_engine_cache->mutex);
    if (!m_engine_cache->cache) {
      m_engine_cache->cache.emplace();
    }
    auto& cache = *m_engine_cache->cache;
    cache.engine.set_state(cache.initial_state);
    cache.engine.set_locals(cache.initial_locals);
    detail::configure_globals(cache.engine, replacement->variables);
    evaluate_definitions(cache.engine);
  } else {
    chaiscript::ChaiScript evaluator{{},
                                     {},
                                     {chaiscript::Options::No_Load_Modules,
                                      chaiscript::Options::No_External_Scripts},
                                     {chaiscript::Library_Options::No_IO}};
    detail::configure_engine(evaluator, replacement->variables);
    evaluate_definitions(evaluator);
  }
  m_impl = std::move(replacement);
  return static_cast<std::size_t>(
      std::count(affected.begin(), affected.end(), 0));
}

std::vector<VariableInfo> EvaluationContext::get_variables() const {
  /// Flatten the snapshot for consumers without exposing its storage layout.
  std::vector<VariableInfo> result;
  if (m_impl) {
    collect_variable_info(m_impl->variables, "", result);
  }
  return result;
}

bool EvaluationContext::has_geometry_variable(std::string_view path) const {
  return m_impl && find_variable_record(m_impl->variables, path);
}

std::vector<std::string> EvaluationContext::find_references(
    std::string_view variable_id) const {
  /// Reverse dependency edges identify definitions affected by a variable edit.
  const auto variables = get_variables();
  auto target = std::find_if(variables.begin(), variables.end(),
                             [&](const auto& variable) {
                               return variable.definition.id == variable_id;
                             });
  if (target == variables.end()) {
    throw std::invalid_argument("unknown variable id: " +
                                std::string(variable_id));
  }
  const auto dependent_ids =
      m_impl ? m_impl->dependency_graph.dependents_of(variable_id)
             : ExpressionDependencyGraph::Names{};
  std::vector<std::string> references;
  for (const auto& variable : variables) {
    if (variable.definition.id != variable_id &&
        dependent_ids.contains(variable.definition.id)) {
      references.push_back(variable.definition.id);
    }
  }
  return references;
}

ExpressionAnalysis EvaluationContext::analyze(std::string_view source) const {
  /// Report syntax/evaluation diagnostics alongside dependencies and inferred
  /// type.
  ExpressionAnalysis result;
  if (std::all_of(source.begin(), source.end(),
                  [](unsigned char ch) { return std::isspace(ch) != 0; })) {
    result.diagnostic =
        ExpressionDiagnostic{ExpressionDiagnostic::Kind::incomplete,
                             "expression is empty", source.size()};
    return result;
  }
  auto parser = make_expression_parser();
  chaiscript::AST_NodePtr parsed;
  try {
    parsed = parser.parse(std::string(source), "expression");
  } catch (const chaiscript::exception::eval_error& error) {
    const auto description =
        choreo::expression::describe_parse_error(source, error);
    const bool incomplete =
        description.offset == source.size() &&
        (description.message.find("Incomplete") != std::string::npos ||
         description.message.find("Missing") != std::string::npos ||
         description.message == "Unexpected value in parameter list" ||
         description.message == "Unexpected value in container");
    result.diagnostic =
        ExpressionDiagnostic{incomplete ? ExpressionDiagnostic::Kind::incomplete
                                        : ExpressionDiagnostic::Kind::syntax,
                             description.message, description.offset};
    return result;
  }
  const auto variables = get_variables();
  std::map<std::string, std::size_t> indices;
  for (std::size_t index = 0; index < variables.size(); ++index) {
    const auto& definition = variables[index].definition;
    const auto path = definition.namespace_path.empty()
                          ? definition.name
                          : definition.namespace_path + "." + definition.name;
    indices.emplace(path, index);
  }
  std::set<std::size_t> dependencies;
  collect_references(*parsed, indices, dependencies);
  for (auto index : dependencies) {
    result.dependencies.push_back(variables[index].definition.id);
  }
  try {
    static const detail::Variables empty_variables;
    result.value = evaluate_result<std::variant<bool, VariableValue>>(
        *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
    if (const auto* value = std::get_if<VariableValue>(&*result.value)) {
      result.type = static_cast<VariableType>(value->index());
      if (const auto* quantity =
              std::get_if<units::precise_measurement>(value)) {
        result.dimension = quantity->units();
      }
    }
  } catch (const LocatedExpressionError& error) {
    result.diagnostic = ExpressionDiagnostic{
        ExpressionDiagnostic::Kind::evaluation, error.what(),
        choreo::expression::detail::source_offset(source, error.start),
        choreo::expression::detail::source_offset(source, error.end)};
  } catch (const chaiscript::exception::bad_boxed_cast& error) {
    result.diagnostic = ExpressionDiagnostic{
        ExpressionDiagnostic::Kind::evaluation, error.what(), std::nullopt};
  } catch (const std::logic_error& error) {
    result.diagnostic = ExpressionDiagnostic{
        ExpressionDiagnostic::Kind::evaluation, error.what(), std::nullopt};
  }
  return result;
}

ExpressionMetadata EvaluationContext::get_expression_metadata() const {
  /// Use the validator's allowlist to describe the functions available to
  /// users.
  ExpressionMetadata metadata;
  metadata.variables = get_variables();
  for (const auto& [name, unit] : choreo::expression::unit_registry()) {
    metadata.units.push_back(name);
    metadata.unit_dimensions.emplace(name, unit);
  }
  std::lock_guard lock(m_engine_cache->mutex);
  if (!m_engine_cache->cache) {
    m_engine_cache->cache.emplace();
  }
  const auto& engine = m_engine_cache->cache->engine;
  const auto objects = engine.get_function_objects();
  for (const auto name : safe_functions()) {
    const auto found = objects.find(std::string(name));
    if (found == objects.end()) {
      continue;
    }
    const auto function =
        chaiscript::boxed_cast<chaiscript::Const_Proxy_Function>(found->second);
    auto overloads = function->get_contained_functions();
    if (overloads.empty()) {
      overloads.push_back(function);
    }
    for (const auto& overload : overloads) {
      FunctionSignature signature{
          std::string(name), "dynamic", {}, overload->get_arity() < 0};
      const auto& types = overload->get_param_types();
      if (!types.empty()) {
        signature.return_type = expression_type_name(engine, types.front());
        for (auto type = std::next(types.begin()); type != types.end();
             ++type) {
          signature.parameter_types.push_back(
              expression_type_name(engine, *type));
        }
      }
      signature.parameter_names =
          expression_parameter_names(signature.name, signature.parameter_types);
      if ((signature.name == "Rotation" || signature.name == "Translation") &&
          signature.parameter_types.size() == 1) {
        const auto& receiver = signature.parameter_types.front();
        signature.is_method =
            receiver == "Pose" || receiver == "Transform" ||
            (signature.name == "Rotation" &&
             (receiver == "Rectangle" || receiver == "Ellipse"));
      }
      metadata.functions.push_back(std::move(signature));
    }
  }
  return metadata;
}

std::string rename_qualified_variable_references(
    std::string_view source, std::string_view qualified_name,
    std::string_view new_name) {
  /// Qualified paths are validated separately before AST-based rewriting.
  validate_qualified_rename(qualified_name, new_name);
  return rename_references_with_ast(source, qualified_name, new_name);
}

void EvaluationContext::rename_variable(std::string_view variable_id,
                                        std::string new_name) {
  /// Rename the target and its dependents, then rebuild through set_variables()
  /// so names, dependencies, and evaluated values stay consistent.
  auto variables = get_variables();
  auto target = std::find_if(variables.begin(), variables.end(),
                             [&](const auto& variable) {
                               return variable.definition.id == variable_id;
                             });
  if (target == variables.end()) {
    throw std::invalid_argument("unknown variable id: " +
                                std::string(variable_id));
  }
  auto old_name =
      target->definition.namespace_path.empty()
          ? target->definition.name
          : target->definition.namespace_path + "." + target->definition.name;
  ExpressionDependencyGraph::Names dependent_ids;
  if (m_impl) {
    dependent_ids = m_impl->dependency_graph.dependents_of(variable_id);
  }
  detail::Variables validate_name;
  detail::store_variable(validate_name, new_name, units::precise_measurement{},
                         nullptr, {}, {},
                         !target->definition.namespace_path.empty());
  target->definition.name = std::move(new_name);
  for (auto& variable : variables) {
    if (variable.definition.id == variable_id ||
        !dependent_ids.contains(variable.definition.id)) {
      continue;
    }
    variable.definition.expression = rename_qualified_variable_references(
        variable.definition.expression, old_name, target->definition.name);
  }
  std::vector<VariableDefinition> definitions;
  definitions.reserve(variables.size());
  for (auto& variable : variables) {
    definitions.push_back(std::move(variable.definition));
  }
  set_variables(std::move(definitions));
}

EvaluationContext::Impl& EvaluationContext::mutable_impl() {
  /// Detach shared snapshots before direct mutations.
  if (!m_impl) {
    m_impl = std::make_shared<Impl>();
  } else if (m_impl.use_count() > 1) {
    m_impl = std::make_shared<Impl>(*m_impl);
  }
  return *m_impl;
}

EvaluationContext EvaluationContext::variable_document_base(
    std::span<const std::string> owned_roots) const {
  EvaluationContext result = *this;
  result.set_variables({});
  if (!owned_roots.empty()) {
    auto& variables = result.mutable_impl().variables;
    for (const auto& root : owned_roots) {
      variables.erase(root);
    }
  }
  return result;
}

/// Directly assigned values share the same storage path and copy-on-write
/// policy.
void EvaluationContext::set_variable(std::string name,
                                     units::precise_measurement value) {
  auto& variables = mutable_impl().variables;
  auto existing = variables.find(name);
  detail::store_variable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::set_variable(std::string name, Pose value) {
  auto& variables = mutable_impl().variables;
  auto existing = variables.find(name);
  detail::store_variable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::set_variable(std::string name, Translation value) {
  auto& variables = mutable_impl().variables;
  auto existing = variables.find(name);
  detail::store_variable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::set_variable(std::string name,
                                     wpi::math::Polygon2d value) {
  auto& variables = mutable_impl().variables;
  auto existing = variables.find(name);
  detail::store_variable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::set_variable(std::string name, Rotation value) {
  auto& variables = mutable_impl().variables;
  auto existing = variables.find(name);
  detail::store_variable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::set_variable(std::string name, Transform value) {
  auto& variables = mutable_impl().variables;
  auto existing = variables.find(name);
  detail::store_variable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::set_variable(std::string name, Rectangle value) {
  auto& variables = mutable_impl().variables;
  auto existing = variables.find(name);
  detail::store_variable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::set_variable(std::string name, Ellipse value) {
  auto& variables = mutable_impl().variables;
  auto existing = variables.find(name);
  detail::store_variable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

units::precise_measurement EvaluationContext::evaluate(
    std::string_view source,
    std::optional<units::precise_unit> expected_dimension) const {
  /// Typed entry points delegate to evaluate_result(); this overload
  /// additionally checks an optional caller-supplied dimension constraint.
  static const detail::Variables empty_variables;
  auto result = evaluate_result<units::precise_measurement>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
  if (expected_dimension &&
      result.units().base_units() != expected_dimension->base_units()) {
    throw std::invalid_argument("expression result has unexpected dimension");
  }
  return result;
}

bool EvaluationContext::evaluate_boolean(std::string_view source) const {
  static const detail::Variables empty_variables;
  return evaluate_result<bool>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
}

Pose EvaluationContext::evaluate_pose(std::string_view source) const {
  static const detail::Variables empty_variables;
  return evaluate_result<Pose>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
}

Translation EvaluationContext::evaluate_translation(
    std::string_view source) const {
  static const detail::Variables empty_variables;
  return evaluate_result<Translation>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
}

wpi::math::Polygon2d EvaluationContext::evaluate_polygon(
    std::string_view source) const {
  static const detail::Variables empty_variables;
  return evaluate_result<detail::Polygon>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
}

Rotation EvaluationContext::evaluate_rotation(std::string_view source) const {
  static const detail::Variables empty_variables;
  return evaluate_result<Rotation>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
}

Transform EvaluationContext::evaluate_transform(std::string_view source) const {
  static const detail::Variables empty_variables;
  return evaluate_result<Transform>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
}

Rectangle EvaluationContext::evaluate_rectangle(std::string_view source) const {
  static const detail::Variables empty_variables;
  return evaluate_result<Rectangle>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
}

Ellipse EvaluationContext::evaluate_ellipse(std::string_view source) const {
  static const detail::Variables empty_variables;
  return evaluate_result<Ellipse>(
      *m_engine_cache, m_impl ? m_impl->variables : empty_variables, source);
}

}  // namespace wpilib::expression
