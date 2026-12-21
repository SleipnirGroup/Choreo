// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/store.hpp"

namespace choreo::document::evaluation {

Document EvaluateDocumentIncremental(const Document& document,
                                     const Document& previous);

}  // namespace choreo::document::evaluation
