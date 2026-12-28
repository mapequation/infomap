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
#include "../utils/convert.h"

namespace infomap {

PostProcessingLog::PostProcessingLog()
{
  if (Log(1).isVisible())
    open();
}

void PostProcessingLog::open()
{
  if (m_isOpen)
    return;
  m_isOpen = true;
  Console console;
  Log() << "\n"
        << console.cyan() << "Post-processing" << console.reset()
        << console.dim() << " started " << m_startDate << console.reset() << "\n";
}

void PostProcessingLog::step(const char* label, const std::string& message)
{
  open();
  Console().status(label, message);
}

void PostProcessingLog::close(double codelength)
{
  if (!m_isOpen)
    return;
  Console console;
  Log() << "\n"
        << console.green() << "Done" << console.reset()
        << " post-processing in " << m_timer.getElapsedTimeInSec() << "s"
        << " | codelength " << text::toPrecision(codelength) << "\n";
}

} // namespace infomap
