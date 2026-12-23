// Copyright (c) Choreo contributors

#include "choreo/util/atomic_file.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

struct Workspace {
  fs::path root;
  Workspace()
      : root{fs::temp_directory_path() /
             ("choreo-atomic-file-" +
              std::to_string(std::chrono::steady_clock::now()
                                 .time_since_epoch()
                                 .count()))} {
    if (!fs::create_directory(root)) {
      throw std::runtime_error("Cannot create isolated test directory");
    }
  }
  ~Workspace() {
    std::error_code error;
    fs::remove_all(root, error);
    if (error) {
      std::cerr << "Cannot clean isolated test directory: " << error.message()
                << '\n';
    }
  }
};

std::string Read(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("Cannot read test file");
  }
  return {std::istreambuf_iterator<char>{input},
          std::istreambuf_iterator<char>{}};
}

int main() {
  try {
    Workspace workspace;
    const auto path = workspace.root / "output";
    choreo::util::WriteFileAtomically(path, "first", false);
    choreo::util::WriteFileAtomically(path, std::string{"a\0b", 3});
    if (Read(path) != std::string{"a\0b", 3}) {
      throw std::runtime_error("Atomic replacement did not preserve content");
    }
    bool rejected = false;
    try {
      choreo::util::WriteFileAtomically(path, "overwrite", false);
    } catch (const std::system_error&) {
      rejected = true;
    }
    if (!rejected || Read(path) != std::string{"a\0b", 3}) {
      throw std::runtime_error("Exclusive creation replaced an existing file");
    }
    if (std::distance(fs::directory_iterator(workspace.root),
                      fs::directory_iterator{}) != 1) {
      throw std::runtime_error("Atomic write left a temporary file");
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
