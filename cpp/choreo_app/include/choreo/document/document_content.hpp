// Copyright (c) Choreo contributors

#pragma once

#include <string>

#include <immer/map.hpp>

#include "choreo/document/document.hpp"

namespace choreo::document {

// Input models may carry persisted caches. Published snapshots clear editable
// caches; accepted generated config, snapshots, and output remain content.
struct DocumentContent {
  Project project;
  immer::map<std::string, Trajectory> trajectories;
  std::string variablesSource;
};

}  // namespace choreo::document
