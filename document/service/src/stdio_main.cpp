// Copyright (c) Choreo contributors

#include <choreo/document/service.hpp>
#include <choreo/expression/service/stdio.hpp>

int main() {
  choreo::document::DocumentService service;
  return wpilib::expression::RunStdio(
      [&](std::string_view message,
          const wpilib::expression::ExpressionService::Sender& send) {
        service.Receive(message, send);
      });
}
