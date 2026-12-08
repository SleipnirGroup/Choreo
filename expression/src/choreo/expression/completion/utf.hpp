// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <string_view>

namespace choreo::expression::completion::detail {

/// Count UTF-16 code units in a UTF-8 string for editor and LSP offsets.
/// The byte sequence is assumed to be valid UTF-8 and is not validated.
///
/// @param text UTF-8 text to measure.
/// @return Length in UTF-16 code units.
std::size_t utf16_length(std::string_view text);

/// Convert a UTF-16 cursor position to a UTF-8 byte offset for parser spans.
/// The byte sequence is assumed to be valid UTF-8 and is not validated.
///
/// @param text UTF-8 text containing the cursor.
/// @param cursor Offset in UTF-16 code units.
/// @return Corresponding byte offset in text.
/// @throws std::invalid_argument If the cursor is outside the text or splits a
///         UTF-16 surrogate pair.
std::size_t byte_offset(std::string_view text, std::size_t cursor);

}  // namespace choreo::expression::completion::detail
