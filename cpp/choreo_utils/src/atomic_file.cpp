// Copyright (c) Choreo contributors

#include "choreo/util/atomic_file.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace choreo::util {
namespace {

std::atomic<std::uint64_t> nextTemporary{0};

std::filesystem::path TemporaryPath(const std::filesystem::path& destination) {
  auto path = destination;
#if defined(_WIN32)
  const auto process = GetCurrentProcessId();
#else
  const auto process = getpid();
#endif
  path +=
      ".tmp-" + std::to_string(process) + "-" + std::to_string(nextTemporary++);
  return path;
}

}  // namespace

void WriteFileAtomically(const std::filesystem::path& path,
                         const std::string& content, bool replace) {
  std::filesystem::path temporary;
#if defined(_WIN32)
  HANDLE file = INVALID_HANDLE_VALUE;
  for (int attempt = 0; attempt < 100; ++attempt) {
    temporary = TemporaryPath(path);
    file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
      break;
    }
    if (GetLastError() != ERROR_FILE_EXISTS) {
      throw std::system_error(static_cast<int>(GetLastError()),
                              std::system_category(),
                              "cannot create temporary document file");
    }
  }
  if (file == INVALID_HANDLE_VALUE) {
    throw std::runtime_error("cannot allocate temporary document file");
  }
  try {
    std::size_t offset = 0;
    while (offset < content.size()) {
      const auto remaining = content.size() - offset;
      const auto amount =
          static_cast<DWORD>(std::min<std::size_t>(remaining, MAXDWORD));
      DWORD written = 0;
      if (!WriteFile(file, content.data() + offset, amount, &written,
                     nullptr) ||
          written == 0) {
        throw std::system_error(static_cast<int>(GetLastError()),
                                std::system_category(),
                                "cannot write document file");
      }
      offset += written;
    }
    if (!FlushFileBuffers(file)) {
      throw std::system_error(static_cast<int>(GetLastError()),
                              std::system_category(),
                              "cannot flush document file");
    }
    if (!CloseHandle(file)) {
      file = INVALID_HANDLE_VALUE;
      throw std::system_error(static_cast<int>(GetLastError()),
                              std::system_category(),
                              "cannot close document file");
    }
    file = INVALID_HANDLE_VALUE;
    const DWORD flags =
        MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(temporary.c_str(), path.c_str(), flags)) {
      throw std::system_error(static_cast<int>(GetLastError()),
                              std::system_category(),
                              "cannot replace document file");
    }
  } catch (...) {
    if (file != INVALID_HANDLE_VALUE) {
      CloseHandle(file);
    }
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    throw;
  }
#else
  int file = -1;
  for (int attempt = 0; attempt < 100; ++attempt) {
    temporary = TemporaryPath(path);
    file = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (file >= 0) {
      break;
    }
    if (errno != EEXIST) {
      throw std::system_error(errno, std::generic_category(),
                              "cannot create temporary document file");
    }
  }
  if (file < 0) {
    throw std::runtime_error("cannot allocate temporary document file");
  }
  try {
    std::size_t offset = 0;
    while (offset < content.size()) {
      const auto count =
          write(file, content.data() + offset, content.size() - offset);
      if (count < 0 && errno == EINTR) {
        continue;
      }
      if (count <= 0) {
        throw std::system_error(errno, std::generic_category(),
                                "cannot write document file");
      }
      offset += static_cast<std::size_t>(count);
    }
    if (fsync(file) != 0) {
      throw std::system_error(errno, std::generic_category(),
                              "cannot flush document file");
    }
    if (close(file) != 0) {
      file = -1;
      throw std::system_error(errno, std::generic_category(),
                              "cannot close document file");
    }
    file = -1;
    if (replace) {
      std::filesystem::rename(temporary, path);
    } else {
      if (link(temporary.c_str(), path.c_str()) != 0) {
        throw std::system_error(errno, std::generic_category(),
                                "cannot create trajectory file");
      }
      if (unlink(temporary.c_str()) != 0) {
        std::cerr << "Could not remove temporary trajectory file: " << temporary
                  << ": "
                  << std::error_code(errno, std::generic_category()).message()
                  << '\n';
      }
    }
  } catch (...) {
    if (file >= 0) {
      close(file);
    }
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    throw;
  }
#endif
}

}  // namespace choreo::util
