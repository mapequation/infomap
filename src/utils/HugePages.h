/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef HUGE_PAGES_H_
#define HUGE_PAGES_H_

#include <cstddef>
#include <cstdint>

#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace infomap {

/**
 * Ask the kernel for huge pages in a block that the search reads in random order, which
 * saves most of the address translations. Call it before the block is written, since a
 * page in use is not replaced, and only for a block that will be filled. It is a hint:
 * where it is refused or unknown nothing happens.
 */
inline void adviseHugePages(void* block, std::size_t numBytes) noexcept
{
#if defined(__linux__) && defined(MADV_HUGEPAGE)
  constexpr std::size_t hugePage = std::size_t { 1 } << 21;
  if (numBytes < 2 * hugePage)
    return;
  // Only whole huge pages count, and the address has to be on a page boundary
  const std::size_t offset = reinterpret_cast<std::uintptr_t>(block) % hugePage;
  const std::size_t skipped = offset == 0 ? 0 : hugePage - offset;
  ::madvise(static_cast<unsigned char*>(block) + skipped, (numBytes - skipped) / hugePage * hugePage, MADV_HUGEPAGE);
#else
  static_cast<void>(block);
  static_cast<void>(numBytes);
#endif
}

} // namespace infomap

#endif // HUGE_PAGES_H_
