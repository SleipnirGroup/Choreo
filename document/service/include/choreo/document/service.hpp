// Copyright (c) Choreo contributors

#pragma once

#include <string_view>

#include <choreo/expression/service/service.hpp>

namespace choreo::document {

// Wraps one generic expression session without owning the editable document.
class DocumentService {
 public:
  using Sender = wpilib::expression::ExpressionService::Sender;

  void Receive(std::string_view message, const Sender& send);

 private:
  wpilib::expression::ExpressionService expression_;
  bool current_variables_valid_ = false;
};

}  // namespace choreo::document
