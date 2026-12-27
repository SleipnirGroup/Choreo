// Copyright (c) Choreo contributors

#include "choreo/expression/evaluation/variable_document.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <chaiscript/language/chaiscript_document_parser.hpp>
#include <choreo/expression/quantity_bindings.hpp>
#include <units/units.hpp>

#include "expression_engine.hpp"

namespace wpilib::expression {
namespace {

using chaiscript::parser::document_detail::Token;
using chaiscript::parser::document_detail::tokenize;

std::string qualified_name(std::string_view namespace_path,
                           std::string_view name) {
  return namespace_path.empty()
             ? std::string{name}
             : std::string{namespace_path} + "." + std::string{name};
}

struct TypeInfo {
  std::optional<VariableType> expected_type;
  std::optional<units::precise_unit> dimension;
};

std::optional<TypeInfo> parse_type(std::string_view name) {
  using namespace units::precise;
  static const std::map<std::string_view, units::precise_unit> scalar_types{
      {"Number", one},           {"Length", m},        {"LinVel", m / s},
      {"LinAcc", m / (s * s)},   {"Angle", rad},       {"AngVel", rad / s},
      {"AngAcc", rad / (s * s)}, {"Time", s},          {"Mass", kg},
      {"Torque", N * m},         {"MoI", kg * m * m},  {"Current", A},
      {"KT", N * m / A},         {"KV", V / (rad / s)}};
  if (auto found = scalar_types.find(name); found != scalar_types.end()) {
    return TypeInfo{VariableType::quantity,
                    units::precise_unit{found->second.base_units()}};
  }
  static const std::map<std::string_view, VariableType> geometry_types{
      {"Pose", VariableType::pose},
      {"Translation", VariableType::translation},
      {"Polygon", VariableType::polygon},
      {"Rotation", VariableType::rotation},
      {"Transform", VariableType::transform},
      {"Rectangle", VariableType::rectangle},
      {"Ellipse", VariableType::ellipse}};
  if (auto found = geometry_types.find(name); found != geometry_types.end()) {
    return TypeInfo{found->second, std::nullopt};
  }
  return std::nullopt;
}

void validate_document_name(const std::string& name) {
  if (!chaiscript::Name_Validator::valid_object_name(name)) {
    throw std::invalid_argument("reserved expression identifier: " + name);
  }
  detail::Variables identifiers;
  detail::store_variable(identifiers, name, units::precise_measurement{});
}

class DocumentParser {
 public:
  explicit DocumentParser(std::string_view source)
      : m_ast{chaiscript::parser::Document_Parser{
            source, [](std::string_view name) {
              return choreo::expression::unit_registry().contains(
                  std::string{name});
            }}.parse()} {}

  std::vector<VariableDocumentDeclaration> parse() {
    for (const auto& entry : m_ast.namespaces) {
      m_namespaces.insert(entry.path);
      m_namespace_ranges.try_emplace(entry.path, entry.start, entry.end);
    }
    std::vector<VariableDocumentDeclaration> declarations;
    for (const auto& node : m_ast.declarations) {
      const auto id = "document@" + std::to_string(node.start);
      const auto full_name = qualified_name(node.namespace_path, node.name);
      const VariableDocumentSourceRange range{node.start, node.end};
      std::optional<VariableDocumentDiagnostic> diagnostic;
      if (!node.name.empty() && m_owners.contains(full_name)) {
        diagnostic = VariableDocumentDiagnostic{
            VariableDocumentDiagnostic::Kind::duplicate,
            "duplicate declaration; the first declaration owns '" + full_name +
                "'",
            range};
      } else {
        if (!node.name.empty())
          m_owners.emplace(full_name, declarations.size());
        std::optional<TypeInfo> type;
        if (node.quantity && node.error.empty()) {
          auto unit = units::unit_from_string(node.unit);
          if (!node.unit.empty() && units::is_valid(unit) &&
              !units::is_error(unit)) {
            type = TypeInfo{VariableType::quantity,
                            units::precise_unit{unit.base_units()}};
          }
        } else if (!node.type.empty()) {
          type = parse_type(node.type);
        } else if (node.error.empty()) {
          type = TypeInfo{};
        }
        if (!node.error.empty()) {
          const auto error_range =
              node.error_range
                  ? VariableDocumentSourceRange{node.error_range->first,
                                                node.error_range->second}
                  : range;
          diagnostic = VariableDocumentDiagnostic{
              node.expression_error
                  ? VariableDocumentDiagnostic::Kind::evaluation
                  : VariableDocumentDiagnostic::Kind::syntax,
              node.error, error_range};
        } else if (!type) {
          diagnostic = VariableDocumentDiagnostic{
              VariableDocumentDiagnostic::Kind::invalid_type,
              node.quantity ? "invalid Quantity unit expression"
                            : "unsupported declaration type: " + node.type,
              range};
        } else {
          m_types.emplace(id, std::move(*type));
        }
      }
      declarations.push_back({id, node.namespace_path, node.name, node.type,
                              node.expression, range, std::move(diagnostic)});
    }
    return declarations;
  }

