// Copyright (c) Choreo contributors

#include "choreo/expression/evaluation/variable_document.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include <choreo/expression/quantity_bindings.hpp>
#include <units/units.hpp>

#include "expression_engine.hpp"

namespace wpilib::expression {
namespace {

struct Token {
  enum class Kind { identifier, string, symbol, other };
  Kind kind;
  std::string_view text;
  std::size_t start;
  std::size_t end;
};

bool is_identifier_start(char value) {
  return std::isalpha(static_cast<unsigned char>(value)) != 0 || value == '_';
}

bool is_identifier_continue(char value) {
  return std::isalnum(static_cast<unsigned char>(value)) != 0 || value == '_';
}

std::vector<Token> tokenize(std::string_view source) {
  std::vector<Token> result;
  for (std::size_t index = 0; index < source.size();) {
    const auto start = index;
    const char value = source[index];
    if (std::isspace(static_cast<unsigned char>(value)) != 0) {
      ++index;
      continue;
    }
    if (value == '/' && index + 1 < source.size() && source[index + 1] == '/') {
      index = source.find('\n', index + 2);
      if (index == std::string_view::npos) {
        break;
      }
      continue;
    }
    if (value == '/' && index + 1 < source.size() && source[index + 1] == '*') {
      const auto end = source.find("*/", index + 2);
      if (end == std::string_view::npos) {
        result.push_back(
            {Token::Kind::other, source.substr(start), start, source.size()});
      }
      index = end == std::string_view::npos ? source.size() : end + 2;
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(value)) ||
        (value == '.' && index + 1 < source.size() &&
         std::isdigit(static_cast<unsigned char>(source[index + 1])))) {
      while (index < source.size() &&
             (std::isdigit(static_cast<unsigned char>(source[index])) ||
              source[index] == '.')) {
        ++index;
      }
      if (index < source.size() &&
          (source[index] == 'e' || source[index] == 'E')) {
        auto exponent = index + 1;
        if (exponent < source.size() &&
            (source[exponent] == '+' || source[exponent] == '-')) {
          ++exponent;
        }
        const auto digits = exponent;
        while (exponent < source.size() &&
               std::isdigit(static_cast<unsigned char>(source[exponent]))) {
          ++exponent;
        }
        if (exponent != digits) {
          index = exponent;
        }
      }
      result.push_back({Token::Kind::other, source.substr(start, index - start),
                        start, index});
      continue;
    }
    if (is_identifier_start(value)) {
      ++index;
      while (index < source.size() && is_identifier_continue(source[index])) {
        ++index;
      }
      result.push_back({Token::Kind::identifier,
                        source.substr(start, index - start), start, index});
      continue;
    }
    if (value == '"' || value == '\'') {
      const char quote = value;
      ++index;
      while (index < source.size()) {
        if (source[index] == '\\' && index + 1 < source.size()) {
          index += 2;
        } else if (source[index++] == quote) {
          break;
        }
      }
      result.push_back({Token::Kind::string,
                        source.substr(start, index - start), start, index});
      continue;
    }
    ++index;
    result.push_back({value == '.' || value == ';' || value == '{' ||
                              value == '}' || value == '<' || value == '>' ||
                              value == '=' || value == '(' || value == ')' ||
                              value == '[' || value == ']' || value == ',' ||
                              value == '+' || value == '-' || value == '*' ||
                              value == '/' || value == '^'
                          ? Token::Kind::symbol
                          : Token::Kind::other,
                      source.substr(start, 1), start, index});
  }
  return result;
}

std::string mask_comments(std::string_view source) {
  std::string result{source};
  bool in_string = false;
  bool in_character = false;
  bool escaped = false;
  for (std::size_t index = 0; index < result.size(); ++index) {
    if (in_string || in_character) {
      if (escaped) {
        escaped = false;
      } else if (result[index] == '\\') {
        escaped = true;
      } else if ((in_string && result[index] == '"') ||
                 (in_character && result[index] == '\'')) {
        in_string = false;
        in_character = false;
      }
      continue;
    }
    if (result[index] == '"') {
      in_string = true;
      continue;
    }
    if (result[index] == '\'') {
      in_character = true;
      continue;
    }
    if (result[index] == '/' && index + 1 < result.size() &&
        result[index + 1] == '/') {
      while (index < result.size() && result[index] != '\n') {
        result[index++] = ' ';
      }
      if (index == result.size()) {
        break;
      }
    } else if (result[index] == '/' && index + 1 < result.size() &&
               result[index + 1] == '*') {
      result[index++] = ' ';
      result[index++] = ' ';
      while (index < result.size()) {
        if (result[index] == '*' && index + 1 < result.size() &&
            result[index + 1] == '/') {
          result[index++] = ' ';
          result[index] = ' ';
          break;
        }
        if (result[index] != '\n') {
          result[index] = ' ';
        }
        ++index;
      }
    }
  }
  return result;
}

std::string trim(std::string value) {
  const auto first = std::find_if_not(value.begin(), value.end(), [](char ch) {
    return std::isspace(static_cast<unsigned char>(ch)) != 0;
  });
  const auto last = std::find_if_not(value.rbegin(), value.rend(), [](char ch) {
                      return std::isspace(static_cast<unsigned char>(ch)) != 0;
                    }).base();
  if (first >= last) {
    return {};
  }
  return {first, last};
}

std::string qualified_name(std::string_view namespace_path,
                           std::string_view name) {
  return namespace_path.empty()
             ? std::string{name}
             : std::string{namespace_path} + "." + std::string{name};
}

std::string namespace_path(const std::vector<std::string>& parts) {
  std::string result;
  for (const auto& part : parts) {
    if (!result.empty()) {
      result += '.';
    }
    result += part;
  }
  return result;
}

struct TypeInfo {
  std::string name;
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
    return TypeInfo{std::string{name}, VariableType::quantity,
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
    return TypeInfo{std::string{name}, found->second, std::nullopt};
  }
  return std::nullopt;
}

std::string remove_whitespace(std::string_view value) {
  std::string result;
  for (const auto ch : value) {
    if (std::isspace(static_cast<unsigned char>(ch)) == 0) {
      result += ch;
    }
  }
  return result;
}

void validate_document_name(const std::string& name, bool nested) {
  if (!chaiscript::Name_Validator::valid_object_name(name)) {
    throw std::invalid_argument("reserved expression identifier: " + name);
  }
  detail::Variables identifiers;
  detail::store_variable(identifiers, name, units::precise_measurement{},
                         nullptr, {}, {}, nested);
}

class DocumentParser {
 public:
  explicit DocumentParser(std::string_view source)
      : m_source{source}, m_tokens{tokenize(source)} {}

