// Copyright (c) Choreo contributors

// Generated from document/project.schema.json. Do not edit by hand.

#pragma once

#include <stdexcept>
#include <string_view>

namespace choreo::document {

enum class CodeGenLanguage {
  // The required language has not been set; this value cannot be serialized.
  Unspecified,
  Java,
  Cpp,
  Python,
};

inline std::string_view CodeGenLanguageToString(CodeGenLanguage value) {
  switch (value) {
    case CodeGenLanguage::Java:
      return "Java";
    case CodeGenLanguage::Cpp:
      return "C++";
    case CodeGenLanguage::Python:
      return "Python";
    case CodeGenLanguage::Unspecified:
      break;
  }
  throw std::invalid_argument("unsupported code generation language");
}

inline CodeGenLanguage CodeGenLanguageFromString(std::string_view value) {
  if (value == "Java") {
    return CodeGenLanguage::Java;
  }
  if (value == "C++") {
    return CodeGenLanguage::Cpp;
  }
  if (value == "Python") {
    return CodeGenLanguage::Python;
  }
  throw std::invalid_argument("unsupported code generation language");
}

}  // namespace choreo::document
