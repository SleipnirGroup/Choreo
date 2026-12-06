// Copyright (c) Choreo contributors

#include "candidates.hpp"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "context.hpp"
#include "types.hpp"

namespace choreo::expression::completion::detail {

std::string Lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char character) {
                   return static_cast<char>(std::tolower(character));
                 });
  return text;
}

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

// Rank Pose and Transform constructor signatures, preferring lower values.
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

std::vector<const Function*> ConstructorOverloads(
    std::string_view name, const std::vector<const Function*>& functions) {
  const auto preferred = PreferredCallParameters(name);
  if (preferred.empty()) {
    return {};
  }
  std::vector<const Function*> overloads;
  std::set<std::vector<std::string>> seen;
  auto readable = Readable(functions);
  // Prefer published parameter names when duplicate signatures lack metadata.
  std::stable_sort(readable.begin(), readable.end(),
                   [](const auto* left, const auto* right) {
                     return HasParameterNames(*left) >
                            HasParameterNames(*right);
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

  return overloads;
}

std::vector<Candidate> SelectCandidates(const Request& request,
                                        const Catalog& catalog,
                                        const CandidateContext& context) {
  const auto& typedPrefix = context.prefix;
  const auto member = context.member;
  const auto unitContext = context.unitContext;
  const auto& unitDimension = context.unitDimension;
  const auto& receiver = context.receiver;
  const auto& expected = context.expected;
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
  if (!member || context.namespaceMember) {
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
  if (!context.namespaceMember && !unitContext) {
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
    return {};
  }
  // Variables and units win name collisions unless completing a member.
  std::vector<Candidate> candidates;
  for (const auto& name : names) {
    if (!Lower(name).starts_with(Lower(typedPrefix)) ||
        (name == typedPrefix &&
         !(request.manual && functions.contains(name)))) {
      continue;
    }
    const auto variable = catalog.variables.find(name);
    const auto unit = catalog.units.find(name);
    const auto function = functions.find(name);
    const bool callable = function != functions.end() &&
                          (member || (variable == catalog.variables.end() &&
                                      unit == catalog.units.end()));
    if (!callable && variable != catalog.variables.end()) {
      candidates.push_back({name, CandidateKind::kVariable, &variable->second});
    } else if (!callable && unit != catalog.units.end()) {
      candidates.push_back({name, CandidateKind::kUnit, &unit->second});
    } else {
      const auto& overloads = function->second;
      candidates.push_back(
          {name, member ? CandidateKind::kMethod : CandidateKind::kFunction,
           nullptr, overloads, Readable(overloads),
           member ? std::vector<const Function*>{}
                  : ConstructorOverloads(name, overloads)});
    }
  }
  // Prefer expected type names, compatible variables/units, then compatible
  // function results. Stable sorting preserves alphabetical order otherwise;
  // member results keep their original ordering.
  const auto matchesExpected = [&](const Type& type) {
    if (!context.inCall && request.expected) {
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
  const auto rank = [&](const Candidate& candidate) {
    const auto labelEnd = candidate.name.find('(');
    const auto completionName = candidate.name.substr(0, labelEnd);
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
    std::stable_sort(candidates.begin(), candidates.end(),
                     [&](const auto& left, const auto& right) {
                       const auto leftRank = rank(left);
                       const auto rightRank = rank(right);
                       if (leftRank != rightRank) {
                         return leftRank < rightRank;
                       }
                       return left.name.starts_with(typedPrefix) &&
                              !right.name.starts_with(typedPrefix);
                     });
  }
  return candidates;
}

}  // namespace choreo::expression::completion::detail
