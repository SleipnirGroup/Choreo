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

class SaveResult {
 public:
  std::optional<std::string> projectError;
  std::map<std::string, std::string> trajectoryErrors;
  std::optional<std::string> variablesError;

  bool Success() const {
    return !projectError && !variablesError && trajectoryErrors.empty();
  }
};

std::filesystem::path ResolveVariablesFile(
    const std::filesystem::path& projectFile, const std::string& relativePath);
SerializedDocument SerializeDocument(const DocumentContent& document);
SerializedDocument SerializeDocument(const Document& document);
DocumentContent DeserializeDocument(const SerializedDocument& serialized);
SerializedDocument ReadDocumentFiles(const DocumentFiles& files);
SaveResult SaveSerializedFiles(
    const DocumentFiles& files, const SerializedDocument& serialized,
    const std::set<std::string>& newTrajectories = {});
void SaveNewTrajectoryFile(const std::filesystem::path& path,
                           const std::string& content);
void WriteDocumentFileAtomically(const std::filesystem::path& path,
                                 const std::string& content);

// Dirty queries may run concurrently; serialize mutations with other access.
class DocumentPersistence {
 public:
  bool IsProjectDirty(const std::shared_ptr<const Document>& snapshot) const;
  bool IsVariablesDirty(const std::shared_ptr<const Document>& snapshot) const;
  bool IsTrajectoryFileDirty(const std::shared_ptr<const Document>& snapshot,
                             const std::string& id) const;
  void MarkSaved(SerializedDocument serialized, const SaveResult& result);
  void ResetSaved(const SerializedDocument& serialized);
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
