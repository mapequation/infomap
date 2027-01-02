/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARSTACKJOURNAL_H_
#define COLUMNARSTACKJOURNAL_H_

#include "ColumnarLevel.h"
#include "../IdVector.h"

#include <cstddef>
#include <cstdint>

namespace infomap {

// What a ColumnarStack holds
struct StackContent {
  IdVector<ColumnarLevel> levels; // The first is empty, as the leaf level is not the stack's own
  IdVector<IdVector<int>> assign; // For each level but the top, the module of each unit
  std::uint64_t version = 0;
  std::uint64_t leafVersion = 0;
};

/**
 * What a ColumnarStack needs to undo its edits.
 *
 * While an attempt is open, an edit hands over what it is about to overwrite. That is moved here and
 * not copied, so an edit that is undone costs no more than one that is kept. Attempts can be nested,
 * and the innermost one ends first.
 *
 * The attempts belong to the stack they were opened on, so a copy of a journal is empty.
 */
class StackJournal {
public:
  StackJournal() = default;
  StackJournal(const StackJournal&) noexcept {}
  StackJournal& operator=(const StackJournal&) noexcept;

  bool isOpen() const { return !m_attempts.empty(); }
  void open(const StackContent& content);
  // End the innermost attempt, and keep its edits or undo them
  void keep();
  void undo(StackContent& content);

  // Before an edit replaces a level, the modules of the units of a level, or the number of levels.
  // The first two leave the place empty.
  void saveLevel(StackContent& content, int k);
  void saveAssign(StackContent& content, int k);
  void saveAll(const StackContent& content);
  // After an edit that changed the number of levels
  void numberOfLevelsChanged(const StackContent& content);

private:
  struct Entry {
    enum class Kind : std::uint8_t { level,
                                     assign,
                                     all };
    Kind kind;
    int k;
    ColumnarLevel level;
    IdVector<int> assign;
    StackContent all;
  };
  struct Attempt {
    std::size_t numEntries; // Before it was opened
    std::uint64_t version, leafVersion;
  };

  // `savedAt` is the number of entries after the one that saved something, or 0
  bool isSaved(std::size_t savedAt) const { return savedAt > m_attempts.back().numEntries; }
  bool needsSaving(std::size_t savedAt) const { return !isSaved(m_allSavedAt) && !isSaved(savedAt); }
  std::size_t add(Entry entry);

  IdVector<Entry> m_entries;
  IdVector<Attempt> m_attempts;
  IdVector<std::size_t> m_levelSavedAt, m_assignSavedAt;
  std::size_t m_allSavedAt = 0;
};

} // namespace infomap

#endif // COLUMNARSTACKJOURNAL_H_
