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

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char character) {
                   return static_cast<char>(std::tolower(character));
                 });
  return text;
}

std::vector<const Function*> readable(
    const std::vector<const Function*>& functions) {
  const std::set<std::string> numeric{"float", "double", "long_double"};
  auto result = functions;
  std::erase_if(result, [&](const auto* function) {
    return std::any_of(
        functions.begin(), functions.end(), [&](const auto* other) {
          if (function->parameter_types.size() !=
              other->parameter_types.size()) {
            return false;
          }
          bool replaced = false;
          for (std::size_t index = 0; index < function->parameter_types.size();
               ++index) {
            if (other->parameter_types[index] == "Quantity" &&
                numeric.contains(function->parameter_types[index])) {
              replaced = true;
            } else if (other->parameter_types[index] !=
                       function->parameter_types[index]) {
              return false;
            }
          }
          return replaced;
        });
  });
  return result;
}

std::vector<std::string_view> preferred_call_parameters(std::string_view name) {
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
int pose_constructor_rank(const std::vector<std::string>& parameter_types) {
  const auto matches = [&](std::initializer_list<std::string_view> expected) {
    return parameter_types.size() == expected.size() &&
           std::equal(parameter_types.begin(), parameter_types.end(),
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
  if (parameter_types.empty()) {
    return 8;
  }
  return 9;
}

std::vector<const Function*> constructor_overloads(
    std::string_view name, const std::vector<const Function*>& functions) {
  const auto preferred = preferred_call_parameters(name);
  if (preferred.empty()) {
    return {};
  }
  std::vector<const Function*> overloads;
  std::set<std::vector<std::string>> seen;
  auto readable_overloads = readable(functions);
  // Prefer published parameter names when duplicate signatures lack metadata.
  std::stable_sort(readable_overloads.begin(), readable_overloads.end(),
                   [](const auto* left, const auto* right) {
                     return has_parameter_names(*left) >
                            has_parameter_names(*right);
                   });
  for (const auto* function : readable_overloads) {
    const bool polygon_factory =
        (name == "Inscribed" || name == "Circumscribed") &&
        function->return_type == "Polygon";
    if (function->is_method ||
        (function->return_type != name && !polygon_factory) ||
        function->variadic || !seen.insert(function->parameter_types).second) {
      continue;
    }
    overloads.push_back(function);
  }
  const auto rank = [&](const Function& function) {
    if (name == "Pose" || name == "Transform") {
      return pose_constructor_rank(function.parameter_types);
    }
    if (function.parameter_names.size() == preferred.size() &&
        std::equal(function.parameter_names.begin(),
                   function.parameter_names.end(), preferred.begin())) {
      return 0;
    }
    return function.parameter_types.empty() ? 2 : 1;
  };
  std::stable_sort(overloads.begin(), overloads.end(),
                   [&](const auto* left, const auto* right) {
                     return rank(*left) < rank(*right);
                   });

  return overloads;
}

std::vector<Candidate> select_candidates(const Request& request,
                                         const Catalog& catalog,
                                         const CandidateContext& context) {
  const auto& typed_prefix = context.prefix;
  const auto member = context.member;
  const auto unit_context = context.unit_context;
  const auto& unit_dimension = context.unit_dimension;
  const auto& receiver = context.receiver;
  const auto& expected = context.expected;
  // Gather eligible variables, units, and functions before building items.
  // Member calls exclude scalar/boolean receivers and constructors.
  std::set<std::string> names;
  const auto compatible_unit = [&](const Type& type, bool variable) {
    if (!unit_context || !unit_dimension || !unit_dimension->dimension) {
      return true;
    }
    const auto resolved = canonical(type, catalog);
    return (!variable || resolved.name == "Quantity") &&
           (!resolved.dimension ||
            resolved.dimension == unit_dimension->dimension);
  };
  if (!member || context.namespace_member) {
    for (const auto& [name, type] : catalog.variables) {
      if (compatible_unit(type, true)) {
        names.insert(name);
      }
    }
  }
  if (!member) {
    for (const auto& [name, type] : catalog.units) {
      if (compatible_unit(type, false)) {
        names.insert(name);
      }
    }
  }
  std::map<std::string, std::vector<const Function*>> functions;
  if (!context.namespace_member && !unit_context) {
    for (const auto& function : catalog.functions) {
      if (function.name.empty() ||
          !std::all_of(function.name.begin(), function.name.end(),
                       identifier)) {
        continue;
      }
      if (member &&
          (!receiver || receiver->name == "Quantity" ||
           receiver->name == "Boolean" ||
           (function.name == function.return_type && !function.is_method) ||
           function.parameter_types.empty() ||
           !accepts(function.parameter_types.front(), receiver, catalog))) {
        continue;
      }
      functions[function.name].push_back(&function);
      names.insert(function.name);
    }
  }
  // Only an eligible exact candidate suppresses automatic completion.
  if (!request.manual && names.contains(typed_prefix)) {
    return {};
  }
  // Variables and units win name collisions unless completing a member.
  std::vector<Candidate> candidates;
  for (const auto& name : names) {
    if (!lower(name).starts_with(lower(typed_prefix)) ||
        (name == typed_prefix &&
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
      candidates.push_back({name, CandidateKind::variable, &variable->second});
    } else if (!callable && unit != catalog.units.end()) {
      candidates.push_back({name, CandidateKind::unit, &unit->second});
    } else {
      const auto& overloads = function->second;
      candidates.push_back(
          {name, member ? CandidateKind::method : CandidateKind::function,
           nullptr, overloads, readable(overloads),
           member ? std::vector<const Function*>{}
                  : constructor_overloads(name, overloads)});
    }
  }
  // Prefer expected type names, compatible variables/units, then compatible
  // function results. Stable sorting preserves alphabetical order otherwise;
  // member results keep their original ordering.
  const auto matches_expected = [&](const Type& type) {
    if (!context.in_call && request.expected) {
      const auto actual = canonical(type, catalog);
      const auto target = canonical(*request.expected, catalog);
      return actual.name == target.name &&
             (!actual.dimension || !target.dimension ||
              actual.dimension == target.dimension);
    }
    return std::any_of(expected.begin(), expected.end(),
                       [&](const auto& parameter) {
                         return accepts(parameter, type, catalog);
                       });
  };
  const auto rank = [&](const Candidate& candidate) {
    const auto label_end = candidate.name.find('(');
    const auto completion_name = candidate.name.substr(0, label_end);
    if (std::find(expected.begin(), expected.end(), completion_name) !=
        expected.end()) {
      return 0;
    }
    if (const auto found = catalog.variables.find(completion_name);
        found != catalog.variables.end() && matches_expected(found->second)) {
      return 1;
    }
    if (const auto found = catalog.units.find(completion_name);
        found != catalog.units.end() && matches_expected(found->second)) {
      return 1;
    }
    if (const auto found = functions.find(completion_name);
        found != functions.end()) {
      for (const auto* function : found->second) {
        if (matches_expected({function->return_type, {}})) {
          return 2;
        }
      }
    }
    return 3;
  };
  if (!member) {
    std::stable_sort(candidates.begin(), candidates.end(),
                     [&](const auto& left, const auto& right) {
                       const auto left_rank = rank(left);
                       const auto right_rank = rank(right);
                       if (left_rank != right_rank) {
                         return left_rank < right_rank;
                       }
                       return left.name.starts_with(typed_prefix) &&
                              !right.name.starts_with(typed_prefix);
                     });
  }
  return candidates;
}

}  // namespace choreo::expression::completion::detail
