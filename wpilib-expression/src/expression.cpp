// Copyright (c) Choreo contributors

#include "wpilib-expression/expression.hpp"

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
using detail::GetMemberPath;
using detail::Pose;
using detail::Rectangle;
using detail::Rotation;
using detail::Transform;
using detail::Translation;
using detail::Twist;

using ExpressionParser =
    chaiscript::parser::ChaiScript_Parser<chaiscript::eval::Noop_Tracer,
                                          chaiscript::optimizer::No_Optimizer,
                                          512, true, true>;

ExpressionParser MakeExpressionParser() {
  ExpressionParser parser;
  auto options = choreo::expression::QuantityParseOptions();
  parser.set_expression_units(std::move(options.isUnit));
  parser.set_expression_function_aliases(std::move(options.functionAliases));
  return parser;
}

struct CachedEngine {
  chaiscript::ChaiScript engine{{},
                                {},
                                {chaiscript::Options::No_Load_Modules,
                                 chaiscript::Options::No_External_Scripts},
                                {chaiscript::Library_Options::No_IO}};
  chaiscript::ChaiScript::State initialState;
  std::map<std::string, chaiscript::Boxed_Value> initialLocals;
  ExpressionParser parser = MakeExpressionParser();

  CachedEngine() {
    detail::ConfigureEngine(engine, {});
    initialState = engine.get_state();
    initialLocals = engine.get_locals();
  }
};

using NamespacePaths = std::set<std::string>;

struct ExpressionDependencyGraph {
  using Names = std::set<std::string>;

  void AddNode(std::string_view name) {
    m_dependencies.try_emplace(std::string(name));
    m_dependents.try_emplace(std::string(name));
  }

  void SetDependencies(std::string_view name, Names dependencies) {
    const std::string key{name};
    AddNode(key);
    auto& previous = m_dependencies[key];
    for (const auto& dependency : previous) {
      m_dependents[dependency].erase(key);
    }
    previous = std::move(dependencies);
    for (const auto& dependency : previous) {
      AddNode(dependency);
      m_dependents[dependency].insert(key);
    }
  }

  const Names& DependenciesOf(std::string_view name) const {
    auto found = m_dependencies.find(std::string(name));
    return found == m_dependencies.end() ? EmptyNames() : found->second;
  }

  const Names& DependentsOf(std::string_view name) const {
    auto found = m_dependents.find(std::string(name));
    return found == m_dependents.end() ? EmptyNames() : found->second;
  }

 private:
  static const Names& EmptyNames() {
    static const Names empty;
    return empty;
  }

  std::map<std::string, Names> m_dependencies;
  std::map<std::string, Names> m_dependents;
};

std::invalid_argument SyntaxError(
    const chaiscript::exception::eval_error& error) {
  constexpr std::string_view dispatchPrefix =
      "Error with function dispatch for function '";
  std::string reason = error.reason;
  if (reason.starts_with(dispatchPrefix)) {
    auto end = reason.find('\'', dispatchPrefix.size());
    if (end != std::string::npos) {
      reason =
          "invalid arguments for '" +
          reason.substr(dispatchPrefix.size(), end - dispatchPrefix.size()) +
          "'";
    }
  }
  return std::invalid_argument("Syntax error: " + reason);
}

chaiscript::Boxed_Value EvaluateAst(chaiscript::ChaiScript& engine,
                                    const chaiscript::AST_Node& expression) {
  try {
    return engine.eval(expression);
  } catch (const chaiscript::Boxed_Value& error) {
    throw SyntaxError(
        chaiscript::boxed_cast<const chaiscript::exception::eval_error&>(
            error));
  }
}

void CollectVariableReferences(
    const chaiscript::AST_Node& node,
    const std::map<std::string, std::size_t>& declarationIndices,
    std::set<std::size_t>& dependencies) {
  if (node.identifier == chaiscript::AST_Node_Type::Id) {
    if (auto found = declarationIndices.find(node.text);
        found != declarationIndices.end()) {
      dependencies.insert(found->second);
    }
  }
  for (const auto& child : node.get_children()) {
    CollectVariableReferences(child.get(), declarationIndices, dependencies);
  }
}

void CollectNamespacePaths(const detail::Variables& variables,
                           const std::string& prefix, NamespacePaths& paths) {
  // Record namespace roots and their members from the frozen context snapshot.
  for (const auto& [name, value] : variables) {
    auto path = prefix.empty() ? name : prefix + "." + name;
    if (!prefix.empty() ||
        std::holds_alternative<detail::NamespacePtr>(value.value)) {
      paths.insert(path);
    }
    if (const auto* nested = std::get_if<detail::NamespacePtr>(&value.value)) {
      CollectNamespacePaths((*nested)->members, path, paths);
    }
  }
}

const detail::VariableRecord* FindVariableById(
    const detail::Variables& variables, std::string_view id) {
  for (const auto& [_, record] : variables) {
    if (record.id == id && !id.empty()) {
      return &record;
    }
    if (const auto* nested = std::get_if<detail::NamespacePtr>(&record.value);
        nested != nullptr && *nested) {
      if (auto* found = FindVariableById((*nested)->members, id)) {
        return found;
      }
    }
  }
  return nullptr;
}

