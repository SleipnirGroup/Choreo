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

class SerializedDocument {
 public:
  std::string project;
  std::map<std::string, std::string> trajectories;
  std::string variables;
};

class DocumentFiles {
 public:
  std::filesystem::path project;
  std::map<std::string, std::filesystem::path> trajectories;
  std::filesystem::path variables;
};

// Existing files may not be rebound within one project lifetime.
bool CompatibleDocumentFiles(const DocumentFiles& current,
                             const DocumentFiles& updated);
bool HasTrajectoryExtension(const std::filesystem::path& path);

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

struct SaveSet {
  bool project = false;
  bool variables = false;
  std::set<std::string> trajectories;
  std::set<std::string> newTrajectories;
};

std::filesystem::path ResolveVariablesFile(
    const std::filesystem::path& projectFile, const std::string& relativePath);
void ValidateDocumentFiles(const DocumentFiles& files);
SerializedDocument SerializeDocument(const DocumentContent& document);
SerializedDocument SerializeDocument(const Document& document);
DocumentContent DeserializeDocument(const SerializedDocument& serialized);
// Discover the variables file and adjacent .traj files for a project.
DocumentFiles DiscoverDocumentFiles(const std::filesystem::path& project);
SerializedDocument ReadDocumentFiles(const DocumentFiles& files);
SaveResult SaveSerializedFiles(
    const DocumentFiles& files, const SerializedDocument& serialized,
    const std::set<std::string>& newTrajectories = {});
SaveResult SaveSerializedSet(const DocumentFiles& files,
                             const SerializedDocument& serialized,
                             const SaveSet& saveSet);
// Trajectory writes are deferred when either selected input file fails.
// Both project and variables must be selected when saving trajectories.
SaveResult SaveRelatedSet(const DocumentFiles& files,
                          const SerializedDocument& serialized,
                          const SaveSet& saveSet);
void SaveNewTrajectoryFile(const std::filesystem::path& path,
                           const std::string& content);
void WriteDocumentFileAtomically(const std::filesystem::path& path,
                                 const std::string& content);

// Dirty queries may run concurrently; mutations must not overlap other access.
class DocumentPersistence {
 public:
  bool IsProjectDirty(const std::shared_ptr<const Document>& snapshot) const;
  bool IsVariablesDirty(const std::shared_ptr<const Document>& snapshot) const;
  bool IsTrajectoryFileDirty(const std::shared_ptr<const Document>& snapshot,
                             const std::string& id) const;
  void MarkSaved(SerializedDocument serialized, const SaveResult& result);
  void MarkSaved(SerializedDocument serialized, const SaveSet& saveSet,
                 const SaveResult& result);
  void ResetSaved(const SerializedDocument& serialized);
  void ClearSaved();
  void ForgetSavedTrajectory(const std::string& id) noexcept;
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
