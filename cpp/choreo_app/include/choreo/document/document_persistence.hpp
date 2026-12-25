// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>

#include <wpi/util/json.hpp>

#include "choreo/document/document_content.hpp"

namespace choreo::document {
class Document;
}

namespace choreo::document::persistence {

// Serialized project JSON, trajectory JSON by UUID, and variables source.
class SerializedDocument {
 public:
  std::string project;
  std::map<std::string, std::string> trajectories;
  std::string variables;
};

// Paths for the project, variables, and trajectories keyed by UUID.
class DocumentFiles {
 public:
  std::filesystem::path project;
  std::map<std::string, std::filesystem::path> trajectories;
  std::filesystem::path variables;
};

// Compare project and variables paths and paths for shared trajectory IDs;
// trajectory IDs may be added or removed.
bool CompatibleDocumentFiles(const DocumentFiles& current,
                             const DocumentFiles& updated);
// Match the .traj extension without regard to case.
bool HasTrajectoryExtension(const std::filesystem::path& path);

// Per-file errors from an attempted save; absent errors indicate success.
class SaveResult {
 public:
  std::optional<std::string> projectError;
  std::map<std::string, std::string> trajectoryErrors;
  std::optional<std::string> variablesError;
  // Subset of trajectoryErrors whose files were not attempted.
  std::set<std::string> trajectoriesNotAttempted;

  bool Success() const {
    return !projectError && !variablesError && trajectoryErrors.empty();
  }
};

// Files selected for a save. New trajectories must also be selected and are
// created without replacing an existing path.
struct SaveSet {
  bool project = false;
  bool variables = false;
  std::set<std::string> trajectories;
  std::set<std::string> newTrajectories;
};

// Resolve a relative .chex path inside the project directory, rejecting paths
// that escape it after canonicalization.
std::filesystem::path ResolveVariablesFile(
    const std::filesystem::path& projectFile, const std::string& relativePath);
// Reject empty or aliased project, variables, and trajectory paths.
void ValidateDocumentFiles(const DocumentFiles& files);
// Serialize editable content as project/trajectory JSON and variables source.
SerializedDocument SerializeDocument(const DocumentContent& document);
// Serialize a snapshot with evaluated project and trajectory values.
SerializedDocument SerializeDocument(const Document& document);
// Parse project and trajectory JSON and check that map keys match UUIDs.
DocumentContent DeserializeDocument(const SerializedDocument& serialized);
// Discover the variables file and adjacent .traj files, rejecting empty or
// duplicate trajectory UUIDs and aliased paths.
DocumentFiles DiscoverDocumentFiles(const std::filesystem::path& project);
// Read the supplied file set and verify the variables path matches the project.
SerializedDocument ReadDocumentFiles(const DocumentFiles& files);
// Validate the full set and save every file, collecting per-file write errors.
SaveResult SaveSerializedFiles(
    const DocumentFiles& files, const SerializedDocument& serialized,
    const std::set<std::string>& newTrajectories = {});
// Validate the full set before writing only selected files. Attempt variables,
// project, and trajectories independently and return their write errors.
SaveResult SaveSerializedSet(const DocumentFiles& files,
                             const SerializedDocument& serialized,
                             const SaveSet& saveSet);
// Atomically create a new trajectory file without replacing an existing path.
void SaveNewTrajectoryFile(const std::filesystem::path& path,
                           const std::string& content);
// Delete a regular .traj file; treat a missing file as already deleted.
void DeleteTrajectoryFileIfPresent(const std::filesystem::path& path);
// Atomically write or replace a document file.
void WriteDocumentFileAtomically(const std::filesystem::path& path,
                                 const std::string& content);

// Track saved file contents and compare them with in-memory snapshots.
// Dirty queries may run concurrently; mutations must not overlap other access.
class DocumentPersistence {
 public:
  // Compare materialized project JSON with its saved baseline.
  bool IsProjectDirty(const std::shared_ptr<const Document>& snapshot) const;
  // Compare variables source text with its saved baseline.
  bool IsVariablesDirty(const std::shared_ptr<const Document>& snapshot) const;
  // Compare a materialized trajectory and its presence with its saved baseline.
  bool IsTrajectoryFileDirty(const std::shared_ptr<const Document>& snapshot,
                             const std::string& id) const;
  // Apply outcomes for the project, variables, and every serialized trajectory.
  void MarkSaved(SerializedDocument serialized, const SaveResult& result);
  // Update successful selected baselines, clear failed attempted baselines, and
  // retain unselected or unattempted trajectory baselines.
  void MarkSaved(SerializedDocument serialized, const SaveSet& saveSet,
                 const SaveResult& result);
  // Replace every saved baseline with the supplied serialized content.
  void ResetSaved(const SerializedDocument& serialized);
  // Clear all baselines and cached serialization and dirty results.
  void ClearSaved();
  // Remove a trajectory baseline and its cached dirty result.
  void ForgetSavedTrajectory(const std::string& id) noexcept;
  // Serialize and save a snapshot, apply its per-file outcomes, and return
  // them.
  SaveResult SaveFiles(const std::shared_ptr<const Document>& snapshot,
                       const DocumentFiles& files,
                       const std::set<std::string>& newTrajectories = {});

 private:
  struct SavedFile {
    explicit SavedFile(std::string content);
    const wpi::util::json& Parsed() const;

    std::string content;
    mutable std::optional<wpi::util::json> parsed;
  };

  void ObserveSnapshot(const std::shared_ptr<const Document>& snapshot) const;

  std::optional<SavedFile> savedProject_;
  std::optional<std::string> savedVariables_;
  std::map<std::string, SavedFile> savedTrajectories_;
  std::shared_ptr<const Document> serializedSnapshot_;
  std::optional<SerializedDocument> serializedSnapshotFiles_;
  std::shared_ptr<std::mutex> dirtyMutex_ = std::make_shared<std::mutex>();
  mutable std::shared_ptr<const Document> dirtySnapshot_;
  mutable std::optional<bool> projectDirty_;
  mutable std::map<std::string, bool> trajectoryDirty_;
};

}  // namespace choreo::document::persistence
