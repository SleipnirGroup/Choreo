// Copyright (c) Choreo contributors

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

#include <chaiscript/chaiscript.hpp>
#include <chaiscript/language/chaiscript_document_parser.hpp>
#include <choreo/expression/syntax.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

using ExpressionParser =
    chaiscript::parser::ChaiScript_Parser<chaiscript::eval::Noop_Tracer,
                                          chaiscript::optimizer::No_Optimizer,
                                          512, true>;
using native_expression_parser =
    chaiscript::parser::ChaiScript_Parser<chaiscript::eval::Noop_Tracer,
                                          chaiscript::optimizer::No_Optimizer,
                                          512, true, true>;

int reject_comment_syntax(std::initializer_list<std::string_view> sources) {
  for (const auto source : sources) {
    try {
      choreo::expression::SyntaxTree::parse(std::string{source});
    } catch (const chaiscript::exception::eval_error& error) {
      if (choreo::expression::describe_parse_error(source, error)
              .message.empty()) {
        std::cerr << "Rejected comment syntax without a diagnostic: " << source
                  << '\n';
        return 1;
      }
      continue;
    }
    std::cerr << "Expression accepted comment syntax: " << source << '\n';
    return 1;
  }
  return 0;
}

int main(int argc, char** argv) {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  if (argc != 2) {
    std::cerr << "Expected a test case name\n";
    return 1;
  }

  chaiscript::ChaiScript engine{{},
                                {},
                                {chaiscript::Options::No_Load_Modules,
                                 chaiscript::Options::No_External_Scripts},
                                {chaiscript::Library_Options::No_IO}};
  const std::string_view test{argv[1]};
  if (test == "document-syntax") {
    const std::string source = R"(// comments
namespace field {
  width: Length = 28 in;
  broken: Length = ;
  speed: Quantity("m/s") = 3 m / s;
}
valid: Number = 2;)";
    auto document = chaiscript::parser::Document_Parser{source}.parse();
    if (document.namespaces.size() != 1 ||
        document.namespaces[0].path != "field" ||
        document.declarations.size() != 4 ||
        document.declarations[0].name != "width" ||
        !document.declarations[0].initializer ||
        document.declarations[1].name != "broken" ||
        document.declarations[1].error.empty() ||
        document.declarations[2].unit != "m/s" ||
        !document.declarations[2].initializer ||
        document.declarations[3].name != "valid" ||
        !document.declarations[3].initializer) {
      std::cerr << "Document parsing or recovery failed\n";
      return 1;
    }
    const auto& width = document.declarations[0];
    if (source.substr(width.start, width.end - width.start) !=
        "width: Length = 28 in;") {
      std::cerr << "Document source range was incorrect\n";
      return 1;
    }
    try {
      choreo::expression::SyntaxTree::parse("width: Length = 28 in;");
      std::cerr << "Expression mode accepted a declaration\n";
      return 1;
    } catch (const chaiscript::exception::eval_error&) {
    }
    if (engine.eval<int>("var x = 2; x") != 2) {
      std::cerr << "Ordinary ChaiScript mode changed\n";
      return 1;
    }
    const std::string missing_source =
        "width: Length = 2 m\n"
        "bad: Length = 1 + * 2\n"
        "namespace field { valid: Length = 3 m\n}";
    auto missing = chaiscript::parser::Document_Parser{missing_source}.parse();
    if (missing.declarations.size() != 4 ||
        missing.declarations[0].name != "width" ||
        !missing.declarations[0].error_range ||
        missing_source.substr(missing.declarations[0].error_range->first,
                              missing.declarations[0].error_range->second -
                                  missing.declarations[0].error_range->first) !=
            "bad" ||
        missing.declarations[1].name != "bad" ||
        missing.declarations[1].error.empty() ||
        missing.declarations[2].error != "Expected ';' after declaration" ||
        missing_source.substr(
            missing.declarations[2].start,
            missing.declarations[2].end - missing.declarations[2].start) !=
            "namespace" ||
        missing.declarations[3].name != "valid" ||
        !missing.declarations[3].error_range ||
        missing_source.substr(missing.declarations[3].error_range->first,
                              missing.declarations[3].error_range->second -
                                  missing.declarations[3].error_range->first) !=
            "}") {
      std::cerr << "Missing-semicolon recovery or diagnostic ranges failed\n";
      return 1;
    }
    return 0;
  }
  if (test == "reject-line-comments") {
    return reject_comment_syntax(
        {"// leading\n2", "2 // middle\n+ 3", "2 // trailing", "2 //"});
  }
  if (test == "reject-block-comments") {
    return reject_comment_syntax({"/* leading */ 2", "2 /* middle */ + 3",
                                  "2 /* trailing */", "2 /* unterminated"});
  }
  if (test == "reject-annotation-comments") {
    return reject_comment_syntax({"# leading\n2", "2 # middle\n+ 3",
                                  "2 # trailing", "2 #", "#! interpreter\n2"});
  }
  if (test == "quoted-comment-markers") {
    for (const auto value : {"//", "/* */", "#"}) {
      const auto tree = choreo::expression::SyntaxTree::parse(
          "\"" + std::string{value} + "\"");
      if (engine.boxed_cast<std::string>(tree.evaluate(engine)) != value) {
        std::cerr << "Comment removal changed quoted contents: " << value
                  << '\n';
        return 1;
      }
    }
    return 0;
  }
  if (test == "parse-diagnostic") {
    const std::string source = "2 ^";
    try {
      choreo::expression::SyntaxTree::parse(source);
    } catch (const chaiscript::exception::eval_error& error) {
      const auto diagnostic =
          choreo::expression::describe_parse_error(source, error);
      if (diagnostic.message.empty() || !diagnostic.offset ||
          *diagnostic.offset != source.size()) {
        std::cerr
            << "Incomplete power did not report its end-of-input position\n";
        return 1;
      }
      return 0;
    }
    std::cerr << "Incomplete power was accepted\n";
    return 1;
  }
  if (test == "parse-diagnostic-multiline-offset") {
    for (const std::string source :
         {"1 +\n  )", "1 +\r\n  )", "\"\xC3\xA9\" + )"}) {
      try {
        choreo::expression::SyntaxTree::parse(source);
      } catch (const chaiscript::exception::eval_error& error) {
        const auto diagnostic =
            choreo::expression::describe_parse_error(source, error);
        if (diagnostic.message.empty() || !diagnostic.offset ||
            *diagnostic.offset != source.find(')')) {
          std::cerr << "Multiline parse error offset did not match its source "
                       "position\n";
          return 1;
        }
        continue;
      }
      std::cerr << "Malformed multiline expression was accepted\n";
      return 1;
    }
    return 0;
  }
  if (test == "tree-round-trip") {
    const std::string source = "2 * (3 + 4)";
    auto tree = choreo::expression::SyntaxTree::parse(source);
    auto round_trip = choreo::expression::SyntaxTree::parse(tree.print());
    if (tree.print() != source ||
        engine.boxed_cast<int>(tree.evaluate(engine)) != 14 ||
        engine.boxed_cast<int>(round_trip.evaluate(engine)) != 14) {
      std::cerr
          << "Syntax tree did not preserve the source and its evaluation\n";
      return 1;
    }
    return 0;
  }
  if (test == "tree-round-trip-native-syntax") {
    engine.set_global(chaiscript::const_var(6.0), "width");
    engine.set_global(chaiscript::const_var(10.0), "m");
    engine.add(
        chaiscript::fun(static_cast<double (*)(double, double)>(std::pow)),
        "pow");
    for (const auto& [source, expected] :
         {std::pair{"(2.0/3) m", 20.0 / 3.0}, std::pair{"width/3 m", 0.2},
          std::pair{"2 ^ 3 ^ 2", 512.0}, std::pair{"(2 + 3) m", 50.0}}) {
      auto tree = choreo::expression::SyntaxTree::parse(source);
      auto round_trip = choreo::expression::SyntaxTree::parse(tree.print());
      const auto original =
          chaiscript::Boxed_Number(tree.evaluate(engine)).get_as<double>();
      const auto printed = chaiscript::Boxed_Number(round_trip.evaluate(engine))
                               .get_as<double>();
      if (std::abs(original - expected) > 1e-10 ||
          std::abs(printed - expected) > 1e-10) {
        std::cerr << "Parse/print changed the value of " << source << '\n';
        return 1;
      }
    }
    return 0;
  }
  if (test == "tree-replacement") {
    auto tree = choreo::expression::SyntaxTree::parse("2 * (3 + 4)");
    const auto& product = tree.root().get_children().at(0).get();
    const auto& parentheses = product.get_children().at(1).get();
    const auto& sum = parentheses.get_children().at(0).get();
    const auto span = tree.span(sum);
    if (tree.print().substr(span.begin, span.end - span.begin) != "3 + 4") {
      std::cerr
          << "Sum source span does not identify the original expression\n";
      return 1;
    }
    auto transformed = tree.replace(sum, "5 - 1");
    if (engine.boxed_cast<int>(transformed.evaluate(engine)) != 8 ||
        engine.boxed_cast<int>(tree.evaluate(engine)) != 14) {
      std::cerr << "Replacement changed the original or lost grouping\n";
      return 1;
    }
    return 0;
  }
  if (test == "prefix-source-span") {
    auto tree = choreo::expression::SyntaxTree::parse("  - -3");
    const auto& outer = tree.root().get_children().at(0).get();
    const auto& inner = outer.get_children().at(0).get();
    const auto outer_span = tree.span(outer);
    const auto inner_span = tree.span(inner);
    if (tree.print().substr(outer_span.begin,
                            outer_span.end - outer_span.begin) != "- -3" ||
        tree.print().substr(inner_span.begin,
                            inner_span.end - inner_span.begin) != "-3") {
      std::cerr << "Prefix source spans must include their operators\n";
      return 1;
    }
    return 0;
  }
  if (test == "tree-invalid-replacement") {
    auto tree = choreo::expression::SyntaxTree::parse("2 + 3");
    auto other = choreo::expression::SyntaxTree::parse("4");
    try {
      tree.replace(other.root().get_children().at(0).get(), "5");
    } catch (const std::invalid_argument&) {
      return 0;
    }
    std::cerr << "Replacement accepted a node from a different tree\n";
    return 1;
  }
  if (test == "tree-incomplete-replacement") {
    auto tree = choreo::expression::SyntaxTree::parse("2 + 3");
    try {
      tree.replace(tree.root().get_children().at(0).get(), "4 +");
    } catch (const chaiscript::exception::eval_error&) {
      if (engine.boxed_cast<int>(tree.evaluate(engine)) != 5) {
        std::cerr << "Failed replacement modified the original tree\n";
        return 1;
      }
      return 0;
    }
    std::cerr << "Incomplete replacement was accepted\n";
    return 1;
  }
  if (test == "tree-multiple-expression-replacement") {
    auto tree = choreo::expression::SyntaxTree::parse("2 + 3");
    try {
      tree.replace(tree.root().get_children().at(0).get(), "4; 5");
    } catch (const std::invalid_argument&) {
      if (engine.boxed_cast<int>(tree.evaluate(engine)) != 5) {
        std::cerr << "Rejected replacement modified the original tree\n";
        return 1;
      }
      return 0;
    }
    std::cerr << "Multiple top-level replacement expressions were accepted\n";
    return 1;
  }
  if (test == "tree-file-node-replacement") {
    auto tree = choreo::expression::SyntaxTree::parse("2 + 3");
    try {
      tree.replace(tree.root(), "4");
    } catch (const std::invalid_argument&) {
      if (engine.boxed_cast<int>(tree.evaluate(engine)) != 5) {
        std::cerr << "Rejected replacement modified the original tree\n";
        return 1;
      }
      return 0;
    }
    std::cerr << "A File node was accepted as a replacement target\n";
    return 1;
  }
  if (test == "tree-arg-list-replacement") {
    auto tree = choreo::expression::SyntaxTree::parse("max(2, 3)");
    auto find_node =
        [&](auto&& self,
            const chaiscript::AST_Node& node) -> const chaiscript::AST_Node* {
      if (node.identifier == chaiscript::AST_Node_Type::Arg_List) {
        return &node;
      }
      for (const auto& child : node.get_children()) {
        if (const auto* found = self(self, child.get())) {
          return found;
        }
      }
      return nullptr;
    };
    const auto* arguments = find_node(find_node, tree.root());
    if (arguments == nullptr) {
      std::cerr << "Function call AST did not contain an argument list\n";
      return 1;
    }
    try {
      tree.replace(*arguments, "4");
    } catch (const std::invalid_argument&) {
      if (engine.boxed_cast<int>(tree.evaluate(engine)) != 3) {
        std::cerr << "Rejected replacement modified the original tree\n";
        return 1;
      }
      return 0;
    }
    std::cerr << "An Arg_List node was accepted as a replacement target\n";
    return 1;
  }
  if (test == "tree-replacement-retains-parse-options") {
    choreo::expression::ParseOptions options;
    options.is_unit = [](std::string_view name) { return name == "m"; };
    auto tree = choreo::expression::SyntaxTree::parse("1", options);
    auto replaced =
        tree.replace(tree.root().get_children().at(0).get(), "m(2)");
    engine.set_global(chaiscript::const_var(10.0), "m");
    const auto value =
        chaiscript::Boxed_Number(replaced.evaluate(engine)).get_as<double>();
    if (value != 20.0) {
      std::cerr
          << "Replacement did not retain the original unit parse options\n";
      return 1;
    }
    return 0;
  }
  if (test == "evaluation") {
    if (engine.eval<int>("2 + 3 * 4") != 14) {
      std::cerr
          << "Arithmetic evaluation did not preserve operator precedence\n";
      return 1;
    }
    return 0;
  }
  if (test == "invalid-syntax") {
    try {
      engine.parse("2 +");
    } catch (const chaiscript::exception::eval_error&) {
      return 0;
    }
    std::cerr << "Incomplete expression was accepted\n";
    return 1;
  }
  if (test == "parentheses-ast") {
    ExpressionParser parser;
    auto root = parser.parse("  ((value))", "test");
    const auto file_children = root->get_children();
    if (file_children.size() != 1) {
      std::cerr << "Expected one expression in the file AST\n";
      return 1;
    }
    const auto& outer = file_children[0].get();
    const auto outer_children = outer.get_children();
    if (outer.identifier != chaiscript::AST_Node_Type::Parenthesized ||
        outer.start().line != 1 || outer.start().column != 3 ||
        outer.end().line != 1 || outer.end().column != 12 ||
        outer_children.size() != 1) {
      std::cerr
          << "Outer parentheses or their source span were not preserved\n";
      return 1;
    }
    const auto& inner = outer_children[0].get();
    const auto inner_children = inner.get_children();
    if (inner.identifier != chaiscript::AST_Node_Type::Parenthesized ||
        inner.start().column != 4 || inner.end().column != 11 ||
        inner_children.size() != 1 ||
        inner_children[0].get().identifier != chaiscript::AST_Node_Type::Id ||
        inner_children[0].get().text != "value") {
      std::cerr << "Nested parentheses or their child were not preserved\n";
      return 1;
    }
    return 0;
  }
  if (test == "parentheses-evaluation") {
    chaiscript::ChaiScript_Basic expression_engine{
        chaiscript::Std_Lib::library({chaiscript::Library_Options::No_IO}),
        std::make_unique<ExpressionParser>(),
        {},
        {},
        {chaiscript::Options::No_Load_Modules,
         chaiscript::Options::No_External_Scripts},
        true};
    if (expression_engine.eval<int>("(2 + 3) * 4") != 20) {
      std::cerr << "Preserved parentheses changed expression evaluation\n";
      return 1;
    }
    return 0;
  }
  if (test == "parentheses-incomplete") {
    ExpressionParser parser;
    try {
      parser.parse("(value", "test");
    } catch (const chaiscript::exception::eval_error&) {
      return 0;
    }
    std::cerr << "Missing closing parenthesis was accepted\n";
    return 1;
  }
  if (test == "power-ast") {
    native_expression_parser parser;
    auto root = parser.parse("base ^ 2 ^ 3", "test");
    const auto file_children = root->get_children();
    if (file_children.size() != 1) {
      std::cerr << "Expected one power expression\n";
      return 1;
    }
    const auto& power = file_children[0].get();
    const auto children = power.get_children();
    if (power.identifier != chaiscript::AST_Node_Type::Power ||
        power.start().column != 1 || power.end().column != 13 ||
        children.size() != 2 || children[0].get().text != "base" ||
        children[1].get().identifier != chaiscript::AST_Node_Type::Power) {
      std::cerr
          << "Power AST did not retain right associativity or source span\n";
      return 1;
    }
    return 0;
  }
  if (test == "power-evaluation") {
    try {
      native_expression_parser parser;
      engine.add(
          chaiscript::fun(static_cast<double (*)(double, double)>(std::pow)),
          "pow");
      auto evaluate = [&](const std::string& source) {
        auto expression = parser.parse(source, "test");
        return engine.boxed_cast<double>(engine.eval(*expression));
      };
      if (evaluate("2 ^ 3 ^ 2") != 512.0 || evaluate("-2 ^ 2") != -4.0 ||
          evaluate("2 ^ -2") != 0.25) {
        std::cerr << "Power evaluation did not preserve precedence and "
                     "associativity\n";
        return 1;
      }
    } catch (const chaiscript::exception::eval_error& error) {
      std::cerr << "Power evaluation failed: " << error.pretty_print() << '\n';
      return 1;
    } catch (const std::exception& error) {
      std::cerr << "Power evaluation failed: " << error.what() << '\n';
      return 1;
    }
    return 0;
  }
  if (test == "power-incomplete") {
    native_expression_parser parser;
    try {
      parser.parse("2 ^", "test");
    } catch (const chaiscript::exception::eval_error&) {
      return 0;
    }
    std::cerr << "Incomplete power expression was accepted\n";
    return 1;
  }
  if (test == "upstream-xor") {
    if (engine.eval<int>("5 ^ 3") != 6) {
      std::cerr
          << "The default ChaiScript parser no longer evaluates bitwise XOR\n";
      return 1;
    }
    return 0;
  }
  if (test == "implicit-ast") {
    native_expression_parser parser;
    auto root = parser.parse("2 x * y", "test");
    const auto file_children = root->get_children();
    if (file_children.size() != 1) {
      std::cerr << "Expected one product expression\n";
      return 1;
    }
    const auto& explicit_product = file_children[0].get();
    const auto children = explicit_product.get_children();
    if (explicit_product.identifier != chaiscript::AST_Node_Type::Binary ||
        explicit_product.text != "*" || children.size() != 2 ||
        children[0].get().identifier !=
            chaiscript::AST_Node_Type::Implicit_Multiply) {
      std::cerr
          << "AST did not distinguish explicit and implicit multiplication\n";
      return 1;
    }
    return 0;
  }
  if (test == "implicit-precedence") {
    native_expression_parser parser;
    engine.set_global(chaiscript::const_var(6.0), "width");
    engine.set_global(chaiscript::const_var(10.0), "m");
    auto evaluate = [&](const std::string& source) {
      auto expression = parser.parse(source, "test");
      return engine.boxed_cast<double>(engine.eval(*expression));
    };
    if (std::abs(evaluate("2/3 m") - 1.0 / 15.0) > 1e-10 ||
        std::abs(evaluate("(2.0/3) m") - 20.0 / 3.0) > 1e-10 ||
        std::abs(evaluate("width/3 m") - 0.2) > 1e-10) {
      std::cerr << "Explicit division and implicit multiplication precedence "
                   "differ from the grammar\n";
      return 1;
    }
    return 0;
  }
  if (test == "implicit-grouping") {
    try {
      native_expression_parser parser;
      engine.set_global(chaiscript::const_var(10.0), "m");
      auto evaluate = [&](const std::string& source) {
        auto expression = parser.parse(source, "test");
        return chaiscript::Boxed_Number(engine.eval(*expression))
            .get_as<double>();
      };
      if (evaluate("2(3+4)") != 14.0 || evaluate("(2+3) m") != 50.0) {
        std::cerr << "Implicit multiplication with grouped expressions "
                     "returned the wrong value\n";
        return 1;
      }
    } catch (const chaiscript::exception::eval_error& error) {
      std::cerr << "Grouped expression parse failed: " << error.pretty_print()
                << '\n';
      return 1;
    } catch (const std::exception& error) {
      std::cerr << "Grouped expression evaluation failed: " << error.what()
                << '\n';
      return 1;
    } catch (const chaiscript::Boxed_Value& error) {
      std::cerr << "Grouped expression evaluation failed: "
                << chaiscript::boxed_cast<chaiscript::exception::eval_error>(
                       error)
                       .pretty_print()
                << '\n';
      return 1;
    }
    return 0;
  }
  if (test == "implicit-invalid") {
    native_expression_parser parser;
    try {
      parser.parse("2 3", "test");
    } catch (const chaiscript::exception::eval_error&) {
      return 0;
    }
    std::cerr << "Adjacent numeric literals were accepted as a product\n";
    return 1;
  }
  if (test == "numeric-suffixes") {
    native_expression_parser parser;
    engine.set_global(chaiscript::const_var(2.0), "ft");
    engine.set_global(chaiscript::const_var(3.0), "lbf");
    engine.set_global(chaiscript::const_var(4.0), "e");
    auto evaluate = [&](const std::string& source) {
      auto expression = parser.parse(source, "test");
      return chaiscript::Boxed_Number(engine.eval(*expression))
          .get_as<double>();
    };
    if (evaluate("2.0ft") != 4.0 || evaluate("2lbf") != 6.0 ||
        evaluate("2e") != 8.0 || evaluate("ft .5") != 1.0 ||
        evaluate("1e2ft") != 200.0) {
      std::cerr << "Numeric literals consumed adjacent identifiers or parsed "
                   "an exponent incorrectly\n";
      return 1;
    }
    return 0;
  }
  if (test == "unit-callable-distinction") {
    native_expression_parser parser;
    parser.set_expression_units(
        [](std::string_view name) { return name == "m" || name == "minute"; });
    engine.set_global(chaiscript::const_var(10.0), "m");
    engine.set_global(chaiscript::const_var(60.0), "minute");
    engine.add(chaiscript::fun([](double left, double right) {
                 return std::min(left, right);
               }),
               "min");
    auto evaluate = [&](const std::string& source) {
      auto expression = parser.parse(source, "test");
      return chaiscript::Boxed_Number(engine.eval(*expression))
          .get_as<double>();
    };
    if (evaluate("m(2)") != 20.0 || evaluate("2 minute") != 120.0 ||
        evaluate("minute(2)") != 120.0 || evaluate("min(2, 3)") != 2.0) {
      std::cerr << "Unit and function parsing returned the wrong value\n";
      return 1;
    }
    return 0;
  }
  std::cerr << "Unknown test case: " << test << '\n';
  return 1;
}