  const std::map<std::string, std::size_t>& owners() const { return m_owners; }
  const std::set<std::string>& namespaces() const { return m_namespaces; }
  const std::map<std::string, VariableDocumentSourceRange>& namespace_ranges()
      const {
    return m_namespace_ranges;
  }
  const std::map<std::string, TypeInfo>& types() const { return m_types; }

 private:
  chaiscript::parser::Document_AST m_ast;
  std::map<std::string, std::size_t> m_owners;
  std::map<std::string, TypeInfo> m_types;
  std::set<std::string> m_namespaces;
  std::map<std::string, VariableDocumentSourceRange> m_namespace_ranges;
};

std::set<std::string> builtin_names(const EvaluationContext& context) {
  std::set<std::string> result;
  for (const auto& [name, _] : choreo::expression::unit_registry()) {
    result.insert(name);
  }
  for (const auto& [name, _] : choreo::expression::constant_registry()) {
    result.insert(name);
  }
  for (const auto& function : context.get_expression_metadata().functions) {
    result.insert(function.name);
  }
  result.insert({"true", "false"});
  return result;
}

std::set<std::size_t> find_document_dependencies(
    const VariableDocumentDeclaration& declaration,
    const std::map<std::string, std::size_t>& owners,
    const std::set<std::string>& builtins) {
  const auto tokens = tokenize(declaration.expression);
  std::set<std::size_t> dependencies;
  for (std::size_t index = 0; index < tokens.size(); ++index) {
    const auto& token = tokens[index];
    if (token.kind != Token::Kind::identifier) {
      continue;
    }
    if (index > 0 && tokens[index - 1].text == ".") {
      continue;
    }
    std::string explicit_path{token.text};
    auto end = index;
    while (end + 2 < tokens.size() && tokens[end + 1].text == "." &&
           tokens[end + 2].kind == Token::Kind::identifier) {
      explicit_path += '.';
      explicit_path += tokens[end + 2].text;
      end += 2;
    }
    if ((index + 1 < tokens.size() && tokens[index + 1].text == "(") ||
        builtins.contains(std::string{token.text})) {
      continue;
    }
    // A dotted path may end in geometry members or methods rather than a
    // variable; the longest declared prefix is its dependency.
    auto prefix = std::move(explicit_path);
    while (true) {
      if (auto found = owners.find(prefix); found != owners.end()) {
        dependencies.insert(found->second);
        break;
      }
      const auto separator = prefix.rfind('.');
      if (separator == std::string::npos) {
        break;
      }
      prefix.resize(separator);
    }
  }
  return dependencies;
}

void set_diagnostic(VariableDocumentDeclaration& declaration,
                    VariableDocumentDiagnostic::Kind kind,
                    std::string message) {
  declaration.diagnostic =
      VariableDocumentDiagnostic{kind, std::move(message), declaration.range};
}

}  // namespace

struct VariableDocumentEvaluator::Cache {
  VariableDocumentResult previous;
  std::vector<std::string> namespaces;
};

VariableDocumentEvaluator::VariableDocumentEvaluator(
    EvaluationContext base_context)
    : m_base_context(std::move(base_context)) {}

VariableDocumentResult VariableDocumentEvaluator::evaluate(
    std::string_view source) {
  if (!m_fixed_base_mode) {
    m_cache.reset();
  }
  m_fixed_base_mode = true;
  return evaluate_impl(source, m_base_context, true);
}

VariableDocumentResult VariableDocumentEvaluator::evaluate(
    std::string_view source, const EvaluationContext& current_base_context) {
  if (!m_cache ||
      m_cache->previous.context.m_impl != current_base_context.m_impl) {
    m_cache.reset();
  }
  m_fixed_base_mode = false;
  return evaluate_impl(source, current_base_context, true);
}

VariableDocumentResult VariableDocumentEvaluator::evaluate_impl(
    std::string_view source, const EvaluationContext& base_context,
    bool retain) {
  m_last_reused = 0;
  DocumentParser parser{source};
  VariableDocumentResult result;
  result.declarations = parser.parse();
  for (const auto& [path, range] : parser.namespace_ranges()) {
    result.namespaces.push_back({path, range});
  }
  std::vector<std::string> owned_roots;
  for (const auto& [path, _] : parser.owners()) {
    owned_roots.push_back(path.substr(0, path.find('.')));
  }
  for (const auto& path : parser.namespaces()) {
    owned_roots.push_back(path.substr(0, path.find('.')));
  }
  result.context = base_context.variable_document_base(owned_roots);
  auto builtins = builtin_names(base_context);
  for (const auto& declaration : result.declarations) {
    if (declaration.name.empty()) {
      continue;
    }
    try {
      validate_document_name(declaration.name);
    } catch (const std::logic_error&) {
      builtins.insert(declaration.name);
    }
  }
  auto owners = parser.owners();
  const auto& namespaces = parser.namespaces();
  std::map<std::string, std::size_t> invalid_namespaces;
  for (const auto& path : namespaces) {
    try {
      const auto separator = path.rfind('.');
      const auto name =
          separator == std::string::npos ? path : path.substr(separator + 1);
      validate_document_name(name);
      if (builtins.contains(name)) {
        throw std::invalid_argument("namespace collides with a built-in: " +
                                    name);
      }
    } catch (const std::logic_error& error) {
      invalid_namespaces.emplace(path, result.declarations.size());
      const auto range = parser.namespace_ranges().at(path);
      result.declarations.push_back(
          {"namespace@" + path,
           path,
           {},
           {},
           {},
           range,
           VariableDocumentDiagnostic{
               VariableDocumentDiagnostic::Kind::evaluation, error.what(),
               range}});
    }
  }

  std::vector<std::set<std::size_t>> dependencies(result.declarations.size());
  std::vector<std::optional<VariableDefinition>> definitions(
      result.declarations.size());
  for (std::size_t index = 0; index < result.declarations.size(); ++index) {
    auto& declaration = result.declarations[index];
    auto scope = declaration.namespace_path;
    while (!scope.empty()) {
      if (auto invalid = invalid_namespaces.find(scope);
          invalid != invalid_namespaces.end()) {
        dependencies[index].insert(invalid->second);
      }
      if (auto owner = owners.find(scope); owner != owners.end()) {
        dependencies[index].insert(owner->second);
      }
      const auto separator = scope.rfind('.');
      scope = separator == std::string::npos ? "" : scope.substr(0, separator);
    }
    if (declaration.diagnostic) {
      continue;
    }
    try {
      validate_document_name(declaration.name);
      if (builtins.contains(declaration.name)) {
        throw std::invalid_argument("declaration collides with a built-in: " +
                                    declaration.name);
      }
      std::size_t start = 0;
      while (start < declaration.namespace_path.size()) {
        const auto end = declaration.namespace_path.find('.', start);
        const auto part = declaration.namespace_path.substr(
            start, end == std::string::npos ? std::string::npos : end - start);
        validate_document_name(part);
        if (end == std::string::npos) {
          break;
        }
        start = end + 1;
      }
      const auto path =
          qualified_name(declaration.namespace_path, declaration.name);
      if (namespaces.contains(path)) {
        throw std::invalid_argument("variable conflicts with namespace: " +
                                    path);
      }
    } catch (const std::logic_error& error) {
      set_diagnostic(declaration, VariableDocumentDiagnostic::Kind::evaluation,
                     error.what());
      continue;
    }
    const auto type = parser.types().find(declaration.id);
    if (type == parser.types().end()) {
      set_diagnostic(declaration,
                     VariableDocumentDiagnostic::Kind::invalid_type,
                     "declaration has no supported type");
      continue;
    }
    auto references = find_document_dependencies(declaration, owners, builtins);
    dependencies[index].insert(references.begin(), references.end());
    const auto forward = references.lower_bound(index);
    if (forward != references.end()) {
      const auto& referenced = result.declarations[*forward];
      set_diagnostic(
          declaration, VariableDocumentDiagnostic::Kind::forward_reference,
          "declaration must appear before it is referenced: " +
              qualified_name(referenced.namespace_path, referenced.name));
      continue;
    }
    definitions[index] = VariableDefinition{declaration.id,
                                            declaration.namespace_path,
                                            declaration.name,
                                            declaration.expression,
                                            type->second.expected_type,
                                            type->second.dimension};
  }

  auto propagate_unavailable = [&] {
    bool changed = true;
    while (changed) {
      changed = false;
      for (std::size_t index = 0; index < result.declarations.size(); ++index) {
        auto& declaration = result.declarations[index];
        if (declaration.diagnostic) {
          continue;
        }
        for (const auto dependency : dependencies[index]) {
          if (dependency >= result.declarations.size() ||
              !result.declarations[dependency].diagnostic) {
            continue;
          }
          set_diagnostic(
              declaration,
              VariableDocumentDiagnostic::Kind::unavailable_dependency,
              "dependency '" +
                  qualified_name(result.declarations[dependency].namespace_path,
                                 result.declarations[dependency].name) +
                  "' is unavailable: " +
                  result.declarations[dependency].diagnostic->message);
          changed = true;
          break;
        }
      }
    }
  };
  propagate_unavailable();

  std::vector<std::string> current_namespaces(namespaces.begin(),
                                              namespaces.end());
  std::vector<unsigned char> changed(definitions.size());
  bool reuse =
      m_cache && m_cache->namespaces == current_namespaces &&
      m_cache->previous.declarations.size() == result.declarations.size() &&
      m_cache->previous.definitions.size() == definitions.size();
  std::map<std::string, const VariableInfo*> previous_definitions;
  if (reuse) {
    for (const auto& info : m_cache->previous.definitions) {
      previous_definitions.emplace(
          qualified_name(info.definition.namespace_path, info.definition.name),
          &info);
    }
    for (std::size_t index = 0; index < definitions.size(); ++index) {
      const auto& declaration = result.declarations[index];
      const auto& old = m_cache->previous.declarations[index];
      if (!definitions[index] || declaration.diagnostic || old.diagnostic ||
          declaration.namespace_path != old.namespace_path ||
          declaration.name != old.name ||
          declaration.type_name != old.type_name) {
        reuse = false;
        break;
      }
      const auto& definition = *definitions[index];
      const auto previous = previous_definitions.find(
          qualified_name(definition.namespace_path, definition.name));
      if (previous == previous_definitions.end() ||
          (!declaration.type_name.empty() &&
           (definition.expected_type !=
                previous->second->definition.expected_type ||
            definition.expected_dimension.has_value() !=
                previous->second->definition.expected_dimension.has_value() ||
            (definition.expected_dimension &&
             definition.expected_dimension->base_units() !=
                 previous->second->definition.expected_dimension
                     ->base_units())))) {
        reuse = false;
        break;
      }
      changed[index] = declaration.expression != old.expression;
    }
  }

  while (true) {
    std::vector<VariableDefinition> staged_definitions;
    std::map<std::string, std::size_t> source_indices;
    for (std::size_t index = 0; index < definitions.size(); ++index) {
      if (definitions[index] && !result.declarations[index].diagnostic) {
        source_indices.emplace(definitions[index]->id, index);
        staged_definitions.push_back(*definitions[index]);
      }
    }
    if (source_indices.empty()) {
      break;
    }
    EvaluationContext staged = result.context;
    try {
      if (reuse) {
        m_last_reused = staged.set_variables_reusing(
            std::move(staged_definitions), m_cache->previous.context, changed);
      } else {
        staged.set_variables(std::move(staged_definitions));
      }
      result.context = std::move(staged);
      break;
    } catch (const VariableEvaluationError& error) {
      if (reuse) {
        return evaluate_variable_document(source, base_context);
      }
      const auto failed = source_indices.find(error.id());
      if (failed == source_indices.end()) {
        for (const auto& [_, index] : source_indices) {
          set_diagnostic(result.declarations[index],
                         VariableDocumentDiagnostic::Kind::evaluation,
                         error.what());
        }
        break;
      }
      set_diagnostic(result.declarations[failed->second],
                     VariableDocumentDiagnostic::Kind::evaluation,
                     error.what());
      propagate_unavailable();
    } catch (const std::exception& error) {
      if (reuse) {
        throw;
      }
      for (const auto& [_, index] : source_indices) {
        set_diagnostic(
            result.declarations[index],
            VariableDocumentDiagnostic::Kind::evaluation,
            std::string{"could not evaluate declaration set: "} + error.what());
      }
      break;
    }
  }
  result.definitions = result.context.get_variables();
  if (retain &&
      std::none_of(result.declarations.begin(), result.declarations.end(),
                   [](const auto& declaration) {
                     return declaration.diagnostic.has_value();
                   })) {
    m_cache = std::make_shared<const Cache>(
        Cache{result, std::move(current_namespaces)});
  }
  return result;
}

VariableDocumentResult evaluate_variable_document(
    std::string_view source, const EvaluationContext& base_context) {
  return VariableDocumentEvaluator{base_context}.evaluate_impl(
      source, base_context, false);
}

}  // namespace wpilib::expression
