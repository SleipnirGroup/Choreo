// Copyright (c) Choreo contributors

#include <choreo/expression/evaluation/expression.hpp>

#ifdef TEST_SERVICE
#include <choreo/expression/service/service.hpp>
#endif

int main() {
  wpilib::expression::EvaluationContext context;
  auto translation = context.evaluate_translation("Translation(1 m, 2 m)");
  if (translation.X().value() != 1.0 || translation.Y().value() != 2.0) {
    return 1;
  }
#ifdef TEST_SERVICE
  wpilib::expression::ExpressionService service;
  const auto analysis = service.Analyze("2 m");
  if (!analysis.value || analysis.diagnostic) {
    return 1;
  }
#endif
  return 0;
}