const detail::VariableRecord* FindVariableRecord(
    const detail::Variables& variables, std::string_view path) {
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

void CollectVariableInfo(const detail::Variables& variables,
                         const std::string& namespacePath,
                         std::vector<VariableInfo>& result) {
  for (const auto& [name, record] : variables) {
    if (const auto* nested = std::get_if<detail::NamespacePtr>(&record.value);
        nested != nullptr && *nested) {
      auto childPath =
          namespacePath.empty() ? name : namespacePath + "." + name;
      CollectVariableInfo((*nested)->members, childPath, result);
      continue;
    }
    if (record.id.empty()) {
      continue;
    }
    VariableInfo info;
    info.definition = {record.id, namespacePath, name, record.expression};
    info.type = static_cast<VariableType>(record.declaredType->type);
    info.definition.expectedType = info.type;
    if (record.declaredType->type == detail::VariableType::Quantity) {
      info.dimension = record.declaredType->dimension;
      info.definition.expectedDimension = info.dimension;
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

void CollectDeclaredPaths(const std::vector<VariableDefinition>& definitions,
                          std::map<std::string, std::size_t>& indices,
                          NamespacePaths& namespacePaths,
                          std::set<std::string>& declaredVariables) {
  std::set<std::string> namespacePrefixes;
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
    detail::StoreVariable(identifiers, definition.name,
                          units::precise_measurement{}, nullptr, {}, {},
                          !definition.namespacePath.empty());
    identifiers.clear();
    if (!definition.namespacePath.empty() &&
        definition.namespacePath.back() == '.') {
      throw std::invalid_argument("invalid namespace path");
    }
    std::string path;
    std::size_t start = 0;
    while (start < definition.namespacePath.size()) {
      auto end = definition.namespacePath.find('.', start);
      auto part = definition.namespacePath.substr(
          start, end == std::string::npos ? std::string::npos : end - start);
      if (part.empty()) {
        throw std::invalid_argument("invalid namespace path");
      }
      detail::StoreVariable(identifiers, part, units::precise_measurement{},
                            nullptr, {}, {}, start != 0);
      identifiers.clear();
      path = path.empty() ? part : path + "." + part;
      namespacePrefixes.insert(path);
      namespacePaths.insert(path);
      if (end == std::string::npos) {
        break;
      }
      start = end + 1;
    }
    auto qualifiedName = definition.namespacePath.empty()
                             ? definition.name
                             : definition.namespacePath + "." + definition.name;
    if (!indices.emplace(qualifiedName, index).second) {
      throw std::invalid_argument("duplicate variable name: " + qualifiedName);
    }
    namespacePaths.insert(qualifiedName);
    if (definition.namespacePath.empty()) {
      declaredVariables.insert(definition.name);
    }
  }
  for (const auto& [path, index] : indices) {
    if (namespacePrefixes.contains(path)) {
      throw std::invalid_argument("variable conflicts with namespace: " + path);
    }
  }
}

void CollectReferences(const chaiscript::AST_Node& node,
                       const std::map<std::string, std::size_t>& indices,
                       std::set<std::size_t>& dependencies,
                       bool callTarget = false) {
  using Type = chaiscript::AST_Node_Type;
  auto children = node.get_children();
  if (node.identifier == Type::Dot_Access && children.size() == 2) {
    std::string path;
    if (!callTarget && GetMemberPath(node, path)) {
      if (auto found = indices.find(path); found != indices.end()) {
        dependencies.insert(found->second);
      }
    }
    CollectReferences(children[0].get(), indices, dependencies);
    if (children[1].get().identifier != Type::Id) {
      CollectReferences(children[1].get(), indices, dependencies);
    }
    return;
  }
  if (node.identifier == Type::Id) {
    if (callTarget) {
      return;
    }
    if (auto found = indices.find(node.text); found != indices.end()) {
      dependencies.insert(found->second);
    }
    return;
  }
  const bool isCall = node.identifier == Type::Fun_Call ||
                      node.identifier == Type::Unused_Return_Fun_Call;
  for (std::size_t index = 0; index < children.size(); ++index) {
    CollectReferences(children[index].get(), indices, dependencies,
                      isCall && index == 0);
  }
}

std::size_t SourceOffset(std::string_view source,
                         const chaiscript::File_Position& position);

struct SourceEdit {
  std::size_t start;
  std::size_t length;
  std::string replacement;
  bool qualified;
};

void AddReferenceEdit(const chaiscript::AST_Node& node, std::string_view source,
                      std::string_view replacement, bool qualified,
                      std::vector<SourceEdit>& edits) {
  auto start = SourceOffset(source, node.start());
  if (source.substr(start, node.text.size()) != node.text) {
    throw std::invalid_argument(
        "AST source location does not match identifier");
  }
  edits.push_back(
      {start, node.text.size(), std::string(replacement), qualified});
}

void CollectReferenceEdits(const chaiscript::AST_Node& node,
                           std::string_view source, std::string_view target,
                           std::string_view replacement,
                           std::vector<SourceEdit>& edits,
                           bool callTarget = false) {
  using Type = chaiscript::AST_Node_Type;
  auto children = node.get_children();
  if (node.identifier == Type::Dot_Access && children.size() == 2) {
    std::string path;
    if (!callTarget && GetMemberPath(node, path) && path == target) {
      AddReferenceEdit(children[1].get(), source, replacement, true, edits);
    }
    CollectReferenceEdits(children[0].get(), source, target, replacement,
                          edits);
    if (children[1].get().identifier != Type::Id) {
      CollectReferenceEdits(children[1].get(), source, target, replacement,
                            edits);
    }
    return;
  }
  if (node.identifier == Type::Id) {
    if (!callTarget && node.text == target) {
      AddReferenceEdit(node, source, replacement, false, edits);
    }
    return;
  }

  const bool isCall = node.identifier == Type::Fun_Call ||
                      node.identifier == Type::Unused_Return_Fun_Call;
  for (std::size_t index = 0; index < children.size(); ++index) {
    CollectReferenceEdits(children[index].get(), source, target, replacement,
                          edits, isCall && index == 0);
  }
}

detail::VariableValue UnboxVariableValue(chaiscript::ChaiScript& engine,
                                         const chaiscript::Boxed_Value& value,
                                         std::string_view name) {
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
  if (type.bare_equal(chaiscript::user_type<Twist>())) {
    return chaiscript::boxed_cast<Twist>(value);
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

const std::set<std::string_view>& SafeFunctions() {
  static const std::set<std::string_view> safeFunctions{"quantity",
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
                                                        "maximum",
                                                        "min",
                                                        "minimum",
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
                                                        "Twist",
                                                        "Rectangle",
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
                                                        "Log",
                                                        "dx",
                                                        "dy",
                                                        "dtheta",
                                                        "Exp",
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
  return safeFunctions;
}

std::string ExpressionTypeName(const chaiscript::ChaiScript& engine,
                               const chaiscript::Type_Info& type) {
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

std::vector<std::string> ExpressionParameterNames(
    std::string_view name, const std::vector<std::string>& parameterTypes) {
  const auto matches = [&](std::initializer_list<std::string_view> expected) {
    return parameterTypes.size() == expected.size() &&
           std::equal(parameterTypes.begin(), parameterTypes.end(),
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
  } else if (name == "Twist" && matches({"Length", "Length", "Angle"})) {
    return {"dx", "dy", "dtheta"};
  } else if (name == "Rectangle") {
    if (matches({"Pose", "Length", "Length"})) {
      return {"center", "width", "height"};
    }
    if (matches({"Translation", "Translation"})) {
      return {"minCorner", "maxCorner"};
    }
    if (matches({"Length", "Length", "Length", "Length"})) {
      return {"x", "y", "width", "height"};
    }
    if (matches({"Length", "Length", "Angle", "Length", "Length"})) {
      return {"x", "y", "heading", "width", "height"};
    }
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

void ValidateExpression(const chaiscript::AST_Node& node,
                        const detail::Variables& variables,
                        const NamespacePaths& namespacePaths,
                        const std::set<std::string>& declaredVariables) {
  // Calls and operators are restricted to the library's read-only expression
  // surface.
  const auto& safeFunctions = SafeFunctions();
  static const std::set<std::string_view> safeOperators{
      "+", "-", "*", "/", "^", "==", "!=", "<", "<=", ">", ">=", "!"};
  using Type = chaiscript::AST_Node_Type;
  auto children = node.get_children();
  std::string path;
  // Resolve namespace member chains against declared paths; method calls are
  // checked below.
  if (node.identifier == Type::Dot_Access && GetMemberPath(node, path)) {
    auto separator = path.find('.');
    if (separator != std::string::npos &&
        namespacePaths.contains(path.substr(0, separator))) {
      if (!namespacePaths.contains(path)) {
        throw std::invalid_argument("unknown namespace member: " + path);
      }
      return;
    }
  }
  switch (node.identifier) {
    case Type::File:
      // Multiple top-level statements would permit scripts instead of one
      // expression.
      if (children.size() != 1) {
        throw std::invalid_argument("expected a single read-only expression");
      }
      break;
    case Type::Id:
      // Bare identifiers must be context values, units, allowed functions, or
      // booleans.
      if (!variables.contains(node.text) &&
          !declaredVariables.contains(node.text) &&
          !choreo::expression::UnitRegistry().contains(node.text) &&
          !choreo::expression::ConstantRegistry().contains(node.text) &&
          !safeFunctions.contains(node.text) && node.text != "true" &&
          node.text != "false") {
        throw std::invalid_argument("unknown expression identifier: " +
                                    node.text);
      }
      break;
    case Type::Fun_Call:
      // Reject indirect calls and built-ins such as eval, use, and namespace.
      if (children.empty() || children.front().get().identifier != Type::Id ||
          !safeFunctions.contains(children.front().get().text)) {
        throw std::invalid_argument(
            "function is not permitted in an expression");
      }
      break;
    case Type::Binary:
    case Type::Prefix:
      // Exclude mutation operators such as increment and compound assignment.
      if (!safeOperators.contains(node.text)) {
        throw std::invalid_argument(
            "operator is not permitted in an expression");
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
    case Type::Numeric_Fraction:
      // These expression nodes are allowed only after all of their children are
      // validated.
      break;
    default:
      // Reject assignments, declarations, control flow, lambdas, and other
      // script nodes.
      throw std::invalid_argument("only read-only expressions are permitted");
  }
  for (const auto& child : children) {
    ValidateExpression(child.get(), variables, namespacePaths,
                       declaredVariables);
  }
}

std::size_t SourceOffset(std::string_view source,
                         const chaiscript::File_Position& position) {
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

bool NeedsRenameSeparator(std::string_view source, const SourceEdit& edit) {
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

std::string ApplyReferenceEdits(std::string_view source,
                                std::vector<SourceEdit> edits) {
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
    if (NeedsRenameSeparator(source, edit)) {
      result += ' ';
    }
    result.append(edit.replacement);
    copied = edit.start + edit.length;
  }
  result.append(source.substr(copied));
  return result;
}

bool IsRenameIdentifier(std::string_view name) {
  if (name.empty() ||
      !(std::isalpha(static_cast<unsigned char>(name.front())) ||
        name.front() == '_')) {
    return false;
  }
  return std::all_of(name.begin() + 1, name.end(), [](unsigned char ch) {
    return std::isalnum(ch) || ch == '_';
  });
}

void ValidateQualifiedRename(std::string_view target,
                             std::string_view replacement) {
  if (!IsRenameIdentifier(replacement)) {
    throw std::invalid_argument("invalid variable name");
  }
  for (std::size_t start = 0;;) {
    const auto end = target.find('.', start);
    if (!IsRenameIdentifier(target.substr(
            start, end == std::string_view::npos ? end : end - start))) {
      throw std::invalid_argument("invalid qualified variable name");
    }
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1;
  }
}

std::string RenameReferencesWithAst(std::string_view source,
                                    std::string_view target,
                                    std::string_view replacement) {
  if (std::all_of(source.begin(), source.end(),
                  [](unsigned char ch) { return std::isspace(ch) != 0; })) {
    throw std::invalid_argument("expression is empty");
  }
  auto parser = MakeExpressionParser();
  chaiscript::AST_NodePtr parsed;
  try {
    parsed = parser.parse(std::string(source), "expression");
  } catch (const chaiscript::exception::eval_error& error) {
    throw SyntaxError(error);
  }
  std::vector<SourceEdit> edits;
  CollectReferenceEdits(*parsed, source, target, replacement, edits);
  return ApplyReferenceEdits(source, std::move(edits));
}

template <typename Result, typename Cache>
Result EvaluateResult(Cache& engineCache, const detail::Variables& variables,
                      std::string_view source) {
  std::lock_guard lock(engineCache.mutex);
  if (!engineCache.cache) {
    engineCache.cache.emplace();
  }
  auto& cache = *engineCache.cache;
  chaiscript::AST_NodePtr parsed;
  try {
    parsed = cache.parser.parse(std::string(source), "expression");
  } catch (const chaiscript::exception::eval_error& error) {
    throw SyntaxError(error);
  }
  NamespacePaths namespacePaths;
  CollectNamespacePaths(variables, "", namespacePaths);
  std::set<std::string> declaredVariables;
  for (const auto& [name, _] : variables) {
    declaredVariables.insert(name);
  }
  ValidateExpression(*parsed, variables, namespacePaths, declaredVariables);
  cache.engine.set_state(cache.initialState);
  cache.engine.set_locals(cache.initialLocals);
  detail::ConfigureGlobals(cache.engine, variables);
  auto result = [&]() -> Result {
    try {
      auto boxed = EvaluateAst(cache.engine, *parsed);
      if constexpr (std::is_same_v<Result, detail::Polygon>) {
        auto value = UnboxVariableValue(cache.engine, boxed, "expression");
        if (auto* polygon = std::get_if<detail::Polygon>(&value)) {
          return std::move(*polygon);
        }
        throw std::invalid_argument("expression result is not a polygon");
      } else if constexpr (std::is_same_v<Result,
                                          std::variant<bool, VariableValue>>) {
        if (boxed.get_type_info().bare_equal(chaiscript::user_type<bool>())) {
          return chaiscript::boxed_cast<bool>(boxed);
        }
        auto value = UnboxVariableValue(cache.engine, boxed, "expression");
        detail::ValidateGeometry(value);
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
      throw SyntaxError(error);
    }
  }();
  if constexpr (std::is_constructible_v<detail::VariableValue, Result> &&
                !std::is_same_v<Result, units::precise_measurement> &&
                !std::is_same_v<Result, bool>) {
    detail::VariableValue geometry{std::move(result)};
    detail::ValidateGeometry(geometry);
    return std::get<Result>(std::move(geometry));
  }
  return result;
}

}  // namespace

struct EvaluationContext::Impl {
  detail::Variables variables;
  ExpressionDependencyGraph dependencyGraph;
};

struct EvaluationContext::EngineCache {
  std::mutex mutex;
  std::optional<CachedEngine> cache;
};

EvaluationContext::EvaluationContext()
    : engineCache_(std::make_shared<EngineCache>()) {}

EvaluationContext::EvaluationContext(EvaluationContext&& other) noexcept
    : impl_(std::move(other.impl_)), engineCache_(other.engineCache_) {}

EvaluationContext& EvaluationContext::operator=(
    EvaluationContext&& other) noexcept {
  if (this != &other) {
    impl_ = std::move(other.impl_);
    engineCache_ = other.engineCache_;
  }
  return *this;
}

static void ValidateSetupRename(std::string_view oldName,
                                std::string_view newName) {
  static const std::set<std::string> reservedNames = [] {
    CachedEngine engine;
    std::set<std::string> names;
    for (const auto& [name, value] : engine.engine.get_scripting_objects()) {
      names.insert(name);
    }
    return names;
  }();
  for (auto name : {oldName, newName}) {
    detail::Variables variable;
    detail::StoreVariable(variable, std::string(name),
                          units::precise_measurement{});
    if (!chaiscript::Name_Validator::valid_object_name(name) ||
        reservedNames.contains(std::string(name))) {
      throw std::invalid_argument("invalid setup variable name: " +
                                  std::string(name));
    }
  }
}

std::string RenameVariableReferences(std::string_view source,
                                     std::string_view oldName,
                                     std::string_view newName) {
  ValidateSetupRename(oldName, newName);
  return RenameReferencesWithAst(source, oldName, newName);
}

std::vector<SetupVariable> RenameSetupVariable(
    std::span<const SetupVariable> variables, std::string_view id,
    std::string_view newName) {
  std::set<std::string> ids;
  std::set<std::string> names;
  const SetupVariable* target = nullptr;
  for (const auto& variable : variables) {
    if (variable.id.empty() || !ids.insert(variable.id).second) {
      throw SetupVariableError(variable.id,
                               "empty or duplicate setup variable ID");
    }
    if (!names.insert(variable.name).second) {
      throw SetupVariableError(variable.id, "duplicate setup variable name");
    }
    if (variable.id == id) {
      target = &variable;
    }
  }
  if (!target) {
    throw std::invalid_argument("unknown setup variable ID: " +
                                std::string(id));
  }
  if (target->name != newName && names.contains(std::string(newName))) {
    throw SetupVariableError(
        target->id, "duplicate setup variable name: " + std::string(newName));
  }
  try {
    ValidateSetupRename(target->name, newName);
  } catch (const std::invalid_argument& error) {
    throw SetupVariableError(target->id, error.what());
  }
  std::vector<SetupVariable> result(variables.begin(), variables.end());
  for (auto& variable : result) {
    variable.initializer =
        RenameVariableReferences(variable.initializer, target->name, newName);
    if (variable.id == id) {
      variable.name = newName;
    }
  }
  return result;
}

void EvaluationContext::SetSetupVariables(
    std::span<const SetupVariable> variables) {
  if (variables.empty()) {
    impl_ = std::make_shared<Impl>();
    return;
  }
  chaiscript::ChaiScript engine{{},
                                {},
                                {chaiscript::Options::No_Load_Modules,
                                 chaiscript::Options::No_External_Scripts},
                                {chaiscript::Library_Options::No_IO}};
  detail::ConfigureEngine(engine, {});
  const auto initialObjects = engine.get_scripting_objects();
  detail::Variables names;
  std::map<std::string, std::size_t> indices;
  std::set<std::string> ids;
  for (std::size_t index = 0; index < variables.size(); ++index) {
    const auto& variable = variables[index];
    try {
      if (variable.id.empty() || !ids.insert(variable.id).second) {
        throw std::invalid_argument("empty or duplicate setup variable ID");
      }
      if (indices.contains(variable.name) ||
          initialObjects.contains(variable.name)) {
        throw std::invalid_argument(
            "invalid or duplicate setup variable name: " + variable.name);
      }
      detail::StoreVariable(names, variable.name, units::precise_measurement{});
      indices.emplace(variable.name, index);
    } catch (const chaiscript::exception::eval_error& error) {
      throw SetupVariableError(variable.id, SyntaxError(error).what());
    } catch (const std::exception& error) {
      throw SetupVariableError(variable.id, error.what());
    }
  }

  std::set<std::string> declaredNames;
  for (const auto& [name, _] : names) {
    declaredNames.insert(name);
  }
  std::vector<std::vector<std::size_t>> dependencies(variables.size());
  auto parser = MakeExpressionParser();
  for (std::size_t index = 0; index < variables.size(); ++index) {
    const auto& variable = variables[index];
    try {
      auto parsed = parser.parse(variable.initializer, "expression");
      ValidateExpression(*parsed, names, {}, declaredNames);
      std::set<std::size_t> referencedVariables;
      CollectVariableReferences(*parsed, indices, referencedVariables);
      dependencies[index].assign(referencedVariables.begin(),
                                 referencedVariables.end());
    } catch (const chaiscript::exception::eval_error& error) {
      throw SetupVariableError(variable.id, SyntaxError(error).what());
    } catch (const std::exception& error) {
      throw SetupVariableError(variable.id, error.what());
    }
  }

  std::vector<int> state(variables.size());
  std::vector<std::size_t> order;
  std::function<void(std::size_t)> visit = [&](std::size_t index) {
    if (state[index] == 1) {
      throw SetupVariableError(variables[index].id, "dependency cycle");
    }
    if (state[index] == 2) {
      return;
    }
    state[index] = 1;
    for (auto dependency : dependencies[index]) {
      visit(dependency);
    }
    state[index] = 2;
    order.push_back(index);
  };
  for (std::size_t index = 0; index < variables.size(); ++index) {
    visit(index);
  }

  std::vector<SetupVariable> ordered;
  ordered.reserve(order.size());
  for (auto index : order) {
    ordered.push_back(variables[index]);
  }
  ExpressionDependencyGraph dependencyGraph;
  for (const auto& variable : variables) {
    dependencyGraph.AddNode(variable.id);
  }
  for (std::size_t index = 0; index < variables.size(); ++index) {
    ExpressionDependencyGraph::Names dependencyIds;
    for (auto dependency : dependencies[index]) {
      dependencyIds.insert(variables[dependency].id);
    }
    dependencyGraph.SetDependencies(variables[index].id,
                                    std::move(dependencyIds));
  }
  SetSetupVariablesImpl(ordered);
  impl_->dependencyGraph = std::move(dependencyGraph);
}

void EvaluationContext::SetSetupVariablesImpl(
    std::span<const SetupVariable> ordered) {
  chaiscript::ChaiScript engine{{},
                                {},
                                {chaiscript::Options::No_Load_Modules,
                                 chaiscript::Options::No_External_Scripts},
                                {chaiscript::Library_Options::No_IO}};
  detail::ConfigureEngine(engine, {});
  auto parser = MakeExpressionParser();
  auto replacement = std::make_shared<Impl>();
  static const detail::Variables emptyVariables;
  const auto& previousVariables = impl_ ? impl_->variables : emptyVariables;
  for (const auto& variable : ordered) {
    try {
      auto parsed = parser.parse(variable.initializer, "expression");
      auto boxed = EvaluateAst(engine, *parsed);
      auto value = UnboxVariableValue(engine, boxed, variable.name);
      const auto* existing =
          FindVariableRecord(previousVariables, variable.name);
      detail::StoreVariable(replacement->variables, variable.name,
                            std::move(value), existing, variable.id,
                            variable.initializer);
      engine.set_global(boxed, variable.name);
    } catch (const chaiscript::exception::eval_error& error) {
      throw SetupVariableError(variable.id, SyntaxError(error).what());
    } catch (const std::exception& error) {
      throw SetupVariableError(variable.id, error.what());
    }
  }
  impl_ = std::move(replacement);
}

void EvaluationContext::SetVariables(
    std::vector<VariableDefinition> definitions) {
  std::map<std::string, std::size_t> indices;
  NamespacePaths namespacePaths;
  std::set<std::string> declaredVariables;
  CollectDeclaredPaths(definitions, indices, namespacePaths, declaredVariables);

  auto parser = MakeExpressionParser();
  std::vector<chaiscript::AST_NodePtr> expressions;
  expressions.reserve(definitions.size());
  for (const auto& definition : definitions) {
    try {
      expressions.push_back(parser.parse(definition.expression, "expression"));
    } catch (const chaiscript::exception::eval_error& error) {
      throw VariableEvaluationError{definition.id, SyntaxError(error).what()};
    } catch (const std::logic_error& error) {
      throw VariableEvaluationError{definition.id, error.what()};
    }
  }

  std::vector<std::set<std::size_t>> dependents(definitions.size());
  std::vector<std::size_t> dependencyCounts(definitions.size());
  std::vector<std::string> variableIds;
  variableIds.reserve(definitions.size());
  ExpressionDependencyGraph dependencyGraph;
  for (const auto& definition : definitions) {
    dependencyGraph.AddNode(definition.id);
    variableIds.push_back(definition.id);
  }
  for (std::size_t index = 0; index < definitions.size(); ++index) {
    std::set<std::size_t> dependencies;
    CollectReferences(*expressions[index], indices, dependencies);
    dependencyCounts[index] = dependencies.size();
    ExpressionDependencyGraph::Names dependencyNames;
    for (auto dependency : dependencies) {
      dependents[dependency].insert(index);
      dependencyNames.insert(variableIds[dependency]);
    }
    dependencyGraph.SetDependencies(variableIds[index],
                                    std::move(dependencyNames));
  }
  std::set<std::size_t> ready;
  for (std::size_t index = 0; index < definitions.size(); ++index) {
    if (dependencyCounts[index] == 0) {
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
      if (--dependencyCounts[dependent] == 0) {
        ready.insert(dependent);
      }
    }
  }
  if (order.size() != definitions.size()) {
    throw std::invalid_argument("cyclic variable dependency");
  }

  static const detail::Variables emptyVariables;
  const auto& oldVariables = impl_ ? impl_->variables : emptyVariables;
  auto replacement = std::make_shared<Impl>();
  replacement->dependencyGraph = std::move(dependencyGraph);
  for (const auto& [name, record] : oldVariables) {
    if (record.id.empty() &&
        !std::holds_alternative<detail::NamespacePtr>(record.value)) {
      replacement->variables.emplace(name, record);
      declaredVariables.insert(name);
    }
  }
  std::map<std::string, std::shared_ptr<detail::NamespaceValues>> namespaces;
  std::function<void(const std::string&)> ensureNamespace;
  ensureNamespace = [&](const std::string& path) {
    auto existing = namespaces.find(path);
    if (existing != namespaces.end()) {
      return;
    }
    auto separator = path.rfind('.');
    auto parentPath = separator == std::string::npos
                          ? std::string{}
                          : path.substr(0, separator);
    auto name =
        separator == std::string::npos ? path : path.substr(separator + 1);
    detail::Variables* members = &replacement->variables;
    if (!parentPath.empty()) {
      ensureNamespace(parentPath);
      members = &namespaces.at(parentPath)->members;
    }
    auto value = std::make_shared<detail::NamespaceValues>();
    detail::StoreVariable(*members, name, detail::NamespacePtr{value}, nullptr,
                          {}, {}, !parentPath.empty());
    namespaces.emplace(path, std::move(value));
  };
  for (const auto& definition : definitions) {
    std::size_t start = 0;
    while (start < definition.namespacePath.size()) {
      auto end = definition.namespacePath.find('.', start);
      auto path = definition.namespacePath.substr(
          0, end == std::string::npos ? definition.namespacePath.size() : end);
      ensureNamespace(path);
      if (end == std::string::npos) {
        break;
      }
      start = end + 1;
    }
  }

  chaiscript::ChaiScript evaluator{{},
                                   {},
                                   {chaiscript::Options::No_Load_Modules,
                                    chaiscript::Options::No_External_Scripts},
                                   {chaiscript::Library_Options::No_IO}};
  detail::ConfigureEngine(evaluator, replacement->variables);
  for (auto index : order) {
    const auto& definition = definitions[index];
    try {
      auto qualifiedName =
          definition.namespacePath.empty()
              ? definition.name
              : definition.namespacePath + "." + definition.name;
      ValidateExpression(*expressions[index], replacement->variables,
                         namespacePaths, declaredVariables);
      detail::ConfigureGlobals(evaluator, replacement->variables);
      chaiscript::Boxed_Value boxed;
      try {
        boxed = EvaluateAst(evaluator, *expressions[index]);
      } catch (const chaiscript::exception::eval_error& error) {
        throw SyntaxError(error);
      }
      auto value = UnboxVariableValue(evaluator, boxed, qualifiedName);
      const auto actualType = detail::GetDeclaredType(value);
      if (definition.expectedType) {
        const auto expectedType =
            static_cast<detail::VariableType>(*definition.expectedType);
        if (expectedType != actualType.type) {
          throw std::invalid_argument(
              "variable type does not match its persisted declaration: " +
              qualifiedName);
        }
        if (expectedType == detail::VariableType::Quantity) {
          if (!definition.expectedDimension ||
              definition.expectedDimension->base_units() !=
                  actualType.dimension.base_units()) {
            throw std::invalid_argument(
                "variable dimension does not match its persisted "
                "declaration: " +
                qualifiedName);
          }
        } else if (definition.expectedDimension) {
          throw std::invalid_argument(
              "geometry variable cannot declare a scalar dimension: " +
              qualifiedName);
        }
      } else if (definition.expectedDimension) {
        throw std::invalid_argument(
            "variable dimension requires a declared quantity type: " +
            qualifiedName);
      }
      const auto* previous = FindVariableById(oldVariables, definition.id);
      detail::Variables* destination = &replacement->variables;
      if (!definition.namespacePath.empty()) {
        destination = &namespaces.at(definition.namespacePath)->members;
      }
      detail::StoreVariable(*destination, definition.name, std::move(value),
                            previous, definition.id, definition.expression,
                            !definition.namespacePath.empty());
    } catch (const std::logic_error& error) {
      throw VariableEvaluationError{definition.id, error.what()};
    }
  }
  impl_ = std::move(replacement);
}

std::vector<VariableInfo> EvaluationContext::GetVariables() const {
  std::vector<VariableInfo> result;
  if (impl_) {
    CollectVariableInfo(impl_->variables, "", result);
  }
  return result;
}

bool EvaluationContext::HasGeometryVariable(std::string_view path) const {
  return impl_ && FindVariableRecord(impl_->variables, path);
}

std::vector<std::string> EvaluationContext::FindReferences(
    std::string_view variableId) const {
  const auto variables = GetVariables();
  auto target = std::find_if(variables.begin(), variables.end(),
                             [&](const auto& variable) {
                               return variable.definition.id == variableId;
                             });
  if (target == variables.end()) {
    throw std::invalid_argument("unknown variable id: " +
                                std::string(variableId));
  }
  const auto dependentIds =
      impl_ ? impl_->dependencyGraph.DependentsOf(variableId)
            : ExpressionDependencyGraph::Names{};
  std::vector<std::string> references;
  for (const auto& variable : variables) {
    if (variable.definition.id != variableId &&
        dependentIds.contains(variable.definition.id)) {
      references.push_back(variable.definition.id);
    }
  }
  return references;
}

ExpressionAnalysis EvaluationContext::Analyze(std::string_view source) const {
  ExpressionAnalysis result;
  if (std::all_of(source.begin(), source.end(),
                  [](unsigned char ch) { return std::isspace(ch) != 0; })) {
    result.diagnostic =
        ExpressionDiagnostic{ExpressionDiagnostic::Kind::Incomplete,
                             "expression is empty", source.size()};
    return result;
  }
  auto parser = MakeExpressionParser();
  chaiscript::AST_NodePtr parsed;
  try {
    parsed = parser.parse(std::string(source), "expression");
  } catch (const chaiscript::exception::eval_error& error) {
    const auto description =
        choreo::expression::DescribeParseError(source, error);
    const bool incomplete =
        description.offset == source.size() &&
        (description.message.find("Incomplete") != std::string::npos ||
         description.message.find("Missing") != std::string::npos ||
         description.message == "Unexpected value in parameter list" ||
         description.message == "Unexpected value in container");
    result.diagnostic =
        ExpressionDiagnostic{incomplete ? ExpressionDiagnostic::Kind::Incomplete
                                        : ExpressionDiagnostic::Kind::Syntax,
                             description.message, description.offset};
    return result;
  }
  const auto variables = GetVariables();
  std::map<std::string, std::size_t> indices;
  for (std::size_t index = 0; index < variables.size(); ++index) {
    const auto& definition = variables[index].definition;
    const auto path = definition.namespacePath.empty()
                          ? definition.name
                          : definition.namespacePath + "." + definition.name;
    indices.emplace(path, index);
  }
  std::set<std::size_t> dependencies;
  CollectReferences(*parsed, indices, dependencies);
  for (auto index : dependencies) {
    result.dependencies.push_back(variables[index].definition.id);
  }
  try {
    static const detail::Variables emptyVariables;
    result.value = EvaluateResult<std::variant<bool, VariableValue>>(
        *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
    if (const auto* value = std::get_if<VariableValue>(&*result.value)) {
      result.type = static_cast<VariableType>(value->index());
      if (const auto* quantity =
              std::get_if<units::precise_measurement>(value)) {
        result.dimension = quantity->units();
      }
    }
  } catch (const chaiscript::exception::bad_boxed_cast& error) {
    result.diagnostic = ExpressionDiagnostic{
        ExpressionDiagnostic::Kind::Evaluation, error.what(), std::nullopt};
  } catch (const std::logic_error& error) {
    result.diagnostic = ExpressionDiagnostic{
        ExpressionDiagnostic::Kind::Evaluation, error.what(), std::nullopt};
  }
  return result;
}

ExpressionMetadata EvaluationContext::GetExpressionMetadata() const {
  ExpressionMetadata metadata;
  metadata.variables = GetVariables();
  for (const auto& [name, unit] : choreo::expression::UnitRegistry()) {
    metadata.units.push_back(name);
    metadata.unitDimensions.emplace(name, unit);
  }
  std::lock_guard lock(engineCache_->mutex);
  if (!engineCache_->cache) {
    engineCache_->cache.emplace();
  }
  const auto& engine = engineCache_->cache->engine;
  const auto objects = engine.get_function_objects();
  for (const auto name : SafeFunctions()) {
    const auto& aliases = choreo::expression::QuantityFunctionAliases();
    const auto alias = aliases.find(std::string(name));
    const auto found = objects.find(alias == aliases.end() ? std::string(name)
                                                           : alias->second);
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
        signature.returnType = ExpressionTypeName(engine, types.front());
        for (auto type = std::next(types.begin()); type != types.end();
             ++type) {
          signature.parameterTypes.push_back(ExpressionTypeName(engine, *type));
        }
      }
      signature.parameterNames =
          ExpressionParameterNames(signature.name, signature.parameterTypes);
      if ((signature.name == "Rotation" || signature.name == "Translation") &&
          signature.parameterTypes.size() == 1) {
        const auto& receiver = signature.parameterTypes.front();
        signature.isMethod =
            receiver == "Pose" || receiver == "Transform" ||
            (signature.name == "Rotation" &&
             (receiver == "Rectangle" || receiver == "Ellipse"));
      }
      metadata.functions.push_back(std::move(signature));
    }
  }
  return metadata;
}

std::string RenameQualifiedVariableReferences(std::string_view source,
                                              std::string_view qualifiedName,
                                              std::string_view newName) {
  ValidateQualifiedRename(qualifiedName, newName);
  return RenameReferencesWithAst(source, qualifiedName, newName);
}

void EvaluationContext::RenameVariable(std::string_view variableId,
                                       std::string newName) {
  auto variables = GetVariables();
  auto target = std::find_if(variables.begin(), variables.end(),
                             [&](const auto& variable) {
                               return variable.definition.id == variableId;
                             });
  if (target == variables.end()) {
    throw std::invalid_argument("unknown variable id: " +
                                std::string(variableId));
  }
  auto oldName =
      target->definition.namespacePath.empty()
          ? target->definition.name
          : target->definition.namespacePath + "." + target->definition.name;
  ExpressionDependencyGraph::Names dependentIds;
  if (impl_) {
    dependentIds = impl_->dependencyGraph.DependentsOf(variableId);
  }
  detail::Variables validateName;
  detail::StoreVariable(validateName, newName, units::precise_measurement{},
                        nullptr, {}, {},
                        !target->definition.namespacePath.empty());
  target->definition.name = std::move(newName);
  for (auto& variable : variables) {
    if (variable.definition.id == variableId ||
        !dependentIds.contains(variable.definition.id)) {
      continue;
    }
    variable.definition.expression = RenameQualifiedVariableReferences(
        variable.definition.expression, oldName, target->definition.name);
  }
  std::vector<VariableDefinition> definitions;
  definitions.reserve(variables.size());
  for (auto& variable : variables) {
    definitions.push_back(std::move(variable.definition));
  }
  SetVariables(std::move(definitions));
}

EvaluationContext::Impl& EvaluationContext::MutableImpl() {
  if (!impl_) {
    impl_ = std::make_shared<Impl>();
  } else if (impl_.use_count() > 1) {
    impl_ = std::make_shared<Impl>(*impl_);
  }
  return *impl_;
}

void EvaluationContext::SetVariable(std::string name,
                                    units::precise_measurement value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::SetVariable(std::string name, Pose value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::SetVariable(std::string name, Translation value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::SetVariable(std::string name,
                                    wpi::math::Polygon2d value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::SetVariable(std::string name, Rotation value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::SetVariable(std::string name, Transform value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::SetVariable(std::string name, Twist value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::SetVariable(std::string name, Rectangle value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

void EvaluationContext::SetVariable(std::string name, Ellipse value) {
  auto& variables = MutableImpl().variables;
  auto existing = variables.find(name);
  detail::StoreVariable(
      variables, std::move(name), std::move(value),
      existing == variables.end() ? nullptr : &existing->second);
}

units::precise_measurement EvaluationContext::Evaluate(
    std::string_view source,
    std::optional<units::precise_unit> expectedDimension) const {
  static const detail::Variables emptyVariables;
  auto result = EvaluateResult<units::precise_measurement>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
  if (expectedDimension &&
      result.units().base_units() != expectedDimension->base_units()) {
    throw std::invalid_argument("expression result has unexpected dimension");
  }
  return result;
}

bool EvaluationContext::EvaluateBoolean(std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<bool>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

Pose EvaluationContext::EvaluatePose(std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<Pose>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

Translation EvaluationContext::EvaluateTranslation(
    std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<Translation>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

wpi::math::Polygon2d EvaluationContext::EvaluatePolygon(
    std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<detail::Polygon>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

Rotation EvaluationContext::EvaluateRotation(std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<Rotation>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

Transform EvaluationContext::EvaluateTransform(std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<Transform>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

Twist EvaluationContext::EvaluateTwist(std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<Twist>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

Rectangle EvaluationContext::EvaluateRectangle(std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<Rectangle>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

Ellipse EvaluationContext::EvaluateEllipse(std::string_view source) const {
  static const detail::Variables emptyVariables;
  return EvaluateResult<Ellipse>(
      *engineCache_, impl_ ? impl_->variables : emptyVariables, source);
}

}  // namespace wpilib::expression
