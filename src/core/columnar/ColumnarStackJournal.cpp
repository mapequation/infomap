/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarStackJournal.h"

#include <cassert>
#include <utility>

namespace infomap {

StackJournal& StackJournal::operator=(const StackJournal& /*other*/) noexcept
{
  assert(!isOpen() && "a stack is not replaced during an attempt");
  return *this;
}

void StackJournal::open(const StackContent& content)
{
  if (!isOpen())
    numberOfLevelsChanged(content);
  m_attempts.push_back({ m_entries.size(), content.version, content.leafVersion });
}

void StackJournal::keep()
{
  m_attempts.pop_back();
  // The attempt around this one can still be undone, and then needs the entries
  if (isOpen())
    return;
  m_entries.clear();
  m_allSavedAt = 0;
}

void StackJournal::undo(StackContent& content)
{
  // The newest first. A place that was saved twice ends with the oldest, and the number of levels is
  // again what it was when an earlier entry was made.
  for (; m_entries.size() > m_attempts.back().numEntries; m_entries.pop_back()) {
    Entry& entry = m_entries.back();
    switch (entry.kind) {
    case Entry::Kind::level:
      content.levels[entry.k] = std::move(entry.level);
      break;
    case Entry::Kind::assign:
      content.assign[entry.k] = std::move(entry.assign);
      break;
    case Entry::Kind::all:
      content = std::move(entry.all);
      break;
    }
  }
  content.version = m_attempts.back().version;
  content.leafVersion = m_attempts.back().leafVersion;
  m_attempts.pop_back();
  // To save something once more does no harm, so what is still saved is not kept track of
  numberOfLevelsChanged(content);
  m_allSavedAt = 0;
}

void StackJournal::saveLevel(StackContent& content, int k)
{
  if (isOpen() && needsSaving(m_levelSavedAt[k]))
    m_levelSavedAt[k] = add({ Entry::Kind::level, k, std::move(content.levels[k]), {}, {} });
}

void StackJournal::saveAssign(StackContent& content, int k)
{
  if (isOpen() && needsSaving(m_assignSavedAt[k]))
    m_assignSavedAt[k] = add({ Entry::Kind::assign, k, {}, std::move(content.assign[k]), {} });
}

void StackJournal::saveAll(const StackContent& content)
{
  if (isOpen() && !isSaved(m_allSavedAt))
    m_allSavedAt = add({ Entry::Kind::all, 0, {}, {}, content });
}

void StackJournal::numberOfLevelsChanged(const StackContent& content)
{
  m_levelSavedAt.assign(content.levels.size(), 0);
  m_assignSavedAt.assign(content.assign.size(), 0);
}

std::size_t StackJournal::add(Entry entry)
{
  m_entries.push_back(std::move(entry));
  return m_entries.size();
}

} // namespace infomap
