// Copyright (c) Choreo contributors

#include "utf.hpp"

#include <stdexcept>

namespace choreo::expression::completion::detail {

std::size_t utf16_length(std::string_view text) {
  std::size_t length = 0;
  for (const unsigned char character : text) {
    if ((character & 0xc0) != 0x80) {
      length += character >= 0xf0 ? 2 : 1;
    }
  }
  return length;
}

std::size_t byte_offset(std::string_view text, std::size_t cursor) {
  std::size_t position = 0;
  for (std::size_t offset = 0; offset < text.size(); ++offset) {
    const auto character = static_cast<unsigned char>(text[offset]);
    if ((character & 0xc0) == 0x80) {
      continue;
    }
    if (position == cursor) {
      return offset;
    }
    position += character >= 0xf0 ? 2 : 1;
    if (position > cursor) {
      throw std::invalid_argument("cursor splits a UTF-16 surrogate pair");
    }
  }
  if (position != cursor) {
    throw std::invalid_argument("cursor is outside the expression");
  }
  return text.size();
}

}  // namespace choreo::expression::completion::detail
