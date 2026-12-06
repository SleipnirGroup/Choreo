// Copyright (c) Choreo contributors

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

#include <chaiscript/chaiscript.hpp>
#include <choreo/expression/syntax.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

using ExpressionParser =
    chaiscript::parser::ChaiScript_Parser<chaiscript::eval::Noop_Tracer,
                                          chaiscript::optimizer::No_Optimizer,
                                          512, true>;
using NativeExpressionParser =
    chaiscript::parser::ChaiScript_Parser<chaiscript::eval::Noop_Tracer,
                                          chaiscript::optimizer::No_Optimizer,
                                          512, true, true>;

int RejectCommentSyntax(std::initializer_list<std::string_view> sources) {
  for (const auto source : sources) {
    try {
      choreo::expression::SyntaxTree::Parse(std::string{source});
    } catch (const chaiscript::exception::eval_error& error) {
      if (choreo::expression::DescribeParseError(source, error)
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
  if (test == "reject-line-comments") {
    return RejectCommentSyntax(
        {"// leading\n2", "2 // middle\n+ 3", "2 // trailing", "2 //"});
  }
  if (test == "reject-block-comments") {
    return RejectCommentSyntax({"/* leading */ 2", "2 /* middle */ + 3",
                                "2 /* trailing */", "2 /* unterminated"});
  }
  if (test == "reject-annotation-comments") {
    return RejectCommentSyntax({"# leading\n2", "2 # middle\n+ 3",
                                "2 # trailing", "2 #", "#! interpreter\n2"});
  }
  if (test == "quoted-comment-markers") {
    for (const auto value : {"//", "/* */", "#"}) {
      const auto tree = choreo::expression::SyntaxTree::Parse(
          "\"" + std::string{value} + "\"");
      if (engine.boxed_cast<std::string>(tree.Evaluate(engine)) != value) {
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
      choreo::expression::SyntaxTree::Parse(source);
    } catch (const chaiscript::exception::eval_error& error) {
      const auto diagnostic =
          choreo::expression::DescribeParseError(source, error);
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
  if (test == "tree-round-trip") {
    const std::string source = "2 * (3 + 4)";
    auto tree = choreo::expression::SyntaxTree::Parse(source);
    auto roundTrip = choreo::expression::SyntaxTree::Parse(tree.Print());
    if (tree.Print() != source ||
        engine.boxed_cast<int>(tree.Evaluate(engine)) != 14 ||
        engine.boxed_cast<int>(roundTrip.Evaluate(engine)) != 14) {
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
         {std::pair{"2/3 m", 20.0 / 3.0}, std::pair{"width/3 m", 0.2},
          std::pair{"2 ^ 3 ^ 2", 512.0}, std::pair{"(2 + 3) m", 50.0}}) {
      auto tree = choreo::expression::SyntaxTree::Parse(source);
      auto roundTrip = choreo::expression::SyntaxTree::Parse(tree.Print());
      const auto original =
          chaiscript::Boxed_Number(tree.Evaluate(engine)).get_as<double>();
      const auto printed =
          chaiscript::Boxed_Number(roundTrip.Evaluate(engine)).get_as<double>();
      if (std::abs(original - expected) > 1e-10 ||
          std::abs(printed - expected) > 1e-10) {
        std::cerr << "Parse/print changed the value of " << source << '\n';
        return 1;
      }
    }
    return 0;
  }
  if (test == "tree-replacement") {
    auto tree = choreo::expression::SyntaxTree::Parse("2 * (3 + 4)");
    const auto& product = tree.Root().get_children().at(0).get();
    const auto& parentheses = product.get_children().at(1).get();
    const auto& sum = parentheses.get_children().at(0).get();
    const auto span = tree.Span(sum);
    if (tree.Print().substr(span.begin, span.end - span.begin) != "3 + 4") {
      std::cerr
          << "Sum source span does not identify the original expression\n";
      return 1;
    }
    auto transformed = tree.Replace(sum, "5 - 1");
    if (engine.boxed_cast<int>(transformed.Evaluate(engine)) != 8 ||
        engine.boxed_cast<int>(tree.Evaluate(engine)) != 14) {
      std::cerr << "Replacement changed the original or lost grouping\n";
      return 1;
    }
    return 0;
  }
  if (test == "prefix-source-span") {
    auto tree = choreo::expression::SyntaxTree::Parse("  - -3");
    const auto& outer = tree.Root().get_children().at(0).get();
    const auto& inner = outer.get_children().at(0).get();
    const auto outerSpan = tree.Span(outer);
    const auto innerSpan = tree.Span(inner);
    if (tree.Print().substr(outerSpan.begin, outerSpan.end - outerSpan.begin) !=
            "- -3" ||
        tree.Print().substr(innerSpan.begin, innerSpan.end - innerSpan.begin) !=
            "-3") {
      std::cerr << "Prefix source spans must include their operators\n";
      return 1;
    }
    return 0;
  }
  if (test == "tree-invalid-replacement") {
    auto tree = choreo::expression::SyntaxTree::Parse("2 + 3");
    auto other = choreo::expression::SyntaxTree::Parse("4");
    try {
      tree.Replace(other.Root().get_children().at(0).get(), "5");
    } catch (const std::invalid_argument&) {
      return 0;
    }
    std::cerr << "Replacement accepted a node from a different tree\n";
    return 1;
  }
  if (test == "tree-incomplete-replacement") {
    auto tree = choreo::expression::SyntaxTree::Parse("2 + 3");
    try {
      tree.Replace(tree.Root().get_children().at(0).get(), "4 +");
    } catch (const chaiscript::exception::eval_error&) {
      if (engine.boxed_cast<int>(tree.Evaluate(engine)) != 5) {
        std::cerr << "Failed replacement modified the original tree\n";
        return 1;
      }
      return 0;
    }
    std::cerr << "Incomplete replacement was accepted\n";
    return 1;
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
    const auto fileChildren = root->get_children();
    if (fileChildren.size() != 1) {
      std::cerr << "Expected one expression in the file AST\n";
      return 1;
    }
    const auto& outer = fileChildren[0].get();
    const auto outerChildren = outer.get_children();
    if (outer.identifier != chaiscript::AST_Node_Type::Parenthesized ||
        outer.start().line != 1 || outer.start().column != 3 ||
        outer.end().line != 1 || outer.end().column != 12 ||
        outerChildren.size() != 1) {
      std::cerr
          << "Outer parentheses or their source span were not preserved\n";
      return 1;
    }
    const auto& inner = outerChildren[0].get();
    const auto innerChildren = inner.get_children();
    if (inner.identifier != chaiscript::AST_Node_Type::Parenthesized ||
        inner.start().column != 4 || inner.end().column != 11 ||
        innerChildren.size() != 1 ||
        innerChildren[0].get().identifier != chaiscript::AST_Node_Type::Id ||
        innerChildren[0].get().text != "value") {
      std::cerr << "Nested parentheses or their child were not preserved\n";
      return 1;
    }
    return 0;
  }
  if (test == "parentheses-evaluation") {
    chaiscript::ChaiScript_Basic expressionEngine{
        chaiscript::Std_Lib::library({chaiscript::Library_Options::No_IO}),
        std::make_unique<ExpressionParser>(),
        {},
        {},
        {chaiscript::Options::No_Load_Modules,
         chaiscript::Options::No_External_Scripts},
        true};
    if (expressionEngine.eval<int>("(2 + 3) * 4") != 20) {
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
    NativeExpressionParser parser;
    auto root = parser.parse("base ^ 2 ^ 3", "test");
    const auto fileChildren = root->get_children();
    if (fileChildren.size() != 1) {
      std::cerr << "Expected one power expression\n";
      return 1;
    }
    const auto& power = fileChildren[0].get();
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
      NativeExpressionParser parser;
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
    NativeExpressionParser parser;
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
    NativeExpressionParser parser;
    auto root = parser.parse("2 x * y", "test");
    const auto fileChildren = root->get_children();
    if (fileChildren.size() != 1) {
      std::cerr << "Expected one product expression\n";
      return 1;
    }
    const auto& explicitProduct = fileChildren[0].get();
    const auto children = explicitProduct.get_children();
    if (explicitProduct.identifier != chaiscript::AST_Node_Type::Binary ||
        explicitProduct.text != "*" || children.size() != 2 ||
        children[0].get().identifier !=
            chaiscript::AST_Node_Type::Implicit_Multiply) {
      std::cerr
          << "AST did not distinguish explicit and implicit multiplication\n";
      return 1;
    }
    return 0;
  }
  if (test == "implicit-precedence") {
    NativeExpressionParser parser;
    engine.set_global(chaiscript::const_var(6.0), "width");
    engine.set_global(chaiscript::const_var(10.0), "m");
    auto evaluate = [&](const std::string& source) {
      auto expression = parser.parse(source, "test");
      return engine.boxed_cast<double>(engine.eval(*expression));
    };
    if (std::abs(evaluate("2/3 m") - 20.0 / 3.0) > 1e-10 ||
        std::abs(evaluate("width/3 m") - 0.2) > 1e-10) {
      std::cerr << "Numeric fraction and variable division precedence differ "
                   "from the grammar\n";
      return 1;
    }
    return 0;
  }
  if (test == "implicit-grouping") {
    try {
      NativeExpressionParser parser;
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
    NativeExpressionParser parser;
    try {
      parser.parse("2 3", "test");
    } catch (const chaiscript::exception::eval_error&) {
      return 0;
    }
    std::cerr << "Adjacent numeric literals were accepted as a product\n";
    return 1;
  }
  if (test == "numeric-suffixes") {
    NativeExpressionParser parser;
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
  if (test == "unit-callable-collision") {
    NativeExpressionParser parser;
    parser.set_expression_units(
        [](std::string_view name) { return name == "m" || name == "min"; });
    parser.set_expression_function_aliases({{"min", "minimum"}});
    engine.set_global(chaiscript::const_var(10.0), "m");
    engine.set_global(chaiscript::const_var(60.0), "min");
    engine.add(chaiscript::fun([](double left, double right) {
                 return std::min(left, right);
               }),
               "minimum");
    auto evaluate = [&](const std::string& source) {
      auto expression = parser.parse(source, "test");
      return chaiscript::Boxed_Number(engine.eval(*expression))
          .get_as<double>();
    };
    if (evaluate("m(2)") != 20.0 || evaluate("2 min") != 120.0 ||
        evaluate("min(2, 3)") != 2.0) {
      std::cerr
          << "Unit and function collision handling returned the wrong value\n";
      return 1;
    }
    return 0;
  }
  std::cerr << "Unknown test case: " << test << '\n';
  return 1;
}
