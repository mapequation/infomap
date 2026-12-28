/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/
#ifndef LINK_QUEUE_H_
#define LINK_QUEUE_H_

#include <cstddef>
#include <vector>

namespace infomap {

// Links written once and then read once in the same order. They lie in blocks that are not
// moved when more are added and are freed when read, so that a list of many millions of
// links never needs the room of two copies of itself. The blocks are large, since an allocator
// can keep the memory of small ones when they are freed. A std::queue does the same as fast in
// two of the three large standard libraries, but in Microsoft's it allocates each link alone.
template <typename Link>
class LinkQueue {
public:
  void push(const Link& link)
  {
    if (m_blocks.empty() || m_blocks.back().size() == blockSize) {
      m_blocks.emplace_back();
      // The first block grows as needed, as most lists are short
      if (m_blocks.size() > 1)
        m_blocks.back().reserve(blockSize);
    }
    m_blocks.back().push_back(link);
  }

  Link pop()
  {
    if (m_next == blockSize) {
      std::vector<Link>().swap(m_blocks[m_block]);
      ++m_block;
      m_next = 0;
    }
    return m_blocks[m_block][m_next++];
  }

private:
  static constexpr std::size_t blockSize = 1u << 16;
  std::vector<std::vector<Link>> m_blocks;
  std::size_t m_block = 0;
  std::size_t m_next = 0;
};

} // namespace infomap

#endif // LINK_QUEUE_H_
