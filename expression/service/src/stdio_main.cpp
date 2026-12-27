// Copyright (c) Choreo contributors

#include "choreo/expression/service/stdio.hpp"

int main() {
  wpilib::expression::ExpressionService service;
  return wpilib::expression::RunStdio(
      [&](std::string_view message,
          const wpilib::expression::ExpressionService::Sender& send) {
        service.Receive(message, send);
      });
}