  std::vector<VariableDocumentDeclaration> parse() {
    parse_scope({}, false);
    return std::move(m_declarations);
  }

  const std::map<std::string, std::size_t>& owners() const { return m_owners; }
  const std::set<std::string>& namespaces() const { return m_namespaces; }
  const std::map<std::string, VariableDocumentSourceRange>& namespace_ranges()
      const {
    return m_namespace_ranges;
  }

 private:
  void add_error(std::string id, std::string path, std::string name,
                 std::string type, std::string expression, std::size_t start,
                 std::size_t end, VariableDocumentDiagnostic::Kind kind,
                 std::string message) {
    VariableDocumentDeclaration declaration{
        std::move(id),
        std::move(path),
        std::move(name),
        std::move(type),
        std::move(expression),
        {start, end},
        VariableDocumentDiagnostic{kind, std::move(message), {start, end}}};
    m_declarations.push_back(std::move(declaration));
  }

  void parse_scope(std::vector<std::string> scope, bool enclosed) {
    while (m_position < m_tokens.size()) {
      const auto& token = m_tokens[m_position];
      if (token.text == ";") {
        ++m_position;
        continue;
      }
      if (token.text == "}") {
        if (enclosed) {
          ++m_position;
          return;
        }
        add_error("document@" + std::to_string(token.start), {}, {}, {}, {},
                  token.start, token.end,
                  VariableDocumentDiagnostic::Kind::syntax,
                  "unmatched closing namespace brace");
        ++m_position;
        continue;
      }
      if (token.kind == Token::Kind::identifier && token.text == "namespace") {
        parse_namespace(scope);
        continue;
      }
      parse_declaration(scope);
    }
    if (enclosed) {
      const auto offset = m_source.size();
      add_error("document@" + std::to_string(offset), namespace_path(scope), {},
                {}, {}, offset, offset,
                VariableDocumentDiagnostic::Kind::syntax,
                "namespace is missing its closing brace");
    }
  }

