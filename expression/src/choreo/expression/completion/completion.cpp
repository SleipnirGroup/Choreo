// Copyright (c) Choreo contributors

#include "choreo/expression/completion/completion.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <choreo/expression/syntax.hpp>

namespace choreo::expression::completion {
namespace {

using Node = chaiscript::AST_Node;
using Kind = chaiscript::AST_Node_Type;
// A synthetic identifier marks the cursor in a temporary syntax tree.
constexpr std::string_view kCursor = "__choreo_completion_cursor";

// Identifier boundaries determine the complete token that an edit replaces;
// matching uses the portion of that token before the cursor.
bool Identifier(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) ||
         character == '_';
}

// Match the expression parser's numeric prefix before an adjacent identifier.
std::size_t NumericEnd(std::string_view source, std::size_t start) {
  auto end = start;
  const auto digit = [&](std::size_t position) {
    return position < source.size() &&
           std::isdigit(static_cast<unsigned char>(source[position]));
  };
  while (digit(end)) {
    ++end;
  }
  if (end < source.size() && source[end] == '.' && digit(end + 1)) {
    ++end;
    while (digit(end)) {
      ++end;
    }
  }
  if (end < source.size() && (source[end] == 'e' || source[end] == 'E')) {
    auto exponent = end + 1;
    if (exponent < source.size() &&
        (source[exponent] == '+' || source[exponent] == '-')) {
      ++exponent;
    }
    const auto digits = exponent;
    while (digit(exponent)) {
      ++exponent;
    }
    if (exponent != digits) {
      end = exponent;
    }
  }
  return end;
}

std::string Lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char character) {
                   return static_cast<char>(std::tolower(character));
                 });
  return text;
}

// The parser and source spans use UTF-8 bytes, while editor and LSP offsets
// count UTF-16 code units. Reject positions inside a surrogate pair.
std::size_t Utf16Length(std::string_view text) {
  std::size_t length = 0;
  for (const unsigned char character : text) {
    if ((character & 0xc0) != 0x80) {
      length += character >= 0xf0 ? 2 : 1;
    }
  }
  return length;
}

std::size_t ByteOffset(std::string_view text, std::size_t cursor) {
  std::size_t position = 0;
  for (std::size_t offset = 0; offset < text.size(); ++offset) {
    const auto character = static_cast<unsigned char>(text[offset]);
    if ((character & 0xc0) == 0x80) {
      continue;
    }
    if (position == cursor) {
      return offset;
    }
    position += character >= 0xf0 ? 2 : 1;
    if (position > cursor) {
      throw std::invalid_argument("cursor splits a UTF-16 surrogate pair");
    }
  }
  if (position != cursor) {
    throw std::invalid_argument("cursor is outside the expression");
  }
  return text.size();
}

// Resolve catalog aliases such as Length to their canonical type and
// dimension. Missing type or dimension information remains compatible: it
// should not eliminate a potentially valid completion.
void Normalize(Dimension& dimension) {
  std::erase_if(dimension, [](const auto& entry) { return entry.second == 0; });
}

std::optional<int> DimensionExponent(std::int64_t value) {
  if (value < std::numeric_limits<int>::min() ||
      value > std::numeric_limits<int>::max()) {
    return std::nullopt;
  }
  return static_cast<int>(value);
}

Type Canonical(Type type, const Catalog& catalog) {
  if (const auto found = catalog.types.find(type.name);
      found != catalog.types.end()) {
    type = found->second;
  }
  if (type.dimension) {
    Normalize(*type.dimension);
  }
  return type;
}

bool Accepts(std::string_view parameter, const std::optional<Type>& type,
             const Catalog& catalog) {
  if (!type || parameter == "dynamic") {
    return true;
  }
  const auto expected = Canonical({std::string(parameter), {}}, catalog);
  const auto actual = Canonical(*type, catalog);
  return expected.name == actual.name &&
         (!expected.dimension || !actual.dimension ||
          expected.dimension == actual.dimension);
}

std::string DimensionLabel(Dimension dimension) {
  Normalize(dimension);
  std::string label;
  for (const auto& [name, exponent] : dimension) {
    if (!label.empty()) {
      label += " ";
    }
    label += name;
    if (exponent != 1) {
      label += "^" + std::to_string(exponent);
    }
  }
  return label.empty() ? "dimensionless" : label;
}

// Recover qualified variable names from dot-access nodes before treating the
// same syntax as a method receiver.
bool MemberPath(const Node& node, std::string& path) {
  if (node.identifier == Kind::Id) {
    path = node.text;
    return true;
  }
  const auto children = node.get_children();
  if (node.identifier == Kind::Dot_Access && children.size() == 2 &&
      children[1].get().identifier == Kind::Id &&
      MemberPath(children[0].get(), path)) {
    path += "." + children[1].get().text;
    return true;
  }
  return false;
}

