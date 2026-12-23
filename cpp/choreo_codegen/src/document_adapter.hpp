// Copyright (c) Choreo contributors

#pragma once

#include <wpi/util/json.hpp>

#include "choreo/document/codegen/evaluated_document.hpp"

namespace choreo::document::codegen::detail {

struct SerializedDocument {
  wpi::util::json project;
  wpi::util::json trajectories;
};

SerializedDocument SerializeDocument(const EvaluatedDocument& document);

}  // namespace choreo::document::codegen::detail