  void parse_namespace(const std::vector<std::string>& scope) {
    const auto keyword = m_tokens[m_position++];
    if (m_position + 1 >= m_tokens.size() ||
        m_tokens[m_position].kind != Token::Kind::identifier ||
        m_tokens[m_position + 1].text != "{") {
      while (m_position < m_tokens.size() && m_tokens[m_position].text != ";" &&
             m_tokens[m_position].text != "}") {
        ++m_position;
      }
      const auto end =
          m_position < m_tokens.size() && m_tokens[m_position].text == ";"
              ? m_tokens[m_position++].end
              : keyword.end;
      add_error("document@" + std::to_string(keyword.start),
                namespace_path(scope), {}, {}, {}, keyword.start, end,
                VariableDocumentDiagnostic::Kind::syntax,
                "expected namespace name followed by '{'");
      return;
    }
    auto nested = scope;
    nested.emplace_back(m_tokens[m_position].text);
    const auto path = namespace_path(nested);
    m_namespaces.insert(path);
    auto [range, inserted] = m_namespace_ranges.emplace(
        path, VariableDocumentSourceRange{keyword.start,
                                          m_tokens[m_position + 1].end});
    m_position += 2;
    parse_scope(std::move(nested), true);
    if (inserted) {
      range->second.end = m_position < m_tokens.size()
                              ? m_tokens[m_position - 1].end
                              : m_source.size();
    }
  }

  void parse_declaration(const std::vector<std::string>& scope) {
    const auto first = m_position;
    auto terminator = m_position;
    while (terminator < m_tokens.size() && m_tokens[terminator].text != ";" &&
           m_tokens[terminator].text != "}") {
      ++terminator;
    }
    const bool semicolon =
        terminator < m_tokens.size() && m_tokens[terminator].text == ";";
    const auto start = m_tokens[first].start;
    const auto end = semicolon                      ? m_tokens[terminator].end
                     : terminator < m_tokens.size() ? m_tokens[terminator].start
                                                    : m_source.size();
    const auto path = namespace_path(scope);
    const auto id = "document@" + std::to_string(start);

    std::size_t name_index = first + 1;
    bool quantity_type = m_tokens[first].text == "Quantity";
    std::size_t type_end = first + 1;
    std::string type_name{m_tokens[first].text};
    std::string quantity_unit;
    bool valid_quantity_syntax = true;
    if (quantity_type) {
      if (type_end >= terminator || m_tokens[type_end].text != "<") {
        valid_quantity_syntax = false;
      } else {
        std::size_t closing = type_end + 1;
        int depth = 1;
        for (; closing < terminator && depth > 0; ++closing) {
          if (m_tokens[closing].text == "<") {
            ++depth;
          } else if (m_tokens[closing].text == ">") {
            --depth;
          }
        }
        if (depth != 0) {
          valid_quantity_syntax = false;
        } else {
          const auto close_index = closing - 1;
          quantity_unit = trim(mask_comments(m_source.substr(
              m_tokens[type_end].end,
              m_tokens[close_index].start - m_tokens[type_end].end)));
          type_name = "Quantity<" + remove_whitespace(quantity_unit) + ">";
          name_index = closing;
        }
      }
    }
    if (name_index < terminator &&
        m_tokens[name_index].kind == Token::Kind::identifier) {
      const std::string name{m_tokens[name_index].text};
      const auto full_name = qualified_name(path, name);
      const auto existing = m_owners.find(full_name);
      const auto own_index = m_declarations.size();
      if (existing != m_owners.end()) {
        add_error(id, path, name, type_name, {}, start, end,
                  VariableDocumentDiagnostic::Kind::duplicate,
                  "duplicate declaration; the first declaration owns '" +
                      full_name + "'");
      } else {
        m_owners.emplace(full_name, own_index);
        const auto expression_end =
            semicolon ? m_tokens[terminator].start : end;
        const auto expression_start = name_index + 1 < terminator
                                          ? m_tokens[name_index + 1].end
                                          : expression_end;
        const auto expression = trim(mask_comments(m_source.substr(
            expression_start, expression_end - expression_start)));
        std::optional<TypeInfo> type;
        if (quantity_type && valid_quantity_syntax && !quantity_unit.empty()) {
          try {
            auto unit = units::unit_from_string(quantity_unit);
            if (units::is_valid(unit) && !units::is_error(unit)) {
              type = TypeInfo{type_name, VariableType::quantity,
                              units::precise_unit{unit.base_units()}};
            }
          } catch (const std::exception&) {
          }
        } else if (!quantity_type) {
          type = parse_type(type_name);
        }
        if (!semicolon) {
          add_error(id, path, name, type_name, expression, start, end,
                    VariableDocumentDiagnostic::Kind::syntax,
                    "declaration must end with a semicolon");
        } else if (!type) {
          add_error(id, path, name, type_name, expression, start, end,
                    VariableDocumentDiagnostic::Kind::invalid_type,
                    quantity_type
                        ? "invalid Quantity unit expression"
                        : "unsupported declaration type: " + type_name);
        } else if (name_index + 1 >= terminator ||
                   m_tokens[name_index + 1].text != "=" || expression.empty()) {
          add_error(id, path, name, type_name, expression, start, end,
                    VariableDocumentDiagnostic::Kind::syntax,
                    "expected an initializer after '='");
        } else {
          m_declarations.push_back({id,
                                    path,
                                    name,
                                    type_name,
                                    expression,
                                    {start, end},
                                    std::nullopt});
          m_types.emplace(id, std::move(*type));
        }
      }
    } else {
      add_error(id, path, {}, type_name, {}, start, end,
                VariableDocumentDiagnostic::Kind::syntax,
                "expected a declaration name");
    }
    if (semicolon) {
      m_position = terminator + 1;
    } else if (terminator < m_tokens.size() &&
               m_tokens[terminator].text == "}") {
      m_position = terminator;
    } else {
      m_position = m_tokens.size();
    }
  }

