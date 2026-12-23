// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <deque>
#include <memory>

#include "choreo/document/store.hpp"

namespace choreo::document::history {

class SnapshotHistory {
 public:
  explicit SnapshotHistory(const std::shared_ptr<const Document>& initial,
                           std::size_t limit = 100);

  bool CanUndo() const { return !undo_.empty(); }
  bool CanRedo() const { return !redo_.empty(); }
  std::shared_ptr<const Document> UndoSnapshot(
      const std::shared_ptr<const Document>& current) const;
  std::shared_ptr<const Document> RedoSnapshot(
      const std::shared_ptr<const Document>& current) const;

  void Record(const std::shared_ptr<const Document>& current,
              const std::shared_ptr<const Document>& next);
  std::shared_ptr<const Document> Undo(
      const std::shared_ptr<const Document>& current);
  std::shared_ptr<const Document> Redo(
      const std::shared_ptr<const Document>& current);

 private:
  struct Entry;
  void CheckCurrent(const std::shared_ptr<const Document>& current) const;
  void ClearPreviews();
  static std::shared_ptr<const Entry> MakeEntry(const Document& target,
                                                const Document& source);
  static std::shared_ptr<const Document> Apply(const Entry& entry,
                                               const Document& source);

  std::weak_ptr<const Document> expected_;
  std::deque<std::shared_ptr<const Entry>> undo_;
  std::deque<std::shared_ptr<const Entry>> redo_;
  mutable std::shared_ptr<const Document> undoSnapshot_;
  mutable std::shared_ptr<const Document> redoSnapshot_;
  std::size_t limit_;
};

}  // namespace choreo::document::history
