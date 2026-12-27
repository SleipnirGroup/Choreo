// Copyright (c) Choreo contributors

#pragma once

#include <functional>
#include <string_view>

#include "choreo/expression/service/service.hpp"

namespace wpilib::expression {

using Receiver =
    std::function<void(std::string_view, const ExpressionService::Sender&)>;

// Runs a framed JSON-RPC session on stdin/stdout.
int RunStdio(const Receiver& receive);

}  // namespace wpilib::expression
