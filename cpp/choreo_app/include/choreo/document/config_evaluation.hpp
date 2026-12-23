// Copyright (c) Choreo contributors

#pragma once

#include <choreo/expression/evaluation/variable_document.hpp>

#include "choreo/document/document.hpp"

namespace choreo::document::evaluation {

RobotConfig MaterializeConfig(
    const wpilib::expression::VariableDocumentResult& variables);

}  // namespace choreo::document::evaluation
