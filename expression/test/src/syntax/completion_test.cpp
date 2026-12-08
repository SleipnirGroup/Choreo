// Copyright (c) Choreo contributors

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <choreo/expression/completion/completion.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

namespace completion = choreo::expression::completion;

namespace {

completion::Catalog make_catalog() {
  completion::Catalog catalog;
  catalog.types = {
      {"Length", {"Quantity", completion::Dimension{{"meter", 1}}}},
      {"Angle", {"Quantity", completion::Dimension{{"radian", 1}}}},
      {"double", {"Quantity", completion::Dimension{}}}};
  catalog.units = {
      {"m", catalog.types.at("Length")},
      {"rad", catalog.types.at("Angle")},
      {"rpm",
       {"Quantity", completion::Dimension{{"radian", 1}, {"second", -1}}}}};
  catalog.variables = {
      {"target", {"Pose", {}}},
      {"field.origin", {"Pose", {}}},
      {"__choreo_completion_cursor", catalog.types.at("Length")},
      {"RotationGuess", {"Quantity", completion::Dimension{}}}};
  catalog.functions = {
      {"Pose", "Pose", {}, false},
      {"Pose", "Pose", {"Angle"}, false, {"heading"}},
      {"Pose", "Pose", {"Rotation"}, false, {"rotation"}},
      {"Pose", "Pose", {"Translation"}, false, {"translation"}},
      {"Pose", "Pose", {"Length", "Length"}, false, {"x", "y"}},
      {"Pose",
       "Pose",
       {"Translation", "Angle"},
       false,
       {"translation", "heading"}},
      {"Pose",
       "Pose",
       {"Translation", "Rotation"},
       false,
       {"translation", "rotation"}},
      {"Pose",
       "Pose",
       {"Length", "Length", "Angle"},
       false,
       {"x", "y", "heading"}},
      {"Pose",
       "Pose",
       {"Length", "Length", "Rotation"},
       false,
       {"x", "y", "rotation"}},
      {"Inscribed",
       "Polygon",
       {"Length", "Length", "Angle", "Length", "Quantity"},
       false,
       {"x", "y", "heading", "radius", "vertexCount"}},
      {"Circumscribed",
       "Polygon",
       {"Length", "Length", "Angle", "Length", "Quantity"},
       false,
       {"x", "y", "heading", "radius", "vertexCount"}},
      {"Translation", "Translation", {"Length", "Length"}, false, {"x", "y"}},
      {"Rotation", "Rotation", {"Angle"}, false, {"angle"}},
      {"Transform",
       "Transform",
       {"Length", "Length", "Angle"},
       false,
       {"x", "y", "heading"}},
      {"Twist",
       "Twist",
       {"Length", "Length", "Angle"},
       false,
       {"dx", "dy", "dtheta"}},
      {"Rectangle",
       "Rectangle",
       {"Length", "Length", "Length", "Length"},
       false,
       {"x", "y", "width", "height"}},
      {"Ellipse",
       "Ellipse",
       {"Length", "Length", "Length", "Length"},
       false,
       {"x", "y", "xSemiAxis", "ySemiAxis"}},
      {"Rotation", "Rotation", {"Angle"}, false},
      {"Rotation", "Rotation", {"double", "double"}, false, {"cos", "sin"}},
      {"Translation", "Translation", {"Length", "Length"}, false},
      {"Translation", "Translation", {"Pose"}, false, {}, true},
      {"Rotation", "Rotation", {"Pose"}, false, {}, true},
      {"Angle", "Rotation", {"Translation"}, false},
      {"Radians", "Angle", {"Rotation"}, false},
      {"Norm", "Length", {"Translation"}, false},
      {"X", "Length", {"Pose"}, false},
      {"RotateBy", "Pose", {"Pose", "Rotation"}, false}};
  return catalog;
}

completion::Result complete(std::string source, bool manual = false,
                            std::optional<std::size_t> cursor = {}) {
  const auto position = cursor.value_or(source.size());
  return completion::complete_expression(
      {std::move(source), position, manual, completion::Type{"Pose", {}}},
      make_catalog());
}

const completion::Item& find_item(const completion::Result& result,
                                  std::string_view label) {
  const auto found = std::find_if(
      result.items.begin(), result.items.end(), [&](const auto& item) {
        return item.label == label ||
               item.label.starts_with(std::string(label) + "(");
      });
  if (found == result.items.end()) {
    throw std::runtime_error("Missing completion: " + std::string(label));
  }
  return *found;
}

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  try {
    if (argc != 2) {
      throw std::invalid_argument("Expected a test case name");
    }
    const std::string_view test{argv[1]};
    if (test == "static-chain") {
      const auto result = complete("Translation(0 m, 0 m).Angle().");
      require(find_item(result, "Radians").kind == "Method",
              "AST-derived return types must work without evaluating an "
              "undefined angle");
    } else if (test == "quantity-members") {
      require(complete("1 m.").items.empty(),
              "Quantity dot methods must not be suggested");
      require(complete("Pose().X().").items.empty(),
              "Quantity-returning methods must not offer dot calls");
    } else if (test == "overload-arguments") {
      const auto result = complete("Pose(Translation(1 m, 2 m), ");
      const auto has_angle_overload =
          std::any_of(result.signatures.begin(), result.signatures.end(),
                      [](const auto& signature) {
                        return signature.parameter_types ==
                               std::vector<std::string>{"Translation", "Angle"};
                      });
      const auto has_rotation_overload = std::any_of(
          result.signatures.begin(), result.signatures.end(),
          [](const auto& signature) {
            return signature.parameter_types ==
                   std::vector<std::string>{"Translation", "Rotation"};
          });
      require(has_angle_overload && has_rotation_overload &&
                  result.signatures.size() == 2,
              "Completed AST arguments must retain only compatible outer "
              "overloads");
    } else if (test == "unit-dimension") {
      const auto result = complete("Pose(1 m, 2 m, 0 r");
      find_item(result, "rad");
      require(
          std::none_of(result.items.begin(), result.items.end(),
                       [](const auto& item) { return item.label == "rpm"; }),
          "Angle suffixes must exclude angular velocity");
    } else if (test == "adjacent-unit-edit") {
      const auto result = completion::complete_expression(
          {"1rzzz", 2, false, completion::Type{"Angle", {}}}, make_catalog());
      const auto& edit = find_item(result, "rad").edit;
      require(edit.start == 1 && edit.end == 5 && edit.text == "rad",
              "An adjacent unit edit must preserve the number and replace "
              "the complete unit identifier");
    } else if (test == "adjacent-unit-numbers") {
      for (const std::string source :
           {".5r", "1.25r", "1e3r", "1E+3r", "1e-3r"}) {
        const auto result = completion::complete_expression(
            {source, source.size(), false, completion::Type{"Angle", {}}},
            make_catalog());
        const auto& edit = find_item(result, "rad").edit;
        require(edit.start == source.size() - 1 && edit.end == source.size(),
                "Unit edits must preserve decimal and exponent literals");
      }
    } else if (test == "member-exact-collision") {
      auto catalog = make_catalog();
      catalog.variables.emplace("R", completion::Type{"Quantity", {}});
      const auto result =
          completion::complete_expression({"target.R", 8, false}, catalog);
      require(find_item(result, "RotateBy").kind == "Method",
              "An unrelated exact global name must not suppress a receiver's "
              "member suggestions");
    } else if (test == "member-incompatible-exact") {
      auto catalog = make_catalog();
      catalog.functions.push_back({"R", "Quantity", {"Rotation"}, false});
      const auto result =
          completion::complete_expression({"target.R", 8, false}, catalog);
      require(find_item(result, "RotateBy").kind == "Method",
              "An exact method for another receiver must not suppress this "
              "receiver's member suggestions");
    } else if (test == "expected-alias-unit-dimension") {
      const auto result = completion::complete_expression(
          {"0 r", 3, false, completion::Type{"Angle", {}}}, make_catalog());
      find_item(result, "rad");
      require(
          std::none_of(result.items.begin(), result.items.end(),
                       [](const auto& item) { return item.label == "rpm"; }),
          "Expected type aliases must filter incompatible unit dimensions");
    } else if (test == "unknown-unit-dimension") {
      auto catalog = make_catalog();
      catalog.units.emplace("r_unknown", completion::Type{"Quantity", {}});
      const auto result = completion::complete_expression(
          {"0 r", 3, false,
           completion::Type{"Quantity", completion::Dimension{{"radian", 1}}}},
          catalog);
      find_item(result, "r_unknown");
    } else if (test == "dimension-overflow") {
      auto catalog = make_catalog();
      catalog.functions.push_back({"Check", "Quantity", {"Length"}, false});
      const std::string source =
          "Check((((((((m^16)^16)^16)^16)^16)^16)^16)^16)";
      const auto result = completion::complete_expression(
          {source, source.size(), false}, catalog);
      require(!result.syntax_diagnostic && !result.argument_diagnostic,
              "Overflowing inferred dimensions must remain unknown rather "
              "than producing an incorrect diagnostic");
    } else if (test == "signed-unit-dimension") {
      const auto result = complete("Pose(1 m, 2 m, (-0) r");
      find_item(result, "rad");
      require(
          std::none_of(result.items.begin(), result.items.end(),
                       [](const auto& item) { return item.label == "rpm"; }),
          "Signed numeric suffixes must retain the expected argument "
          "dimension");
    } else if (test == "sentinel-collision") {
      const auto result =
          complete("Pose(__choreo_completion_cursor, 0 m, 0 rad).R");
      require(find_item(result, "Rotation").kind == "Method",
              "User identifiers must not collide with the native cursor "
              "placeholder");
    } else if (test == "dimension-diagnostic") {
      const auto result = complete("Pose(1 m / m, 2 m, 0 rad)");
      require(
          result.argument_diagnostic &&
              result.argument_diagnostic->find("argument 1: expected Length") !=
                  std::string::npos &&
              result.argument_diagnostic->find("dimensionless") !=
                  std::string::npos,
          "AST dimensional arithmetic must identify the incompatible argument");
    } else if (test == "division-precedence") {
      auto catalog = make_catalog();
      catalog.functions.push_back({"Check", "Quantity", {"Length"}, false});
      const auto complete = [&](const std::string& source) {
        return completion::complete_expression({source, source.size(), false},
                                               catalog);
      };
      const auto inverse = complete("Check(2 / 3 m)");
      const auto length = complete("Check((2 / 3) m)");
      require(!inverse.syntax_diagnostic && inverse.argument_diagnostic &&
                  !length.syntax_diagnostic && !length.argument_diagnostic,
              "Dimension inference must follow implicit multiplication "
              "precedence for division");
    } else if (test == "unit-callable-distinction") {
      auto catalog = make_catalog();
      catalog.functions.push_back({"Check", "Quantity", {"Length"}, false});
      catalog.functions.push_back({"m", "Quantity", {"double"}, false});
      catalog.functions.push_back({"min", "Length", {"double"}, false});
      for (const std::string source : {"Check(m(2))", "Check(min(2))"}) {
        const auto result = completion::complete_expression(
            {source, source.size(), false}, catalog);
        require(!result.syntax_diagnostic && !result.argument_diagnostic,
                "Unit names and function calls must follow parser semantics");
      }
    } else if (test == "identifier-edit") {
      const auto result = complete("PosX", false, 3);
      const auto& edit = find_item(result, "Pose").edit;
      require(edit.start == 0 && edit.end == 4 &&
                  edit.text == "Pose(0 m, 0 m, 0 rad)" && edit.cursor == 8,
              "Constructor completion must insert valid defaults and place "
              "the cursor in the first argument");
    } else if (test == "constructor-completion") {
      const auto result = complete("Pos");
      const auto& item = find_item(result, "Pose");
      const std::vector<std::array<std::string_view, 3>> pose_completions{
          {"Pose(x, y, heading)", "Pose(0 m, 0 m, 0 rad)",
           "Pose(${1:0 m}, ${2:0 m}, ${3:0 rad})$0"},
          {"Pose(x, y, rotation)", "Pose(0 m, 0 m, Rotation(0 rad))",
           "Pose(${1:0 m}, ${2:0 m}, ${3:Rotation(0 rad)})$0"},
          {"Pose(translation, rotation)",
           "Pose(Translation(0 m, 0 m), Rotation(0 rad))",
           "Pose(${1:Translation(0 m, 0 m)}, "
           "${2:Rotation(0 rad)})$0"},
          {"Pose(translation, heading)", "Pose(Translation(0 m, 0 m), 0 rad)",
           "Pose(${1:Translation(0 m, 0 m)}, ${2:0 rad})$0"},
          {"Pose(x, y)", "Pose(0 m, 0 m)", "Pose(${1:0 m}, ${2:0 m})$0"},
          {"Pose(heading)", "Pose(0 rad)", "Pose(${1:0 rad})$0"},
          {"Pose(rotation)", "Pose(Rotation(0 rad))",
           "Pose(${1:Rotation(0 rad)})$0"},
          {"Pose(translation)", "Pose(Translation(0 m, 0 m))",
           "Pose(${1:Translation(0 m, 0 m)})$0"},
          {"Pose()", "Pose()", "Pose()$0"}};
      const auto pose_items = std::count_if(
          result.items.begin(), result.items.end(), [](const auto& completion) {
            return completion.label.starts_with("Pose(");
          });
      require(pose_items == pose_completions.size(),
              "Every Pose overload must be a separate completion");
      for (const auto& [label, text, snippet] : pose_completions) {
        const auto found = std::find_if(
            result.items.begin(), result.items.end(),
            [&](const auto& completion) { return completion.label == label; });
        require(found != result.items.end() && found->edit.text == text &&
                    found->edit.snippet_text == snippet,
                "Each Pose overload must insert its matching argument form");
      }
      require(item.edit.text == "Pose(0 m, 0 m, 0 rad)" &&
                  item.edit.snippet_text ==
                      "Pose(${1:0 m}, ${2:0 m}, ${3:0 rad})$0" &&
                  std::find(item.signatures.begin(), item.signatures.end(),
                            "Pose(x: Length, y: Length, heading: Angle) -> "
                            "Pose") != item.signatures.end(),
              "Constructor completion must expose named arguments, valid "
              "defaults, and tab stops");
      for (const auto name : {"Inscribed", "Circumscribed"}) {
        const auto polygon_result =
            complete(std::string(name).substr(0, 3), true);
        const auto& polygon_item = find_item(polygon_result, name);
        require(polygon_item.edit.text ==
                        std::string(name) + "(0 m, 0 m, 0 rad, 1 m, 6)" &&
                    polygon_item.edit.snippet_text ==
                        std::string(name) +
                            "(${1:0 m}, ${2:0 m}, ${3:0 rad}, ${4:1 m}, "
                            "${5:6})$0",
                "Regular-polygon completions must expose every scalar "
                "argument as a tab stop");
      }
      const auto require_snippet =
          [&](std::string_view prefix, std::string_view name,
              std::string_view text, std::string_view snippet) {
            const auto constructor_result = complete(std::string(prefix), true);
            const auto& constructor = find_item(constructor_result, name);
            require(constructor.edit.text == text &&
                        constructor.edit.snippet_text == snippet,
                    "Geometry constructor completion must provide defaults and "
                    "tab stops");
          };
      require_snippet("Tra", "Translation", "Translation(0 m, 0 m)",
                      "Translation(${1:0 m}, ${2:0 m})$0");
      require_snippet("Rot", "Rotation", "Rotation(0 rad)",
                      "Rotation(${1:0 rad})$0");
      require_snippet("Tra", "Transform", "Transform(0 m, 0 m, 0 rad)",
                      "Transform(${1:0 m}, ${2:0 m}, ${3:0 rad})$0");
      require_snippet("Twi", "Twist", "Twist(0 m, 0 m, 0 rad)",
                      "Twist(${1:0 m}, ${2:0 m}, ${3:0 rad})$0");
      require_snippet("Rec", "Rectangle", "Rectangle(0 m, 0 m, 1 m, 1 m)",
                      "Rectangle(${1:0 m}, ${2:0 m}, ${3:1 m}, "
                      "${4:1 m})$0");
      require_snippet("Ell", "Ellipse", "Ellipse(0 m, 0 m, 1 m, 1 m)",
                      "Ellipse(${1:0 m}, ${2:0 m}, ${3:1 m}, "
                      "${4:1 m})$0");
    } else if (test == "constructor-colliding-labels") {
      auto catalog = make_catalog();
      catalog.functions = {{"Ellipse",
                            "Ellipse",
                            {"Translation", "Length"},
                            false,
                            {"center", "radius"}},
                           {"Ellipse",
                            "Ellipse",
                            {"Translation", "double"},
                            false,
                            {"center", "radius"}}};
      const auto result =
          completion::complete_expression({"Ell", 3, true}, catalog);
      require(result.items.size() == catalog.functions.size(),
              "Overloads with identical parameter names must remain separate");
      require(result.items[0].label ==
                      "Ellipse(center: Translation, radius: Length)" &&
                  result.items[1].label ==
                      "Ellipse(center: Translation, radius: double)",
              "Types must disambiguate otherwise identical overload labels");
      require(result.items[0].edit.snippet_text ==
                      "Ellipse(${1:Translation(0 m, 0 m)}, ${2:1 m})$0" &&
                  result.items[1].edit.snippet_text ==
                      "Ellipse(${1:Translation(0 m, 0 m)}, ${2:1})$0",
              "Same-named arguments must receive defaults for their own types");
    } else if (test == "constructor-missing-names") {
      auto catalog = make_catalog();
      catalog.functions = {
          {"Translation", "Translation", {"Length", "Angle"}, false}};
      const auto result =
          completion::complete_expression({"Tra", 3, true}, catalog);
      require(result.items.size() == 1 &&
                  result.items.front().label == "Translation(Length, Angle)" &&
                  result.items.front().edit.snippet_text ==
                      "Translation(${1:0 m}, ${2:0 rad})$0",
              "Missing parameter metadata must fall back to type labels and "
              "typed argument defaults");
    } else if (test == "constructor-duplicate-signatures") {
      auto catalog = make_catalog();
      catalog.functions = {
          {"Translation", "Translation", {"Length", "Length"}, false},
          {"Translation",
           "Translation",
           {"Length", "Length"},
           false,
           {"x", "y"}}};
      const auto result =
          completion::complete_expression({"Tra", 3, true}, catalog);
      require(result.items.size() == 1 &&
                  result.items.front().label == "Translation(x, y)",
              "Duplicate type signatures must appear once, preferring named "
              "parameter metadata");
    } else if (test == "candidate-constructor-order") {
      auto catalog = make_catalog();
      catalog.variables.emplace("Position", completion::Type{"Pose", {}});
      catalog.types.emplace("PoseAlias", completion::Type{"Pose", {}});
      const auto result = completion::complete_expression(
          {"Pos", 3, true, completion::Type{"PoseAlias", {}}}, catalog);
      require(result.items.size() > 2 && result.items[0].label == "Position" &&
                  result.items[1].label == "Pose(x, y, heading)" &&
                  result.items[2].label == "Pose(x, y, rotation)",
              "Compatible variables must precede constructor overloads, "
              "which must retain their preferred order");
    } else if (test == "existing-call-edit") {
      const std::string source = "Pos(0 m, 0 m, 0 rad)";
      const auto result =
          completion::complete_expression({source, 3, true}, make_catalog());
      const auto& item = find_item(result, "Pose");
      require(item.label == "Pose" && item.edit.start == 0 &&
                  item.edit.end == 3 && item.edit.text == "Pose" &&
                  item.edit.cursor == 4 && !item.edit.snippet_text,
              "Completion before an existing call must replace only the name "
              "without inserting another call or snippet");
    } else if (test == "namespace-edit") {
      const auto result = complete("field . ori");
      const auto& edit = find_item(result, "field.origin").edit;
      require(edit.start == 0 && edit.text == "field.origin",
              "Namespace edits must use AST spans");
    } else if (test == "numeric-signatures") {
      const auto result = complete("Rotation(1, ");
      require(std::any_of(result.signatures.begin(), result.signatures.end(),
                          [](const auto& signature) {
                            return signature.parameter_types ==
                                   std::vector<std::string>{"double", "double"};
                          }),
              "Numeric-only signatures must remain visible");
    } else if (test == "literal-context") {
      require(complete("\"Pose").items.empty(),
              "String contents must not offer expression completions");
    } else if (test == "utf16-edit") {
      const std::string prefix = "\"\xf0\x9f\x98\x80\" + ";
      const auto result =
          completion::complete_expression({prefix + "Pos", 10}, make_catalog());
      const auto& edit = find_item(result, "Pose").edit;
      require(edit.start == 7 && edit.end == 10,
              "Edit positions must use UTF-16, not UTF-8 bytes");
    } else if (test == "invalid-cursor") {
      try {
        completion::complete_expression({"Pose", 5}, make_catalog());
      } catch (const std::invalid_argument&) {
        return 0;
      }
      throw std::runtime_error("Out-of-range cursors must be rejected");
    } else {
      throw std::invalid_argument("Unknown completion test");
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