// Normalize free calls and dot calls to one representation. The receiver is
// implicit in editor-facing arguments but is the first catalog parameter.
struct Call {
  std::string name;
  const Node* receiver = nullptr;
  std::vector<const Node*> arguments;
};

std::optional<Call> ReadCall(const Node& node) {
  const auto children = node.get_children();
  if (node.identifier == Kind::Dot_Access && children.size() == 2) {
    if (auto call = ReadCall(children[1].get())) {
      call->receiver = &children[0].get();
      return call;
    }
    if (children[1].get().identifier == Kind::Id) {
      return Call{children[1].get().text, &children[0].get(), {}};
    }
  }
  if ((node.identifier == Kind::Fun_Call ||
       node.identifier == Kind::Unused_Return_Fun_Call) &&
      children.size() == 2 && children[0].get().identifier == Kind::Id &&
      children[1].get().identifier == Kind::Arg_List) {
    Call call{children[0].get().text};
    for (const auto& argument : children[1].get().get_children()) {
      call.arguments.push_back(&argument.get());
    }
    return call;
  }
  return std::nullopt;
}

// Locate the marker without relying on parser source spans after recovery.
// CursorPath records ancestors so the innermost member or call can be found.
bool ContainsCursor(const Node& node, std::string_view cursor) {
  if (node.identifier == Kind::Id && node.text == cursor) {
    return true;
  }
  for (const auto& child : node.get_children()) {
    if (ContainsCursor(child.get(), cursor)) {
      return true;
    }
  }
  return false;
}

bool CursorPath(const Node& node, std::vector<const Node*>& path,
                std::string_view cursor) {
  path.push_back(&node);
  if (node.identifier == Kind::Id && node.text == cursor) {
    return true;
  }
  for (const auto& child : node.get_children()) {
    if (CursorPath(child.get(), path, cursor)) {
      return true;
    }
  }
  path.pop_back();
  return false;
}

// Infer only from syntax and declared catalog types; never evaluate expressions
// or initializers. Ambiguous or incomplete inference returns unknown.
class Types {
 public:
  Types(const Catalog& catalog, std::string_view cursor)
      : m_catalog{catalog}, m_cursor{cursor} {}

  // Select by name and receiver first. Argument compatibility is applied by
  // the caller, since completion may be inside an unfinished argument.
  std::vector<const Function*> Overloads(const Call& call,
                                         unsigned depth = 0) const {
    if (depth > 64) {
      return {};
    }
    const auto receiver =
        call.receiver ? Infer(*call.receiver, depth + 1) : std::nullopt;
    std::vector<const Function*> functions;
    for (const auto& function : m_catalog.functions) {
      if (function.name != call.name) {
        continue;
      }
      if (call.receiver &&
          (!receiver || function.parameterTypes.empty() ||
           !Accepts(function.parameterTypes.front(), receiver, m_catalog))) {
        continue;
      }
      functions.push_back(&function);
    }
    return functions;
  }

