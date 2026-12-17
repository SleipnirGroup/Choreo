// Copyright (c) Choreo contributors

#pragma once

#include <vector>

#include "choreo/document/codegen/evaluated_document.hpp"
#include "choreo/document/store.hpp"

namespace choreo::document::codegen::detail {

std::vector<const Trajectory*> CodegenTrajectories(const Document& document);

}  // namespace choreo::document::codegen::detail
