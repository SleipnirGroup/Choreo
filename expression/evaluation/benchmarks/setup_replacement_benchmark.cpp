// Copyright (c) Choreo contributors

#include <array>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "choreo/expression/evaluation/expression.hpp"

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

}  // namespace

int main() {
  try {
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