 public:
  const std::map<std::string, TypeInfo>& types() const { return m_types; }

 private:
  std::string_view m_source;
  std::vector<Token> m_tokens;
  std::size_t m_position = 0;
  std::vector<VariableDocumentDeclaration> m_declarations;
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

std::string resolve_expression(const VariableDocumentDeclaration& declaration,
                               const std::map<std::string, std::size_t>& owners,
                               const std::set<std::string>& namespaces,
                               const std::set<std::string>& builtins,
                               std::set<std::size_t>& dependencies) {
  const auto tokens = tokenize(declaration.expression);
  std::vector<std::pair<Token, std::string>> replacements;
  std::vector<std::string> scopes;
  std::size_t start = 0;
  while (start < declaration.namespace_path.size()) {
    const auto end = declaration.namespace_path.find('.', start);
    scopes.push_back(declaration.namespace_path.substr(
        start, end == std::string::npos ? std::string::npos : end - start));
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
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
    // Resolve only the receiver/root, never geometry method names. Namespace
    // receivers use the same lexical lookup as ordinary variable receivers.
    std::string found_path;
    for (std::size_t remaining = scopes.size() + 1; remaining > 0;
         --remaining) {
      const auto prefix_count = remaining - 1;
      std::string candidate;
      for (std::size_t part = 0; part < prefix_count; ++part) {
        if (!candidate.empty()) {
          candidate += '.';
        }
        candidate += scopes[part];
      }
      if (!candidate.empty()) {
        candidate += '.';
      }
      candidate += token.text;
      if (owners.contains(candidate) || namespaces.contains(candidate)) {
        found_path = std::move(candidate);
        break;
      }
    }
    if (found_path.empty()) {
      continue;
    }
    auto prefix = found_path + explicit_path.substr(token.text.size());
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
    replacements.emplace_back(token, std::move(found_path));
  }
  std::string result{declaration.expression};
  for (auto replacement = replacements.rbegin();
       replacement != replacements.rend(); ++replacement) {
    result.replace(replacement->first.start, replacement->first.text.size(),
                   replacement->second);
  }
  return result;
}

void set_diagnostic(VariableDocumentDeclaration& declaration,
                    VariableDocumentDiagnostic::Kind kind,
                    std::string message) {
  declaration.diagnostic =
      VariableDocumentDiagnostic{kind, std::move(message), declaration.range};
}

}  // namespace

VariableDocumentResult evaluate_variable_document(
    std::string_view source, const EvaluationContext& base_context) {
  DocumentParser parser{source};
  VariableDocumentResult result;
  result.declarations = parser.parse();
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
      validate_document_name(declaration.name, false);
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
      validate_document_name(
          separator == std::string::npos ? path : path.substr(separator + 1),
          separator != std::string::npos);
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
    if (!declaration.diagnostic) {
      scope = declaration.namespace_path;
      while (!scope.empty()) {
        const auto separator = scope.rfind('.');
        const auto parent =
            separator == std::string::npos ? "" : scope.substr(0, separator);
        const auto ancestor = qualified_name(parent, declaration.name);
        if (owners.contains(ancestor)) {
          set_diagnostic(
              declaration, VariableDocumentDiagnostic::Kind::duplicate,
              "declaration shadows enclosing declaration: " + ancestor);
          break;
        }
        scope = parent;
      }
    }
    if (declaration.diagnostic) {
      continue;
    }
    try {
      validate_document_name(declaration.name,
                             !declaration.namespace_path.empty());
      std::size_t start = 0;
      while (start < declaration.namespace_path.size()) {
        const auto end = declaration.namespace_path.find('.', start);
        const auto part = declaration.namespace_path.substr(
            start, end == std::string::npos ? std::string::npos : end - start);
        validate_document_name(part, start != 0);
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
    const auto path =
        qualified_name(declaration.namespace_path, declaration.name);
    if (declaration.namespace_path.empty() && builtins.contains(path)) {
      set_diagnostic(declaration, VariableDocumentDiagnostic::Kind::evaluation,
                     "top-level declaration collides with a built-in: " + path);
      continue;
    }
    auto expression = resolve_expression(declaration, owners, namespaces,
                                         builtins, dependencies[index]);
    definitions[index] = VariableDefinition{declaration.id,
                                            declaration.namespace_path,
                                            declaration.name,
                                            std::move(expression),
                                            type->second.expected_type,
                                            type->second.dimension};
  }

  // Detect dependency cycles before the atomic evaluator is invoked so they
  // can be reported per declaration without discarding independent values.
  std::vector<int> discovery(result.declarations.size(), -1);
  std::vector<int> low(result.declarations.size());
  std::vector<bool> on_stack(result.declarations.size());
  std::vector<std::size_t> stack;
  int next_discovery = 0;
  std::function<void(std::size_t)> visit = [&](std::size_t node) {
    discovery[node] = low[node] = next_discovery++;
    stack.push_back(node);
    on_stack[node] = true;
    for (const auto dependency : dependencies[node]) {
      if (dependency >= result.declarations.size()) {
        continue;
      }
      if (discovery[dependency] == -1) {
        visit(dependency);
        low[node] = (std::min)(low[node], low[dependency]);
      } else if (on_stack[dependency]) {
        low[node] = (std::min)(low[node], discovery[dependency]);
      }
    }
    if (low[node] != discovery[node]) {
      return;
    }
    std::vector<std::size_t> component;
    while (!stack.empty()) {
      const auto member = stack.back();
      stack.pop_back();
      on_stack[member] = false;
      component.push_back(member);
      if (member == node) {
        break;
      }
    }
    const bool self_cycle =
        component.size() == 1 &&
        dependencies[component.front()].contains(component.front());
    if (component.size() > 1 || self_cycle) {
      for (const auto member : component) {
        set_diagnostic(result.declarations[member],
                       VariableDocumentDiagnostic::Kind::cyclic_dependency,
                       "declaration participates in a dependency cycle");
      }
    }
  };
  for (std::size_t index = 0; index < result.declarations.size(); ++index) {
    if (discovery[index] == -1) {
      visit(index);
    }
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
      staged.set_variables(std::move(staged_definitions));
      result.context = std::move(staged);
      break;
    } catch (const VariableEvaluationError& error) {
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
  return result;
}

}  // namespace wpilib::expression
