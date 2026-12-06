// Copyright (c) Choreo contributors

#include "types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "format.hpp"

namespace choreo::expression::completion::detail {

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

bool AcceptsArgument(const Function& function, std::size_t index,
                     std::size_t offset, const std::optional<Type>& type,
                     const Catalog& catalog) {
  return function.variadic ||
         Accepts(function.parameterTypes[index + offset], type, catalog);
}

std::vector<const Function*> Types::Overloads(const Call& call,
                                              unsigned depth) const {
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

std::optional<Type> Types::Infer(const Node& node, unsigned depth) const {
  if (depth > 64 || ContainsCursor(node, m_cursor)) {
    return std::nullopt;
  }
  // Resolve "field.length" as a declared variable before interpreting the
  // same dot syntax as a geometry member.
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
      const auto offset = call->ArgumentOffset();
      if (!function->variadic &&
          function->parameterTypes.size() != call->arguments.size() + offset) {
        continue;
      }
      bool matches = true;
      for (std::size_t index = 0; index < call->arguments.size(); ++index) {
        if (!function->variadic &&
            !AcceptsArgument(*function, index, offset,
                             Infer(*call->arguments[index], depth + 1),
                             m_catalog)) {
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
    // Numeric literals are dimensionless quantities; quoted literals do not
    // have a type represented by this completion catalog.
    if (!node.text.empty() &&
        (node.text.front() == '"' || node.text.front() == '\'')) {
      return std::nullopt;
    }
    return Type{"Quantity", Dimension{}};
  }
  // Parentheses and numeric signs preserve the child type; logical negation
  // produces a Boolean. Inline arrays use the catalog's Vector type.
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
    // Infer from the operand types alone; no values or initializers are run.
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
      // Products add base-unit exponents and quotients subtract them.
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

void ArgumentDiagnostic(const Node& node, const Types& types,
                        const Catalog& catalog,
                        std::optional<std::string>& diagnostic) {
  if (diagnostic) {
    return;
  }
  const auto call = ReadCall(node);
  if (call) {
    // Arity includes a dot call's receiver, which is not an explicit argument.
    auto candidates = types.Overloads(*call);
    const auto offset = call->ArgumentOffset();
    std::erase_if(candidates, [&](const auto* function) {
      return !function->variadic &&
             function->parameterTypes.size() != call->arguments.size() + offset;
    });
    for (std::size_t index = 0;
         index < call->arguments.size() && !candidates.empty(); ++index) {
      const auto type = types.Infer(*call->arguments[index]);
      auto remaining = candidates;
      std::erase_if(remaining, [&](const auto* function) {
        return !AcceptsArgument(*function, index, offset, type, catalog);
      });
      if (remaining.empty() && type) {
        std::set<std::string> expected;
        for (const auto* function : candidates) {
          expected.insert(function->parameterTypes[index + offset]);
        }
        diagnostic =
            FormatArgumentDiagnostic(call->name, index, expected, *type);
        return;
      }
      candidates = std::move(remaining);
    }
  }
  if (call) {
    // Recurse into the receiver and arguments so nested calls are checked too.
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

}  // namespace choreo::expression::completion::detail