  std::optional<Type> Infer(const Node& node, unsigned depth = 0) const {
    if (depth > 64 || ContainsCursor(node, m_cursor)) {
      return std::nullopt;
    }
    std::string path;
    if (MemberPath(node, path)) {
      if (const auto found = m_catalog.variables.find(path);
          found != m_catalog.variables.end()) {
        return Canonical(found->second, m_catalog);
      }
      if (const auto found = m_catalog.units.find(path);
          found != m_catalog.units.end()) {
        return Canonical(found->second, m_catalog);
      }
      if (path == "true" || path == "false") {
        return Type{"Boolean", {}};
      }
    }
    const auto children = node.get_children();
    if (const auto call = ReadCall(node)) {
      // A call has a known result only when its matching overloads agree.
      std::optional<Type> result;
      for (const auto* function : Overloads(*call, depth + 1)) {
        const auto offset = call->receiver ? 1u : 0u;
        if (!function->variadic && function->parameterTypes.size() !=
                                       call->arguments.size() + offset) {
          continue;
        }
        bool matches = true;
        for (std::size_t index = 0; index < call->arguments.size(); ++index) {
          if (!function->variadic &&
              !Accepts(function->parameterTypes[index + offset],
                       Infer(*call->arguments[index], depth + 1), m_catalog)) {
            matches = false;
          }
        }
        if (!matches || function->returnType == "dynamic") {
          continue;
        }
        const auto type = Canonical({function->returnType, {}}, m_catalog);
        if (result && *result != type) {
          return std::nullopt;
        }
        result = type;
      }
      return result;
    }
    if (node.identifier == Kind::Constant) {
      if (!node.text.empty() &&
          (node.text.front() == '"' || node.text.front() == '\'')) {
        return std::nullopt;
      }
      return Type{"Quantity", Dimension{}};
    }
    if ((node.identifier == Kind::Parenthesized ||
         node.identifier == Kind::Prefix || node.identifier == Kind::File) &&
        children.size() == 1) {
      if (node.identifier == Kind::Prefix && node.text == "!") {
        return Type{"Boolean", {}};
      }
      return Infer(children[0].get(), depth + 1);
    }
    if (node.identifier == Kind::Inline_Array) {
      return Type{"Vector", {}};
    }
    if (children.size() == 2 && (node.identifier == Kind::Binary ||
                                 node.identifier == Kind::Implicit_Multiply ||
                                 node.identifier == Kind::Numeric_Fraction ||
                                 node.identifier == Kind::Power)) {
      auto left = Infer(children[0].get(), depth + 1);
      const auto right = Infer(children[1].get(), depth + 1);
      if (!left || !right) {
        return std::nullopt;
      }
      if (node.text == "==" || node.text == "!=" || node.text == "<" ||
          node.text == ">" || node.text == "<=" || node.text == ">=") {
        return Type{"Boolean", {}};
      }
      if (left->name != "Quantity" || right->name != "Quantity") {
        return *left == *right ? left : std::nullopt;
      }
      if (!left->dimension || !right->dimension) {
        return Type{"Quantity", {}};
      }
      if (node.identifier == Kind::Power) {
        // Infer power dimensions only for bounded integer literals; other
        // exponents remain unknown without evaluating the expression.
        const auto& exponent = children[1].get();
        if (exponent.identifier != Kind::Constant) {
          return std::nullopt;
        }
        char* end = nullptr;
        const auto power = std::strtod(exponent.text.c_str(), &end);
        if (end != exponent.text.c_str() + exponent.text.size() ||
            !std::isfinite(power) || std::abs(power) > 16 ||
            std::floor(power) != power) {
          return std::nullopt;
        }
        for (auto& [name, value] : *left->dimension) {
          const auto exponent = DimensionExponent(
              static_cast<std::int64_t>(value) * static_cast<int>(power));
          if (!exponent) {
            return std::nullopt;
          }
          value = *exponent;
        }
      } else if (node.text == "*" || node.text == "/" ||
                 node.identifier == Kind::Implicit_Multiply ||
                 node.identifier == Kind::Numeric_Fraction) {
        const auto sign =
            node.text == "/" || node.identifier == Kind::Numeric_Fraction ? -1
                                                                          : 1;
        for (const auto& [name, value] : *right->dimension) {
          auto& current = (*left->dimension)[name];
          const auto exponent =
              DimensionExponent(static_cast<std::int64_t>(current) +
                                sign * static_cast<std::int64_t>(value));
          if (!exponent) {
            return std::nullopt;
          }
          current = *exponent;
        }
      } else if (*left != *right) {
        return std::nullopt;
      }
      Normalize(*left->dimension);
      return left;
    }
    return std::nullopt;
  }

 private:
  const Catalog& m_catalog;
  std::string_view m_cursor;
};

// Recognize a numeric literal in an implicit product as a unit context rather
// than an ordinary function-completion context.
bool NumericLiteral(const Node& node) {
  if (node.identifier == Kind::Constant) {
    return !node.text.empty() &&
           (std::isdigit(static_cast<unsigned char>(node.text.front())) ||
            node.text.front() == '.');
  }
  const auto children = node.get_children();
  return children.size() == 1 &&
         (node.identifier == Kind::Parenthesized ||
          (node.identifier == Kind::Prefix &&
           (node.text == "+" || node.text == "-"))) &&
         NumericLiteral(children.front().get());
}

struct Balance {
  std::string closers;
  bool literal = false;
};

// Scan only enough lexical state to suppress suggestions in strings
// and to close unfinished parentheses or brackets for a recovery parse.
Balance BalanceSource(std::string_view source) {
  std::string stack;
  char quote = 0;
  bool escaped = false;
  for (const auto character : source) {
    if (quote) {
      if (escaped) {
        escaped = false;
      } else if (character == '\\') {
        escaped = true;
      } else if (character == quote) {
        quote = 0;
      }
    } else if (character == '"' || character == '\'') {
      quote = character;
    } else if (character == '(' || character == '[') {
      stack += character == '(' ? ')' : ']';
    } else if ((character == ')' || character == ']') && !stack.empty() &&
               stack.back() == character) {
      stack.pop_back();
    }
  }
  std::reverse(stack.begin(), stack.end());
  return {stack, quote != 0};
}

// Let the parser distinguish unit names and callable names that collide with
// units using the host's catalog rather than a hard-coded unit list.
ParseOptions ParserOptions(const Catalog& catalog) {
  ParseOptions options{[&catalog](std::string_view name) {
                         return catalog.units.contains(std::string(name));
                       },
                       {}};
  for (const auto& function : catalog.functions) {
    if (catalog.units.contains(function.name)) {
      options.functionAliases.emplace(function.name, function.name);
    }
  }
  return options;
}

