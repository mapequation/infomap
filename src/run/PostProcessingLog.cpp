/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PostProcessingLog.h"
#include "../utils/Console.h"
#include "../utils/Log.h"

namespace infomap {

PostProcessingLog::PostProcessingLog()
{
  if (Log::isVisible(1))
    open();
}

void PostProcessingLog::open()
{
  if (m_isOpen)
    return;
  m_isOpen = true;
  Console::started("Post-processing", m_startDate);
}

void PostProcessingLog::step(const char* label, const std::string& message)
{
  open();
  Console::status(label, message);
}

void PostProcessingLog::close(double codelength)
{
  if (m_isOpen)
    Console::done("post-processing", m_timer.getElapsedTimeInSec(), codelength);
}

} // namespace infomap
