// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/document.hpp"

namespace choreo::document::evaluation {

struct RobotMetrics {
  double tractionAcceleration;
  double motorAcceleration;
  double floorSpeed;
  double floorAcceleration;
  double angularSpeed;
  double angularAcceleration;
};

RobotMetrics EvaluateRobotMetrics(const Project& project);

}  // namespace choreo::document::evaluation
