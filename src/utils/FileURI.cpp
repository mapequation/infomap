/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FileURI.h"
#include "format.h"
#include <stdexcept>

namespace infomap {

FileURI::FileURI(const std::string& filename)
{
  const auto throwError = [&] {
    throw std::invalid_argument(fmt::format(FMT_STRING("Filename '{}' must match the pattern \"[dir/]name[.extension]\""), filename));
  };

  const auto slash = filename.find_last_of('/');
  m_name = slash == std::string::npos ? filename : filename.substr(slash + 1);
  if (m_name.empty())
    throwError();

  const auto dot = m_name.find_last_of('.');
  if (dot == std::string::npos)
    return;
  if (dot == 0 || dot == m_name.length() - 1)
    throwError();
  m_extension = m_name.substr(dot + 1);
  m_name.resize(dot);
}

} // namespace infomap
