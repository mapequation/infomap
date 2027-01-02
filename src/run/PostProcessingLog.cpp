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
#include "../utils/formatters.h"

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
  Console console;
  Log::print(0, "\n{}Post-processing{}{} started {}{}\n", console.cyan(), console.reset(), console.dim(), m_startDate, console.reset());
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
  Log::print(0, "\n{}Done{} post-processing in {:.9g}s | codelength {}\n", console.green(), console.reset(), m_timer.getElapsedTimeInSec(), text::toPrecision(codelength));
}

} // namespace infomap