// Hide numeric overloads when the same parameter list has Quantity in their
// place. Keep numeric-only overloads visible.
std::vector<const Function*> Readable(
    const std::vector<const Function*>& functions) {
  const std::set<std::string> numeric{"float", "double", "long_double"};
  auto result = functions;
  std::erase_if(result, [&](const auto* function) {
    return std::any_of(
        functions.begin(), functions.end(), [&](const auto* other) {
          if (function->parameterTypes.size() != other->parameterTypes.size()) {
            return false;
          }
          bool replaced = false;
          for (std::size_t index = 0; index < function->parameterTypes.size();
               ++index) {
            if (other->parameterTypes[index] == "Quantity" &&
                numeric.contains(function->parameterTypes[index])) {
              replaced = true;
            } else if (other->parameterTypes[index] !=
                       function->parameterTypes[index]) {
              return false;
            }
          }
          return replaced;
        });
  });
  return result;
}

std::string SignatureLabel(const Function& function, std::size_t offset) {
  std::string label = function.name + "(";
  for (std::size_t index = offset; index < function.parameterTypes.size();
       ++index) {
    if (index != offset) {
      label += ", ";
    }
    if (function.parameterNames.size() == function.parameterTypes.size()) {
      label += function.parameterNames[index] + ": ";
    }
    label += function.parameterTypes[index];
  }
  if (function.variadic) {
    label += function.parameterTypes.size() > offset ? ", ..." : "...";
  }
  return label + ") -> " + function.returnType;
}

std::vector<std::string_view> PreferredCallParameters(std::string_view name) {
  if (name == "Pose" || name == "Transform") {
    return {"x", "y", "heading"};
  }
  if (name == "Translation") {
    return {"x", "y"};
  }
  if (name == "Rotation") {
    return {"angle"};
  }
  if (name == "Twist") {
    return {"dx", "dy", "dtheta"};
  }
  if (name == "Rectangle") {
    return {"x", "y", "width", "height"};
  }
  if (name == "Ellipse") {
    return {"x", "y", "xSemiAxis", "ySemiAxis"};
  }
  if (name == "Inscribed" || name == "Circumscribed") {
    return {"x", "y", "heading", "radius", "vertexCount"};
  }
  return {};
}

std::string DefaultArgument(std::string_view name, std::string_view type) {
  if (name == "vertexCount") {
    return "6";
  }
  if (name == "cos") {
    return "1";
  }
  if (name == "sin") {
    return "0";
  }
  if (type == "Length") {
    if (name == "width" || name == "height" || name == "radius" ||
        name == "xSemiAxis" || name == "ySemiAxis") {
      return "1 m";
    }
    return "0 m";
  }
  if (type == "Angle") {
    return "0 rad";
  }
  if (type == "Rotation") {
    return "Rotation(0 rad)";
  }
  if (type == "Translation") {
    if (name == "maxCorner") {
      return "Translation(1 m, 1 m)";
    }
    return "Translation(0 m, 0 m)";
  }
  if (type == "Pose") {
    return "Pose()";
  }
  if (type == "Quantity") {
    return "0";
  }
  if (name == "radius") {
    return "1";
  }
  return "0";
}

std::string EscapeSnippetText(std::string_view text) {
  std::string escaped;
  for (const char character : text) {
    if (character == '\\' || character == '$' || character == '}') {
      escaped.push_back('\\');
    }
    escaped.push_back(character);
  }
  return escaped;
}

struct ConstructorCompletion {
  std::string text;
  std::string snippet;
  std::size_t cursor;
  std::string label;
  std::string signature;
};

std::string ConstructorOptionLabel(const Function& function,
                                   bool includeTypes = false) {
  std::string label = function.name + "(";
  for (std::size_t index = 0; index < function.parameterTypes.size(); ++index) {
    if (index != 0) {
      label += ", ";
    }
    if (function.parameterNames.size() == function.parameterTypes.size()) {
      label += function.parameterNames[index];
      if (includeTypes) {
        label += ": " + function.parameterTypes[index];
      }
    } else {
      label += function.parameterTypes[index];
    }
  }
  return label + ")";
}

int PoseConstructorRank(const std::vector<std::string>& parameterTypes) {
  const auto matches = [&](std::initializer_list<std::string_view> expected) {
    return parameterTypes.size() == expected.size() &&
           std::equal(parameterTypes.begin(), parameterTypes.end(),
                      expected.begin(),
                      [](const std::string& actual, std::string_view wanted) {
                        return actual == wanted;
                      });
  };
  if (matches({"Length", "Length", "Angle"})) {
    return 0;
  }
  if (matches({"Length", "Length", "Rotation"})) {
    return 1;
  }
  if (matches({"Translation", "Rotation"})) {
    return 2;
  }
  if (matches({"Translation", "Angle"})) {
    return 3;
  }
  if (matches({"Length", "Length"})) {
    return 4;
  }
  if (matches({"Angle"})) {
    return 5;
  }
  if (matches({"Rotation"})) {
    return 6;
  }
  if (matches({"Translation"})) {
    return 7;
  }
  if (parameterTypes.empty()) {
    return 8;
  }
  return 9;
}

