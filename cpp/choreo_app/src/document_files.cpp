// Copyright (c) Choreo contributors

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "choreo/document/document_store.hpp"
#include "choreo/util/atomic_file.hpp"

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace choreo::document {
namespace {

bool SameAbsolutePath(const std::filesystem::path& left,
                      const std::filesystem::path& right) {
  const auto leftPath = std::filesystem::absolute(left).lexically_normal();
  const auto rightPath = std::filesystem::absolute(right).lexically_normal();
#if defined(_WIN32)
  return CompareStringOrdinal(leftPath.c_str(), -1, rightPath.c_str(), -1,
                              TRUE) == CSTR_EQUAL;
#else
  return leftPath == rightPath;
#endif
}

struct PathLess {
  bool operator()(const std::filesystem::path& left,
                  const std::filesystem::path& right) const {
#if defined(_WIN32)
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) ==
           CSTR_LESS_THAN;
#else
    return left < right;
#endif
  }
};

using FileIdentity = std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>;

std::optional<FileIdentity> Identity(const std::filesystem::path& path) {
#if defined(_WIN32)
  const auto handle = CreateFileW(
      path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }
  BY_HANDLE_FILE_INFORMATION info{};
  const bool success = GetFileInformationByHandle(handle, &info) != 0;
  CloseHandle(handle);
  if (!success) {
    return std::nullopt;
  }
  return FileIdentity{info.dwVolumeSerialNumber, info.nFileIndexHigh,
                      info.nFileIndexLow};
#else
  struct stat info {};
  if (stat(path.c_str(), &info) != 0) {
    return std::nullopt;
  }
  return FileIdentity{static_cast<std::uint64_t>(info.st_dev),
                      static_cast<std::uint64_t>(info.st_ino), 0};
#endif
}

void ValidatePaths(const DocumentFiles& files) {
  std::vector<std::filesystem::path> paths{files.project, files.variables};
  for (const auto& [id, path] : files.trajectories) {
    paths.push_back(path);
  }
  std::set<std::filesystem::path, PathLess> absolutePaths;
  std::set<FileIdentity> identities;
  std::vector<std::filesystem::path> previous;
  std::vector<std::filesystem::path> unknown;
  for (const auto& path : paths) {
    if (path.empty()) {
      throw std::invalid_argument("document path cannot be empty");
    }
    if (!absolutePaths
             .insert(std::filesystem::absolute(path).lexically_normal())
             .second) {
      throw std::invalid_argument("document files cannot share a path");
    }
    const auto identity = Identity(path);
    if (identity && !identities.insert(*identity).second) {
      throw std::invalid_argument("document files cannot share a path");
    }
    std::error_code statusError;
    const bool exists = std::filesystem::exists(path, statusError);
    const bool needsFallback = !identity && (exists || statusError);
    // Retain equivalent() as a fallback when file identity is unavailable.
    const auto& candidates = needsFallback ? previous : unknown;
    for (const auto& candidate : candidates) {
      std::error_code error;
      if (std::filesystem::equivalent(path, candidate, error) && !error) {
        throw std::invalid_argument("document files cannot share a path");
      }
    }
    if (needsFallback) {
      unknown.push_back(path);
    }
    previous.push_back(path);
  }
}

std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream input{path, std::ios::binary};
  if (!input) {
    throw std::runtime_error("cannot open document file: " + path.string());
  }
  std::string result{std::istreambuf_iterator<char>{input},
                     std::istreambuf_iterator<char>{}};
  if (input.bad()) {
    throw std::runtime_error("cannot read document file: " + path.string());
  }
  return result;
}

bool AlreadyContains(const std::filesystem::path& path,
                     const std::string& content) {
  // Skipping a write cannot detect replacement-permission failures, and, like
  // other unlocked filesystem operations, can race with external edits.
  std::error_code error;
  // Atomic replacement detaches links, even when their contents are unchanged.
  if (!std::filesystem::is_regular_file(
          std::filesystem::symlink_status(path, error)) ||
      error || std::filesystem::hard_link_count(path, error) != 1 || error ||
      std::filesystem::file_size(path, error) != content.size() || error) {
    return false;
  }
  std::ifstream input{path, std::ios::binary};
  if (!input) {
    return false;
  }
  std::array<char, 8192> buffer;
  std::size_t offset = 0;
  while (offset < content.size()) {
    const auto count = std::min(buffer.size(), content.size() - offset);
    input.read(buffer.data(), static_cast<std::streamsize>(count));
    if (input.gcount() != static_cast<std::streamsize>(count) ||
        !std::equal(buffer.data(), buffer.data() + count,
                    content.data() + offset)) {
      return false;
    }
    offset += count;
  }
  return input.peek() == std::char_traits<char>::eof() && !input.bad();
}

}  // namespace

