// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/codegen/code_generator.hpp"

namespace choreo::document::codegen::detail {

const CodeGenerator& JavaGenerator();
const CodeGenerator& CppGenerator();
const CodeGenerator& PythonGenerator();

}  // namespace choreo::document::codegen::detail