std::vector<ConstructorCompletion> MakeConstructorCompletions(
    std::string_view name, const std::vector<const Function*>& functions) {
  const auto preferred = PreferredCallParameters(name);
  if (preferred.empty()) {
    return {};
  }
  std::vector<const Function*> overloads;
  std::set<std::vector<std::string>> seen;
  auto readable = Readable(functions);
  // Prefer published parameter names when duplicate signatures lack metadata.
  std::stable_sort(
      readable.begin(), readable.end(),
      [](const auto* left, const auto* right) {
        return (left->parameterNames.size() == left->parameterTypes.size()) >
               (right->parameterNames.size() == right->parameterTypes.size());
      });
  for (const auto* function : readable) {
    const bool polygonFactory =
        (name == "Inscribed" || name == "Circumscribed") &&
        function->returnType == "Polygon";
    if (function->isMethod ||
        (function->returnType != name && !polygonFactory) ||
        function->variadic || !seen.insert(function->parameterTypes).second) {
      continue;
    }
    overloads.push_back(function);
  }
  const auto rank = [&](const Function& function) {
    if (name == "Pose" || name == "Transform") {
      return PoseConstructorRank(function.parameterTypes);
    }
    if (function.parameterNames.size() == preferred.size() &&
        std::equal(function.parameterNames.begin(),
                   function.parameterNames.end(), preferred.begin())) {
      return 0;
    }
    return function.parameterTypes.empty() ? 2 : 1;
  };
  std::stable_sort(overloads.begin(), overloads.end(),
                   [&](const auto* left, const auto* right) {
                     return rank(*left) < rank(*right);
                   });

  std::map<std::string, std::size_t> labelCounts;
  for (const auto* function : overloads) {
    ++labelCounts[ConstructorOptionLabel(*function)];
  }
  std::vector<ConstructorCompletion> completions;
  for (const auto* function : overloads) {
    std::string arguments;
    std::string snippetArguments;
    std::size_t cursor = Utf16Length(name) + 2;
    for (std::size_t index = 0; index < function->parameterTypes.size();
         ++index) {
      const auto parameterName =
          function->parameterNames.size() == function->parameterTypes.size()
              ? std::string_view(function->parameterNames[index])
              : std::string_view{};
      const auto value =
          DefaultArgument(parameterName, function->parameterTypes[index]);
      if (index != 0) {
        arguments += ", ";
        snippetArguments += ", ";
      } else {
        cursor = Utf16Length(name) + 1 + Utf16Length(value);
      }
      arguments += value;
      snippetArguments += "${" + std::to_string(index + 1) + ":" +
                          EscapeSnippetText(value) + "}";
    }
    const auto label = ConstructorOptionLabel(*function);
    completions.push_back(
        {std::string(name) + "(" + arguments + ")",
         std::string(name) + "(" + snippetArguments + ")$0", cursor,
         ConstructorOptionLabel(*function, labelCounts[label] > 1),
         SignatureLabel(*function, 0)});
  }
  return completions;
}

// Narrow overloads from left to right and report the first known incompatible
// argument. Unknown inferred types are deliberately not diagnosed.
void ArgumentDiagnostic(const Node& node, const Types& types,
                        const Catalog& catalog,
                        std::optional<std::string>& diagnostic) {
  if (diagnostic) {
    return;
  }
  const auto call = ReadCall(node);
  if (call) {
    auto candidates = types.Overloads(*call);
    const auto offset = call->receiver ? 1u : 0u;
    std::erase_if(candidates, [&](const auto* function) {
      return !function->variadic &&
             function->parameterTypes.size() != call->arguments.size() + offset;
    });
    for (std::size_t index = 0;
         index < call->arguments.size() && !candidates.empty(); ++index) {
      const auto type = types.Infer(*call->arguments[index]);
      auto remaining = candidates;
      std::erase_if(remaining, [&](const auto* function) {
        return !function->variadic &&
               !Accepts(function->parameterTypes[index + offset], type,
                        catalog);
      });
      if (remaining.empty() && type) {
        std::set<std::string> expected;
        for (const auto* function : candidates) {
          expected.insert(function->parameterTypes[index + offset]);
        }
        std::string label;
        for (const auto& parameter : expected) {
          label += (label.empty() ? "" : " or ") + parameter;
        }
        diagnostic =
            call->name + " argument " + std::to_string(index + 1) +
            ": expected " + label + ", but this expression produces " +
            (type->dimension ? DimensionLabel(*type->dimension) : type->name) +
            ".";
        return;
      }
      candidates = std::move(remaining);
    }
  }
  if (call) {
    if (call->receiver) {
      ArgumentDiagnostic(*call->receiver, types, catalog, diagnostic);
    }
    for (const auto* argument : call->arguments) {
      ArgumentDiagnostic(*argument, types, catalog, diagnostic);
    }
    return;
  }
  for (const auto& child : node.get_children()) {
    ArgumentDiagnostic(child.get(), types, catalog, diagnostic);
  }
}

}  // namespace

