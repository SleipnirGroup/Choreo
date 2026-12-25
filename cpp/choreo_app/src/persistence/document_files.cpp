// Copyright (c) Choreo contributors

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "choreo/document/document_persistence.hpp"
#include "choreo/document/evaluation.hpp"
#include "choreo/document/store.hpp"
#include "choreo/util/atomic_file.hpp"
#include "file_save.hpp"

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace choreo::document::persistence {
namespace {

// Compare lexically normalized absolute paths, case-insensitively on Windows.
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

// Compare the evaluated trajectory values, including their absence.
bool SameTrajectoryValues(const Document& left, const Document& right,
                          const std::string& id) {
  const auto* a = left.evaluation.trajectoryValues.find(id);
  const auto* b = right.evaluation.trajectoryValues.find(id);
  return a && b ? *a == *b : a == b;
}

// Return the filesystem identity of an existing path when it can be read.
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

// Reject empty paths and duplicate normalized paths or existing file
// identities.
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

// Read the entire file as bytes and report open or read failures.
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

// Compare contents only for a regular file with exactly one hard link.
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

// Check that selected trajectories are serialized and new IDs are selected.
void ValidateSaveSet(const SerializedDocument& serialized,
                     const SaveSet& saveSet) {
  for (const auto& id : saveSet.trajectories) {
    if (!serialized.trajectories.contains(id)) {
      throw std::invalid_argument("missing serialized trajectory: " + id);
    }
  }
  for (const auto& id : saveSet.newTrajectories) {
    if (!saveSet.trajectories.contains(id)) {
      throw std::invalid_argument("new trajectory is not selected: " + id);
    }
  }
}

}  // namespace

bool CompatibleDocumentFiles(const DocumentFiles& current,
                             const DocumentFiles& updated) {
  if (current.project != updated.project ||
      current.variables != updated.variables) {
    return false;
  }
  for (const auto& [id, path] : current.trajectories) {
    const auto found = updated.trajectories.find(id);
    if (found != updated.trajectories.end() && found->second != path) {
      return false;
    }
  }
  return true;
}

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

void DeleteTrajectoryFileIfPresent(const std::filesystem::path& path) {
  if (path.empty() || !HasTrajectoryExtension(path)) {
    throw std::invalid_argument("trajectory file must use a .traj extension");
  }
  std::error_code error;
  const auto status = std::filesystem::symlink_status(path, error);
  if (error == std::errc::no_such_file_or_directory ||
      status.type() == std::filesystem::file_type::not_found) {
    return;
  }
  if (error) {
    throw std::system_error(error, "cannot inspect trajectory file");
  }
  if (!std::filesystem::is_regular_file(status)) {
    throw std::invalid_argument("trajectory path is not a regular file");
  }
  std::filesystem::remove(path, error);
  if (error && error != std::errc::no_such_file_or_directory) {
    throw std::system_error(error, "cannot delete trajectory file");
  }
}

void WriteDocumentFileAtomically(const std::filesystem::path& path,
                                 const std::string& content) {
  choreo::util::WriteFileAtomically(path, content);
}

SerializedDocument SerializeDocument(const DocumentContent& document) {
  SerializedDocument result{wpi::util::json{document.project}.to_string(),
                            {},
                            document.variablesSource};
  for (const auto& [id, trajectory] : document.trajectories) {
    if (id != trajectory.uuid) {
      throw std::invalid_argument("trajectory key does not match UUID");
    }
    result.trajectories.emplace(id, wpi::util::json{trajectory}.to_string());
  }
  return result;
}

SerializedDocument SerializeDocument(const Document& document) {
  SerializedDocument result{
      wpi::util::json{evaluation::MaterializeProject(document)}.to_string(),
      {},
      document.variablesSource};
  for (const auto& [id, trajectory] : document.trajectories) {
    if (id != trajectory.uuid) {
      throw std::invalid_argument("trajectory key does not match UUID");
    }
    result.trajectories.emplace(
        id, wpi::util::json{evaluation::MaterializeTrajectory(document, id)}
                .to_string());
  }
  return result;
}

DocumentContent DeserializeDocument(const SerializedDocument& serialized) {
  DocumentContent result;
  result.project =
      wpi::util::json::parse_or_throw(serialized.project).get<Project>();
  result.variablesSource = serialized.variables;
  for (const auto& [id, content] : serialized.trajectories) {
    auto trajectory =
        wpi::util::json::parse_or_throw(content).get<Trajectory>();
    if (id != trajectory.uuid) {
      throw std::invalid_argument("trajectory key does not match UUID");
    }
    result.trajectories = result.trajectories.set(id, std::move(trajectory));
  }
  return result;
}

DocumentPersistence::SavedFile::SavedFile(std::string content)
    : content{std::move(content)} {}

// Parse saved JSON on first comparison and reuse the parsed value.
const wpi::util::json& DocumentPersistence::SavedFile::Parsed() const {
  if (!parsed) {
    parsed = wpi::util::json::parse_or_throw(content);
  }
  return *parsed;
}

// Switch the dirty-query cache to a snapshot, retaining trajectory entries
// whose trajectory object and evaluated values are unchanged.
void DocumentPersistence::ObserveSnapshot(
    const std::shared_ptr<const Document>& snapshot) const {
  if (!snapshot) {
    throw std::invalid_argument("document snapshot cannot be empty");
  }
  if (snapshot == dirtySnapshot_) {
    return;
  }
  projectDirty_.reset();
  for (auto it = trajectoryDirty_.begin(); it != trajectoryDirty_.end();) {
    if (!dirtySnapshot_ ||
        dirtySnapshot_->trajectories.find(it->first) !=
            snapshot->trajectories.find(it->first) ||
        !SameTrajectoryValues(*dirtySnapshot_, *snapshot, it->first)) {
      it = trajectoryDirty_.erase(it);
    } else {
      ++it;
    }
  }
  dirtySnapshot_ = snapshot;
}

bool DocumentPersistence::IsProjectDirty(
    const std::shared_ptr<const Document>& snapshot) const {
  const std::lock_guard lock{*dirtyMutex_};
  ObserveSnapshot(snapshot);
  if (!projectDirty_) {
    projectDirty_ =
        !savedProject_ ||
        wpi::util::json::parse_or_throw(
            wpi::util::json{evaluation::MaterializeProject(*snapshot)}
                .to_string()) != savedProject_->Parsed();
  }
  return *projectDirty_;
}

bool DocumentPersistence::IsVariablesDirty(
    const std::shared_ptr<const Document>& snapshot) const {
  if (!snapshot) {
    throw std::invalid_argument("document snapshot cannot be empty");
  }
  return !savedVariables_ || *savedVariables_ != snapshot->variablesSource;
}

bool DocumentPersistence::IsTrajectoryFileDirty(
    const std::shared_ptr<const Document>& snapshot,
    const std::string& id) const {
  const std::lock_guard lock{*dirtyMutex_};
  ObserveSnapshot(snapshot);
  if (const auto cached = trajectoryDirty_.find(id);
      cached != trajectoryDirty_.end()) {
    return cached->second;
  }
  const auto* trajectory = snapshot->trajectories.find(id);
  const auto saved = savedTrajectories_.find(id);
  if (!trajectory && saved == savedTrajectories_.end()) {
    return false;
  }
  bool dirty;
  if (!trajectory || saved == savedTrajectories_.end()) {
    dirty = trajectory || saved != savedTrajectories_.end();
  } else {
    dirty =
        wpi::util::json::parse_or_throw(
            wpi::util::json{evaluation::MaterializeTrajectory(*snapshot, id)}
                .to_string()) != saved->second.Parsed();
  }
  trajectoryDirty_.emplace(id, dirty);
  return dirty;
}

void DocumentPersistence::MarkSaved(SerializedDocument serialized,
                                    const SaveResult& result) {
  SaveSet saveSet;
  saveSet.project = true;
  saveSet.variables = true;
  for (const auto& [id, content] : serialized.trajectories) {
    saveSet.trajectories.insert(id);
  }
  MarkSaved(std::move(serialized), saveSet, result);
}

void DocumentPersistence::MarkSaved(SerializedDocument serialized,
                                    const SaveSet& saveSet,
                                    const SaveResult& result) {
  ValidateSaveSet(serialized, saveSet);
  if ((!saveSet.project && result.projectError) ||
      (!saveSet.variables && result.variablesError)) {
    throw std::invalid_argument("save result includes an unselected file");
  }
  for (const auto& [id, error] : result.trajectoryErrors) {
    if (!saveSet.trajectories.contains(id)) {
      throw std::invalid_argument(
          "save result includes an unselected trajectory: " + id);
    }
  }
  for (const auto& id : result.trajectoriesNotAttempted) {
    if (!result.trajectoryErrors.contains(id)) {
      throw std::invalid_argument(
          "unattempted trajectory must have a save error: " + id);
    }
  }
  if (saveSet.project) {
    projectDirty_.reset();
    if (result.projectError) {
      savedProject_.reset();
    } else {
      savedProject_.emplace(std::move(serialized.project));
    }
  }
  if (saveSet.variables) {
    if (result.variablesError) {
      savedVariables_.reset();
    } else {
      savedVariables_ = std::move(serialized.variables);
    }
  }
  for (const auto& id : saveSet.trajectories) {
    trajectoryDirty_.erase(id);
    if (result.trajectoriesNotAttempted.contains(id)) {
      continue;
    } else if (result.trajectoryErrors.contains(id)) {
      savedTrajectories_.erase(id);
    } else {
      savedTrajectories_.insert_or_assign(
          id, SavedFile{std::move(serialized.trajectories.at(id))});
    }
  }
}

void DocumentPersistence::ResetSaved(const SerializedDocument& serialized) {
  std::optional<SavedFile> project{std::in_place, serialized.project};
  std::optional<std::string> variables{serialized.variables};
  std::map<std::string, SavedFile> trajectories;
  for (const auto& [id, content] : serialized.trajectories) {
    trajectories.emplace(id, SavedFile{content});
  }
  savedProject_.swap(project);
  savedVariables_.swap(variables);
  savedTrajectories_.swap(trajectories);
  projectDirty_.reset();
  trajectoryDirty_.clear();
}

void DocumentPersistence::ClearSaved() {
  savedProject_.reset();
  savedVariables_.reset();
  savedTrajectories_.clear();
  serializedSnapshot_.reset();
  serializedSnapshotFiles_.reset();
  dirtySnapshot_.reset();
  projectDirty_.reset();
  trajectoryDirty_.clear();
}

void DocumentPersistence::ForgetSavedTrajectory(
    const std::string& id) noexcept {
  savedTrajectories_.erase(id);
  trajectoryDirty_.erase(id);
}

SaveResult SaveSerializedFiles(const DocumentFiles& files,
                               const SerializedDocument& serialized,
                               const std::set<std::string>& newTrajectories) {
  SaveSet saveSet;
  saveSet.project = true;
  saveSet.variables = true;
  saveSet.newTrajectories = newTrajectories;
  for (const auto& [id, content] : serialized.trajectories) {
    saveSet.trajectories.insert(id);
  }
  return SaveSerializedSet(files, serialized, saveSet);
}

namespace detail {

void ValidateSerializedSet(const DocumentFiles& files,
                           const SerializedDocument& serialized,
                           const SaveSet& saveSet) {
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
  ValidateSaveSet(serialized, saveSet);
}

void SaveFile(const std::filesystem::path& path, const std::string& content,
              FileSaveMode mode) {
  if (mode == FileSaveMode::require_existing &&
      !std::filesystem::exists(path)) {
    throw std::runtime_error("variables file is missing: " + path.string());
  }
  const bool exclusive = mode == FileSaveMode::exclusive_create;
  if (exclusive || !AlreadyContains(path, content)) {
    choreo::util::WriteFileAtomically(path, content, !exclusive);
  }
}

}  // namespace detail

namespace {

// Attempt selected writes in variables, project, then trajectory order;
// collect each standard exception without skipping subsequent files.
SaveResult WriteSerializedSet(const DocumentFiles& files,
                              const SerializedDocument& serialized,
                              const SaveSet& saveSet) {
  SaveResult result;
  if (saveSet.variables) {
    try {
      detail::SaveFile(files.variables, serialized.variables,
                       detail::FileSaveMode::require_existing);
    } catch (const std::exception& error) {
      result.variablesError = error.what();
    }
  }
  if (saveSet.project) {
    try {
      detail::SaveFile(files.project, serialized.project,
                       detail::FileSaveMode::replace);
    } catch (const std::exception& error) {
      result.projectError = error.what();
    }
  }
  for (const auto& id : saveSet.trajectories) {
    try {
      const auto& path = files.trajectories.at(id);
      const auto& content = serialized.trajectories.at(id);
      const bool isNew = saveSet.newTrajectories.contains(id);
      detail::SaveFile(path, content,
                       isNew ? detail::FileSaveMode::exclusive_create
                             : detail::FileSaveMode::replace);
    } catch (const std::exception& error) {
      result.trajectoryErrors.emplace(id, error.what());
    }
  }
  return result;
}

}  // namespace

SaveResult SaveSerializedSet(const DocumentFiles& files,
                             const SerializedDocument& serialized,
                             const SaveSet& saveSet) {
  detail::ValidateSerializedSet(files, serialized, saveSet);
  return WriteSerializedSet(files, serialized, saveSet);
}

// Reuse cached serialization for the same snapshot or unchanged trajectory
// values, write the complete file set, and update baselines from the outcomes.
SaveResult DocumentPersistence::SaveFiles(
    const std::shared_ptr<const Document>& snapshot, const DocumentFiles& files,
    const std::set<std::string>& newTrajectories) {
  if (!snapshot) {
    throw std::invalid_argument("document snapshot cannot be empty");
  }
  SerializedDocument serialized;
  if (snapshot == serializedSnapshot_ && serializedSnapshotFiles_) {
    serialized = *serializedSnapshotFiles_;
  } else {
    serialized.project =
        wpi::util::json{evaluation::MaterializeProject(*snapshot)}.to_string();
    serialized.variables = snapshot->variablesSource;
    for (const auto& [id, trajectory] : snapshot->trajectories) {
      if (id != trajectory.uuid) {
        throw std::invalid_argument("trajectory key does not match UUID");
      }
      if (serializedSnapshot_ && serializedSnapshotFiles_ &&
          serializedSnapshot_->trajectories.find(id) == &trajectory &&
          SameTrajectoryValues(*serializedSnapshot_, *snapshot, id)) {
        serialized.trajectories.emplace(
            id, serializedSnapshotFiles_->trajectories.at(id));
      } else {
        serialized.trajectories.emplace(
            id,
            wpi::util::json{evaluation::MaterializeTrajectory(*snapshot, id)}
                .to_string());
      }
    }
  }
  serializedSnapshot_ = snapshot;
  serializedSnapshotFiles_ = serialized;
  auto result = SaveSerializedFiles(files, serialized, newTrajectories);
  MarkSaved(std::move(serialized), result);
  return result;
}

void ValidateDocumentFiles(const DocumentFiles& files) {
  ValidatePaths(files);
}

bool HasTrajectoryExtension(const std::filesystem::path& path) {
  auto extension = path.extension().string();
  std::transform(
      extension.begin(), extension.end(), extension.begin(),
      [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return extension == ".traj";
}

DocumentFiles DiscoverDocumentFiles(const std::filesystem::path& projectFile) {
  const auto project =
      wpi::util::json::parse_or_throw(ReadFile(projectFile)).get<Project>();
  DocumentFiles files;
  files.project = projectFile;
  files.variables = ResolveVariablesFile(projectFile, project.variablesFile);
  const auto directory = projectFile.parent_path().empty()
                             ? std::filesystem::path{"."}
                             : projectFile.parent_path();
  for (const auto& entry : std::filesystem::directory_iterator{directory}) {
    if (!HasTrajectoryExtension(entry.path())) {
      continue;
    }
    const auto trajectory =
        wpi::util::json::parse_or_throw(ReadFile(entry.path()))
            .get<Trajectory>();
    if (trajectory.uuid.empty() ||
        !files.trajectories.emplace(trajectory.uuid, entry.path()).second) {
      throw std::invalid_argument("trajectory UUID is empty or duplicated: " +
                                  entry.path().string());
    }
  }
  ValidatePaths(files);
  return files;
}

SerializedDocument ReadDocumentFiles(const DocumentFiles& files) {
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
  return serialized;
}

}  // namespace choreo::document::persistence
