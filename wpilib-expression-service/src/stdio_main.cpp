// Copyright (c) Choreo contributors

#include <algorithm>
#include <cctype>
#include <charconv>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "wpilib-expression-service/service.hpp"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace {
constexpr std::size_t kMaxMessageBytes = 1024 * 1024;
constexpr std::size_t kMaxHeaderBytes = 8192;

std::optional<std::string> ReadMessage() {
  std::optional<std::size_t> length;
  std::string line;
  bool sawHeader = false;
  std::size_t headerBytes = 0;
  while (std::getline(std::cin, line)) {
    sawHeader = true;
    headerBytes += line.size() + 1;
    if (headerBytes > kMaxHeaderBytes) {
      throw std::invalid_argument("JSON-RPC headers exceed the size limit");
    }
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.empty()) {
      if (!length) {
        throw std::invalid_argument("Missing Content-Length header");
      }
      std::string message(*length, '\0');
      std::cin.read(message.data(), static_cast<std::streamsize>(*length));
      if (std::cin.gcount() != static_cast<std::streamsize>(*length)) {
        throw std::invalid_argument("Incomplete JSON-RPC message");
      }
      return message;
    }
    const auto colon = line.find(':');
    if (colon == std::string::npos) {
      throw std::invalid_argument("Invalid JSON-RPC header");
    }
    auto name = line.substr(0, colon);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char ch) { return std::tolower(ch); });
    if (name == "content-length") {
      if (length) {
        throw std::invalid_argument("Duplicate Content-Length header");
      }
      std::string_view value{line};
      value.remove_prefix(colon + 1);
      const auto first = value.find_first_not_of(" \t");
      if (first == std::string_view::npos) {
        throw std::invalid_argument("Invalid Content-Length header");
      }
      value.remove_prefix(first);
      value = value.substr(0, value.find_last_not_of(" \t") + 1);
      std::size_t parsed = 0;
      const auto [end, error] =
          std::from_chars(value.data(), value.data() + value.size(), parsed);
      if (error != std::errc{} || end != value.data() + value.size() ||
          parsed > kMaxMessageBytes) {
        throw std::invalid_argument("Invalid Content-Length header");
      }
      length = parsed;
    }
  }
  if (sawHeader) {
    throw std::invalid_argument("Incomplete JSON-RPC headers");
  }
  return std::nullopt;
}
}  // namespace

int main() {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  try {
    wpilib::expression::ExpressionService service;
    while (const auto message = ReadMessage()) {
      service.Receive(*message, [](const wpi::util::json& response) {
        const auto text = response.to_string();
        std::cout << "Content-Length: " << text.size() << "\r\n\r\n"
                  << text << std::flush;
        if (!std::cout) {
          throw std::runtime_error("Could not write JSON-RPC response");
        }
      });
      try {
        const auto parsed = wpi::util::json::parse_or_throw(*message);
        if (parsed.is_object() && parsed.contains("method") &&
            parsed.at("method").is_string() &&
            parsed.at("method").get_string() == "exit") {
          return 0;
        }
      } catch (const std::exception&) {
        // The service has already reported the parse error.
      }
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