Result CompleteExpression(const Request& request, const Catalog& catalog) {
  Result result;
  // Convert the input position once, then identify the whole token to replace.
  const auto cursor = ByteOffset(request.expression, request.cursor);
  std::size_t start = cursor;
  std::size_t end = cursor;
  while (start > 0 && Identifier(request.expression[start - 1])) {
    --start;
  }
  while (end < request.expression.size() &&
         Identifier(request.expression[end])) {
    ++end;
  }
  if (start < cursor &&
      std::isdigit(static_cast<unsigned char>(request.expression[start]))) {
    const auto numericEnd = NumericEnd(request.expression, start);
    if (numericEnd <= cursor && numericEnd < end) {
      start = numericEnd;
    }
  }
  const auto prefix = request.expression.substr(start, cursor - start);
  if (BalanceSource(std::string_view{request.expression}.substr(0, cursor))
          .literal) {
    return result;
  }
  // Pick a marker absent from the source so an existing identifier cannot be
  // mistaken for the cursor during tree traversal.
  std::string cursorIdentifier{kCursor};
  while (request.expression.find(cursorIdentifier) != std::string::npos) {
    cursorIdentifier += '_';
  }
  const Types types{catalog, cursorIdentifier};
  // Diagnose the original expression separately from the synthetic tree;
  // recovery must not turn a malformed draft into a valid diagnostic result.
  try {
    const auto tree =
        SyntaxTree::Parse(request.expression, ParserOptions(catalog));
    ArgumentDiagnostic(tree.Root(), types, catalog, result.argumentDiagnostic);
  } catch (const chaiscript::exception::eval_error& error) {
    result.syntaxDiagnostic =
        DescribeParseError(request.expression, error).message;
  }
  // First preserve the suffix so nested context remains available. If that
  // draft cannot parse, retry with only the prefix and synthesized closers.
  auto source = request.expression.substr(0, start) + cursorIdentifier +
                request.expression.substr(end);
  std::optional<SyntaxTree> tree;
  try {
    tree.emplace(SyntaxTree::Parse(source, ParserOptions(catalog)));
  } catch (const chaiscript::exception::eval_error&) {
    source = request.expression.substr(0, start) + cursorIdentifier;
    source += BalanceSource(source).closers;
    try {
      tree.emplace(SyntaxTree::Parse(source, ParserOptions(catalog)));
    } catch (const chaiscript::exception::eval_error& error) {
      result.syntaxDiagnostic = DescribeParseError(source, error).message;
      return result;
    }
  }
  std::vector<const Node*> path;
  if (!CursorPath(tree->Root(), path, cursorIdentifier)) {
    return result;
  }
  // Walk outward from the marker to identify member completion and the
  // innermost containing argument. Skip a dot-call child when its parent
  // supplies the receiver, so it is counted as a single call.
  const Node* member = nullptr;
  std::optional<Call> call;
  std::size_t argumentIndex = 0;
  for (auto position = path.rbegin(); position != path.rend(); ++position) {
    const auto children = (*position)->get_children();
    if ((*position)->identifier == Kind::Dot_Access && children.size() == 2) {
      const auto target = ReadCall(children[1].get());
      if ((children[1].get().identifier == Kind::Id &&
           children[1].get().text == cursorIdentifier) ||
          (target && target->name == cursorIdentifier)) {
        member = *position;
      }
    }
    const auto parent = std::next(position);
    if (parent != path.rend() && (*parent)->identifier == Kind::Dot_Access) {
      const auto siblings = (*parent)->get_children();
      if (siblings.size() == 2 && &siblings[1].get() == *position) {
        continue;
      }
    }
    if (auto candidate = ReadCall(**position);
        candidate && candidate->name != cursorIdentifier) {
      for (std::size_t index = 0; index < candidate->arguments.size();
           ++index) {
        if (ContainsCursor(*candidate->arguments[index], cursorIdentifier)) {
          call = std::move(candidate);
          argumentIndex = index;
          break;
        }
      }
      if (call) {
        break;
      }
    }
  }
  // Filter signatures using the receiver and arguments before the cursor,
  // then derive both signature help and expected types for candidate ranking.
  std::vector<const Function*> signatures;
  std::vector<std::string> expected;
  if (call) {
    signatures = types.Overloads(*call);
    const auto offset = call->receiver ? 1u : 0u;
    std::erase_if(signatures, [&](const auto* function) {
      if (!function->variadic &&
          function->parameterTypes.size() <= argumentIndex + offset) {
        return true;
      }
      for (std::size_t index = 0; index < argumentIndex; ++index) {
        if (!function->variadic &&
            !Accepts(function->parameterTypes[index + offset],
                     types.Infer(*call->arguments[index]), catalog)) {
          return true;
        }
      }
      return false;
    });
    for (const auto* function : Readable(signatures)) {
      std::vector<std::string> parameterNames;
      if (function->parameterNames.size() == function->parameterTypes.size()) {
        parameterNames.assign(function->parameterNames.begin() + offset,
                              function->parameterNames.end());
      }
      result.signatures.push_back({function->name,
                                   function->returnType,
                                   {function->parameterTypes.begin() + offset,
                                    function->parameterTypes.end()},
                                   function->variadic,
                                   std::move(parameterNames)});
    }
    result.activeParameter = argumentIndex;
    if (call->arguments[argumentIndex]->identifier == Kind::Id) {
      for (const auto* function : signatures) {
        if (function->parameterTypes.size() > argumentIndex + offset) {
          expected.push_back(function->parameterTypes[argumentIndex + offset]);
        }
      }
    }
  } else if (request.expected) {
    expected.push_back(request.expected->name);
  }
  // Restrict unit suggestions only when all relevant quantity overloads agree
  // on a known dimension; ambiguous or unknown dimensions remain unfiltered.
  std::optional<Type> unitDimension;
  for (const auto* function : signatures) {
    const auto offset = call->receiver ? 1u : 0u;
    if (function->parameterTypes.size() <= argumentIndex + offset) {
      continue;
    }
    const auto type = Canonical(
        {function->parameterTypes[argumentIndex + offset], {}}, catalog);
    if (type.name != "Quantity") {
      continue;
    }
    if (!type.dimension || (unitDimension && unitDimension != type)) {
      unitDimension.reset();
      break;
    }
    unitDimension = type;
  }
  if (!call && request.expected) {
    unitDimension = Canonical(*request.expected, catalog);
  }
  // A marker immediately after a numeric literal is an implicit-unit context.
  bool unitContext = false;
  if (path.size() > 1) {
    const auto* parent = path[path.size() - 2];
    if (parent->identifier == Kind::Implicit_Multiply) {
      const auto children = parent->get_children();
      unitContext = children.size() == 2 && NumericLiteral(children[0].get()) &&
                    children[1].get().text == cursorIdentifier;
    }
  }
  // Qualified variable paths take precedence over member functions. Otherwise,
  // infer the receiver's type and retain its source text for the caller.
  std::string namespacePrefix;
  std::optional<Type> receiver;
  if (member) {
    const auto children = member->get_children();
    std::string name;
    if (MemberPath(children[0].get(), name) &&
        std::any_of(catalog.variables.begin(), catalog.variables.end(),
                    [&](const auto& variable) {
                      return variable.first.starts_with(name + ".");
                    })) {
      namespacePrefix = name + ".";
    } else {
      receiver = types.Infer(children[0].get());
      const auto span = tree->Span(children[0].get());
      result.receiver = source.substr(span.begin, span.end - span.begin);
    }
  }
  // Automatic completion stays quiet on an empty non-member prefix.
  const auto typedPrefix = namespacePrefix + prefix;
  if (!request.manual && prefix.empty() && !member) {
    return result;
  }
  // Gather eligible variables, units, and functions before building items.
  // Member calls exclude scalar/boolean receivers and constructors.
  std::set<std::string> names;
  const auto compatibleUnit = [&](const Type& type, bool variable) {
    if (!unitContext || !unitDimension || !unitDimension->dimension) {
      return true;
    }
    const auto canonical = Canonical(type, catalog);
    return (!variable || canonical.name == "Quantity") &&
           (!canonical.dimension ||
            canonical.dimension == unitDimension->dimension);
  };
  if (!member || !namespacePrefix.empty()) {
    for (const auto& [name, type] : catalog.variables) {
      if (compatibleUnit(type, true)) {
        names.insert(name);
      }
    }
  }
  if (!member) {
    for (const auto& [name, type] : catalog.units) {
      if (compatibleUnit(type, false)) {
        names.insert(name);
      }
    }
  }
  std::map<std::string, std::vector<const Function*>> functions;
  if (namespacePrefix.empty() && !unitContext) {
    for (const auto& function : catalog.functions) {
      if (function.name.empty() ||
          !std::all_of(function.name.begin(), function.name.end(),
                       Identifier)) {
        continue;
      }
      if (member &&
          (!receiver || receiver->name == "Quantity" ||
           receiver->name == "Boolean" ||
           (function.name == function.returnType && !function.isMethod) ||
           function.parameterTypes.empty() ||
           !Accepts(function.parameterTypes.front(), receiver, catalog))) {
        continue;
      }
      functions[function.name].push_back(&function);
      names.insert(function.name);
    }
  }
  // Only an eligible exact candidate suppresses automatic completion.
  if (!request.manual && names.contains(typedPrefix)) {
    return result;
  }
  // Build display metadata and replacement edits from the same candidate set.
  // Variables and units win name collisions unless completing a member.
  for (const auto& name : names) {
    if (!Lower(name).starts_with(Lower(typedPrefix)) ||
        (name == typedPrefix &&
         !(request.manual && functions.contains(name)))) {
      continue;
    }
    const auto variable = catalog.variables.find(name);
    const auto unit = catalog.units.find(name);
    const bool callable = functions.contains(name) &&
                          (member || (variable == catalog.variables.end() &&
                                      unit == catalog.units.end()));
    Item item{name};
    std::optional<Type> type;
    if (!callable && variable != catalog.variables.end()) {
      item.kind = "Variable";
      type = variable->second;
      item.detail =
          type->name +
          (type->dimension ? ", " + DimensionLabel(*type->dimension) : "");
    } else if (!callable && unit != catalog.units.end()) {
      item.kind = "Unit";
      type = unit->second;
      item.detail =
          type->dimension ? DimensionLabel(*type->dimension) : type->name;
    } else {
      item.kind = member ? "Method" : "Function";
      std::set<std::string> returnTypes;
      for (const auto* function : functions[name]) {
        returnTypes.insert(function->returnType);
        if (!member && function->returnType == name) {
          item.kind = "Constructor";
        }
      }
      for (const auto& returnType : returnTypes) {
        item.detail += (item.detail.empty() ? "" : " | ") + returnType;
      }
      for (const auto* function : Readable(functions[name])) {
        item.signatures.push_back(SignatureLabel(*function, member ? 1 : 0));
      }
    }
    // Namespace edits replace the entire qualified path. Convert all offsets
    // back to UTF-16 and place the cursor inside newly inserted call brackets,
    // except for zero-argument calls where it goes after the brackets.
    auto replacementStart = start;
    if (!namespacePrefix.empty()) {
      replacementStart = tree->Span(*member).begin;
    }
    const auto remaining = request.expression.find_first_not_of(" \t\r\n", end);
    const bool insertCall = callable && (remaining == std::string::npos ||
                                         request.expression[remaining] != '(');
    const bool noArguments =
        callable && std::all_of(functions[name].begin(), functions[name].end(),
                                [&](const auto* function) {
                                  return !function->variadic &&
                                         function->parameterTypes.size() ==
                                             (member ? 1u : 0u);
                                });
    std::size_t cursorAfterName = 0;
    if (insertCall) {
      if (noArguments) {
        cursorAfterName = 2;
      } else {
        cursorAfterName = 1;
      }
    }
    const auto editStart = Utf16Length(
        std::string_view{request.expression}.substr(0, replacementStart));
    const auto editEnd =
        Utf16Length(std::string_view{request.expression}.substr(0, end));
    if (insertCall && !member) {
      const auto constructors =
          MakeConstructorCompletions(name, functions[name]);
      if (!constructors.empty()) {
        for (const auto& constructor : constructors) {
          auto overloadItem = item;
          overloadItem.label = constructor.label;
          overloadItem.signatures = {constructor.signature};
          overloadItem.edit = {editStart, editEnd, constructor.text,
                               editStart + constructor.cursor,
                               constructor.snippet};
          result.items.push_back(std::move(overloadItem));
        }
        continue;
      }
    }
    auto editText = name + (insertCall ? "()" : "");
    auto editCursor = editStart + Utf16Length(name) + cursorAfterName;
    item.edit = {editStart, editEnd, std::move(editText), editCursor,
                 std::nullopt};
    result.items.push_back(std::move(item));
  }
  // Prefer expected type names, compatible variables/units, then compatible
  // function results. Stable sorting preserves alphabetical order otherwise;
  // member results keep their original ordering.
  const auto matchesExpected = [&](const Type& type) {
    if (!call && request.expected) {
      const auto actual = Canonical(type, catalog);
      const auto target = Canonical(*request.expected, catalog);
      return actual.name == target.name &&
             (!actual.dimension || !target.dimension ||
              actual.dimension == target.dimension);
    }
    return std::any_of(expected.begin(), expected.end(),
                       [&](const auto& parameter) {
                         return Accepts(parameter, type, catalog);
                       });
  };
  const auto rank = [&](const Item& item) {
    const auto labelEnd = item.label.find('(');
    const auto completionName = item.label.substr(0, labelEnd);
    if (std::find(expected.begin(), expected.end(), completionName) !=
        expected.end()) {
      return 0;
    }
    if (const auto found = catalog.variables.find(completionName);
        found != catalog.variables.end() && matchesExpected(found->second)) {
      return 1;
    }
    if (const auto found = catalog.units.find(completionName);
        found != catalog.units.end() && matchesExpected(found->second)) {
      return 1;
    }
    if (const auto found = functions.find(completionName);
        found != functions.end()) {
      for (const auto* function : found->second) {
        if (matchesExpected({function->returnType, {}})) {
          return 2;
        }
      }
    }
    return 3;
  };
  if (!member) {
    std::stable_sort(result.items.begin(), result.items.end(),
                     [&](const auto& left, const auto& right) {
                       const auto leftRank = rank(left);
                       const auto rightRank = rank(right);
                       if (leftRank != rightRank) {
                         return leftRank < rightRank;
                       }
                       return left.label.starts_with(typedPrefix) &&
                              !right.label.starts_with(typedPrefix);
                     });
  }
  return result;
}

}  // namespace choreo::expression::completion
