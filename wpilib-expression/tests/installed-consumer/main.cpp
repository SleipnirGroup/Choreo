// Copyright (c) Choreo contributors

#include <wpilib/expression/expression.hpp>

int main() {
  wpilib::expression::EvaluationContext context;
  auto translation = context.evaluate_translation("Translation(1 m, 2 m)");
  return translation.X().value() == 1.0 && translation.Y().value() == 2.0 ? 0
                                                                          : 1;
}