std::filesystem::path ResolveVariablesFile(
    const std::filesystem::path& projectFile, const std::string& relativePath) {
  const auto path = std::filesystem::u8path(relativePath);
  if (path.empty() || path.is_absolute() || path.has_root_name() ||
      path.extension() != ".chex") {
    throw std::invalid_argument("variables file must be a relative .chex path");
  }
  const auto root = std::filesystem::canonical(
      std::filesystem::absolute(projectFile).parent_path());
  const auto resolved = std::filesystem::weakly_canonical(root / path);
  const auto relative = resolved.lexically_relative(root);
  if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
    throw std::invalid_argument("variables file escapes the project directory");
  }
  return resolved;
}

void SaveNewTrajectoryFile(const std::filesystem::path& path,
                           const std::string& content) {
  choreo::util::WriteFileAtomically(path, content, false);
}

void WriteDocumentFileAtomically(const std::filesystem::path& path,
                                 const std::string& content) {
  choreo::util::WriteFileAtomically(path, content);
}

SaveResult SaveSerializedFiles(const DocumentFiles& files,
                               const SerializedDocument& serialized,
                               const std::set<std::string>& newTrajectories) {
  ValidatePaths(files);
  const auto project =
      wpi::util::json::parse_or_throw(serialized.project).get<Project>();
  if (!SameAbsolutePath(
          std::filesystem::weakly_canonical(files.variables),
          ResolveVariablesFile(files.project, project.variablesFile))) {
    throw std::invalid_argument("variables path does not match project");
  }
  if (serialized.trajectories.size() != files.trajectories.size()) {
    throw std::invalid_argument(
        "trajectory paths do not match document trajectories");
  }
  for (const auto& [id, content] : serialized.trajectories) {
    if (!files.trajectories.contains(id)) {
      throw std::invalid_argument("missing trajectory path: " + id);
    }
  }
  SaveResult result;
  try {
    if (!std::filesystem::exists(files.variables)) {
      throw std::runtime_error("variables file is missing: " +
                               files.variables.string());
    }
    if (!AlreadyContains(files.variables, serialized.variables)) {
      choreo::util::WriteFileAtomically(files.variables, serialized.variables);
    }
  } catch (const std::exception& error) {
    result.variablesError = error.what();
  }
  try {
    if (!AlreadyContains(files.project, serialized.project)) {
      choreo::util::WriteFileAtomically(files.project, serialized.project);
    }
  } catch (const std::exception& error) {
    result.projectError = error.what();
  }
  for (const auto& [id, content] : serialized.trajectories) {
    try {
      const auto& path = files.trajectories.at(id);
      const bool isNew = newTrajectories.contains(id);
      if (isNew || !AlreadyContains(path, content)) {
        choreo::util::WriteFileAtomically(path, content, !isNew);
      }
    } catch (const std::exception& error) {
      result.trajectoryErrors.emplace(id, error.what());
    }
  }
  return result;
}

SaveResult DocumentStore::SaveFiles(
    const DocumentFiles& files, const std::set<std::string>& newTrajectories) {
  const auto snapshot = Snapshot();
  SerializedDocument serialized;
  if (snapshot == serializedSnapshot_ && serializedSnapshotFiles_) {
    serialized = *serializedSnapshotFiles_;
  } else {
    serialized.project = wpi::util::json{snapshot->project}.to_string();
    serialized.variables = snapshot->variablesSource;
    for (const auto& [id, trajectory] : snapshot->trajectories) {
      if (id != trajectory.uuid) {
        throw std::invalid_argument("trajectory key does not match UUID");
      }
      if (serializedSnapshot_ && serializedSnapshotFiles_ &&
          serializedSnapshot_->trajectories.find(id) == &trajectory) {
        serialized.trajectories.emplace(
            id, serializedSnapshotFiles_->trajectories.at(id));
      } else {
        serialized.trajectories.emplace(
            id, wpi::util::json{trajectory}.to_string());
      }
    }
  }
  serializedSnapshot_ = snapshot;
  serializedSnapshotFiles_ = serialized;
  auto result = SaveSerializedFiles(files, serialized, newTrajectories);
  MarkSaved(std::move(serialized), result);
  return result;
}

void DocumentStore::ReloadFiles(const DocumentFiles& files) {
  ValidatePaths(files);
  SerializedDocument serialized{ReadFile(files.project), {}};
  const auto project =
      wpi::util::json::parse_or_throw(serialized.project).get<Project>();
  const auto variablesFile =
      ResolveVariablesFile(files.project, project.variablesFile);
  if (!SameAbsolutePath(std::filesystem::weakly_canonical(files.variables),
                        variablesFile)) {
    throw std::invalid_argument("variables path does not match project");
  }
  serialized.variables = ReadFile(variablesFile);
  for (const auto& [id, path] : files.trajectories) {
    serialized.trajectories.emplace(id, ReadFile(path));
  }
  Reload(serialized);
}

}  // namespace choreo::document
