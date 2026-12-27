// Copyright (c) Choreo contributors

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "choreo/expression/evaluation/expression.hpp"
#include "choreo/expression/evaluation/variable_document.hpp"

using wpilib::expression::EvaluationContext;
using wpilib::expression::from;
using wpilib::expression::in;
using wpilib::expression::VariableDefinition;

namespace {

std::vector<VariableDefinition> make_variables(std::size_t expression_count,
                                               int offset) {
  std::vector<VariableDefinition> variables;
  variables.reserve(expression_count);
  for (std::size_t i = 0; i < expression_count; ++i) {
    auto name = "value" + std::to_string(i);
    variables.push_back(
        {name, "", name, std::to_string(offset + static_cast<int>(i)) + " m"});
  }
  return variables;
}

void Benchmark(std::size_t expression_count) {
  constexpr int rounds = 3;
  EvaluationContext context;
  std::vector<std::string> expressions;
  expressions.reserve(expression_count);
  for (std::size_t i = 0; i < expression_count; ++i) {
    expressions.push_back("value" + std::to_string(i));
  }
  const auto length = from(1.0, units::precise::m).units();

  auto setup_time = std::chrono::steady_clock::duration::zero();
  auto evaluation_time = std::chrono::steady_clock::duration::zero();
  double checksum = 0.0;
  for (int round = 0; round < rounds; ++round) {
    auto start = std::chrono::steady_clock::now();
    context.set_variables(make_variables(
        expression_count, round * static_cast<int>(expression_count)));
    setup_time += std::chrono::steady_clock::now() - start;

    start = std::chrono::steady_clock::now();
    for (const auto& expression : expressions) {
      auto result = in(context.evaluate(expression, length), units::precise::m);
      if (!result) {
        throw std::runtime_error(
            "benchmark expression returned an incompatible dimension");
      }
      checksum += *result;
    }
    evaluation_time += std::chrono::steady_clock::now() - start;
  }

  const auto milliseconds = [](auto duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
  };
  std::cout << expression_count << " expressions, " << rounds
            << " setup replacements: setup " << milliseconds(setup_time)
            << " ms, evaluation " << milliseconds(evaluation_time)
            << " ms, checksum " << checksum << '\n';
}

void BenchmarkDocument(std::size_t count) {
  constexpr int rounds = 8;
  auto make_source = [count](int value) {
    std::string source = "root: Length = " + std::to_string(value) + " m;\n";
    source += "dependent: Length = root + 1 m;\n";
    for (std::size_t i = 0; i < count; ++i) {
      source += "value" + std::to_string(i) +
                ": Length = " + std::to_string(i) + " m;\n";
    }
    return source;
  };
  EvaluationContext base;
  wpilib::expression::VariableDocumentEvaluator incremental{base};
  incremental.evaluate(make_source(0));
  auto full_time = std::chrono::steady_clock::duration::zero();
  auto incremental_time = full_time;
  double checksum = 0;
  for (int round = 1; round <= rounds; ++round) {
    const auto source = make_source(round);
    auto start = std::chrono::steady_clock::now();
    auto full = wpilib::expression::evaluate_variable_document(source, base);
    full_time += std::chrono::steady_clock::now() - start;
    start = std::chrono::steady_clock::now();
    auto partial = incremental.evaluate(source);
    incremental_time += std::chrono::steady_clock::now() - start;
    if (full.definitions.size() != count + 2 ||
        partial.definitions.size() != count + 2) {
      throw std::runtime_error("document benchmark evaluation failed");
    }
    checksum += full.context.evaluate("dependent").value();
    checksum += partial.context.evaluate("dependent").value();
  }
  const auto ms = [](auto duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
  };
  std::cout << count + 2 << " declarations, " << rounds
            << " initializer edits: full " << ms(full_time)
            << " ms, incremental " << ms(incremental_time) << " ms, checksum "
            << checksum << '\n';
}

void BenchmarkFixture(const std::string& path) {
  std::ifstream input(path);
  if (!input) {
    throw std::runtime_error("cannot open fixture: " + path);
  }
  const std::string file{std::istreambuf_iterator<char>{input}, {}};
  constexpr std::string_view marker =
      "inline constexpr char kConfigSource[] = R\"(";
  const auto start = file.find(marker);
  if (start == std::string::npos) {
    throw std::runtime_error("fixture declaration not found");
  }
  const auto first = start + marker.size();
  const auto end = file.find(")\";", first);
  if (end == std::string::npos) {
    throw std::runtime_error("fixture terminator not found");
  }
  const auto fixture = file.substr(first, end - first);
  const auto source = [&](int value) {
    return fixture + "\nextra: Length = " + std::to_string(value) + " m;\n";
  };
  constexpr int warmup = 10;
  constexpr int rounds = 100;
  for (const std::string_view mode :
       {"full-current", "incremental-fixed", "incremental-current"}) {
    EvaluationContext base;
    wpilib::expression::VariableDocumentEvaluator incremental{base};
    auto current =
        wpilib::expression::evaluate_variable_document(source(1), base).context;
    if (mode == "incremental-fixed") {
      incremental.evaluate(source(1));
    } else if (mode == "incremental-current") {
      current = incremental.evaluate(source(1), current).context;
    }
    std::vector<double> samples;
    std::size_t reused = 0;
    for (int i = 0; i < warmup + rounds; ++i) {
      const auto text = source(i + 2);
      const auto start_time = std::chrono::steady_clock::now();
      auto result =
          mode == "full-current"
              ? wpilib::expression::evaluate_variable_document(text, current)
          : mode == "incremental-fixed" ? incremental.evaluate(text)
                                        : incremental.evaluate(text, current);
      const auto elapsed = std::chrono::steady_clock::now() - start_time;
      if (result.definitions.size() != 15 ||
          std::any_of(
              result.declarations.begin(), result.declarations.end(),
              [](const auto& item) { return item.diagnostic.has_value(); })) {
        throw std::runtime_error("fixture failed evaluation");
      }
      if (i >= warmup) {
        samples.push_back(
            std::chrono::duration<double, std::milli>(elapsed).count());
        reused += incremental.last_reused_count();
      }
      current = std::move(result.context);
    }
    std::sort(samples.begin(), samples.end());
    double sum = 0;
    for (const double sample : samples)
      sum += sample;
    std::cout << mode << ": " << rounds << " edits, mean " << sum / rounds
              << " ms, median " << samples[rounds / 2] << " ms, p95 "
              << samples[rounds * 95 / 100] << " ms, reused/edit "
              << static_cast<double>(reused) / rounds << '\n';
  }
  auto context =
      wpilib::expression::evaluate_variable_document(source(1)).context;
  std::vector<VariableDefinition> definitions;
  for (const auto& info : context.get_variables()) {
    definitions.push_back(info.definition);
  }
  for (const std::string_view component :
       {"clear-structured-variables", "expression-metadata",
        "set-fixture-variables"}) {
    auto elapsed = std::chrono::steady_clock::duration::zero();
    for (int i = 0; i < warmup + rounds; ++i) {
      auto copy = context;
      const auto start_time = std::chrono::steady_clock::now();
      if (component == "clear-structured-variables") {
        copy.set_variables({});
      } else if (component == "expression-metadata") {
        auto metadata = copy.get_expression_metadata();
        if (metadata.functions.empty()) {
          throw std::runtime_error("missing expression metadata");
        }
      } else {
        copy.set_variables(definitions);
      }
      const auto duration = std::chrono::steady_clock::now() - start_time;
      if (i >= warmup) {
        elapsed += duration;
      }
    }
    std::cout << component << " mean "
              << std::chrono::duration<double, std::milli>(elapsed).count() /
                     rounds
              << " ms\n";
  }
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc == 2 && std::string_view{argv[1]} == "--document") {
      BenchmarkDocument(100);
      BenchmarkDocument(300);
      return 0;
    }
    if (argc == 3 && std::string_view{argv[1]} == "--fixture") {
      BenchmarkFixture(argv[2]);
      return 0;
    }
    constexpr std::array expression_counts{100, 500, 1000};
    for (const auto expression_count : expression_counts) {
      Benchmark(expression_count);
    }
  } catch (const std::exception& error) {
    std::cerr << "Benchmark failed: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
