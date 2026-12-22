// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/history.hpp"

namespace choreo::document {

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
SerializedDocument SerializeDocument(const Document& document);
SaveResult SaveSerializedFiles(
    const DocumentFiles& files, const SerializedDocument& serialized,
    const std::set<std::string>& newTrajectories = {});
void SaveNewTrajectoryFile(const std::filesystem::path& path,
                           const std::string& content);
void WriteDocumentFileAtomically(const std::filesystem::path& path,
                                 const std::string& content);

class DocumentStore {
 public:
  using Listener =
      std::function<void(std::shared_ptr<const Document>, std::uint64_t)>;
  using ListenerId = std::uint64_t;

  explicit DocumentStore(Document document, std::size_t historyLimit = 100);

  std::shared_ptr<const Document> Snapshot() const;
  std::uint64_t Revision() const;
  bool CanUndo() const;
  bool CanRedo() const;
  std::shared_ptr<const Document> UndoSnapshot() const;
  std::shared_ptr<const Document> RedoSnapshot() const;
  bool IsProjectDirty() const;
  bool IsVariablesDirty() const;
  // Compares evaluated parameters with the generation snapshot, not the file.
  bool IsTrajectoryDirty(const std::string& id) const;
  bool IsTrajectoryConfigDirty(const std::string& id) const;
  bool AreTrajectoryGenerationInputsDirty(const std::string& id) const;
  bool IsTrajectoryFileDirty(const std::string& id) const;
  ListenerId Subscribe(Listener listener);
  void Unsubscribe(ListenerId id);
  std::vector<std::exception_ptr> TakeNotificationErrors();
  void Commit(Document document);
  void Commit(Document document, std::uint64_t expectedRevision);
  void CommitGeneratedTrajectory(Trajectory trajectory,
                                 std::uint64_t expectedRevision);
  void UpdateVariables(std::string source);
  bool Undo();
  bool Redo();
  SerializedDocument Serialize() const;
  void MarkSaved(SerializedDocument serialized, const SaveResult& result);
  void Reload(const SerializedDocument& serialized);
  SaveResult SaveFiles(const DocumentFiles& files,
                       const std::set<std::string>& newTrajectories = {});
  void ReloadFiles(const DocumentFiles& files);

 private:
  struct SavedFile {
    explicit SavedFile(std::string content);
    const wpi::util::json& Parsed() const;

    std::string content;
    mutable std::optional<wpi::util::json> parsed;
  };

  bool SameDocument(const Document& left, const Document& right);
  void SnapshotChanged(const std::shared_ptr<const Document>& previous);
  void Notify();

  SnapshotHistory history_;
  std::size_t historyLimit_;
  std::uint64_t revision_ = 0;
  std::optional<SavedFile> savedProject_;
  std::optional<std::string> savedVariables_;
  std::map<std::string, SavedFile> savedTrajectories_;
  std::shared_ptr<const Document> serializedSnapshot_;
  std::optional<SerializedDocument> serializedSnapshotFiles_;
  std::set<std::string> validatedTrajectories_;
  std::shared_ptr<std::mutex> dirtyMutex_ = std::make_shared<std::mutex>();
  mutable std::optional<bool> projectDirty_;
  mutable std::map<std::string, bool> trajectoryDirty_;
  std::map<ListenerId, Listener> listeners_;
  std::deque<std::pair<std::shared_ptr<const Document>, std::uint64_t>>
      pendingNotifications_;
  std::vector<std::exception_ptr> notificationErrors_;
  ListenerId nextListenerId_ = 0;
  bool dispatching_ = false;
};

}  // namespace choreo::document
