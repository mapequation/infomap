/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STOPWATCH_H_
#define STOPWATCH_H_

#include <chrono>
#include <ratio>
#include <ostream>

namespace infomap {

class Stopwatch {
public:
  // Unlike the time of day, it never goes back
  using Clock = std::chrono::steady_clock;

  // One that is stopped at 0
  Stopwatch() = default;

  static Stopwatch started()
  {
    Stopwatch stopwatch;
    stopwatch.m_start = Clock::now();
    stopwatch.m_running = true;
    return stopwatch;
  }

  void stop()
  {
    if (m_running)
      m_stop = Clock::now();
    m_running = false;
  }

  double getElapsedTimeInSec() const { return std::chrono::duration<double>(elapsed()).count(); }

  friend std::ostream& operator<<(std::ostream& out, const Stopwatch& stopwatch)
  {
    using Days = std::chrono::duration<int, std::ratio<86400>>;
    using std::chrono::hours;
    using std::chrono::milliseconds;
    using std::chrono::minutes;

    const auto total = std::chrono::duration_cast<milliseconds>(stopwatch.elapsed());
    if (total < minutes(1))
      return out << stopwatch.getElapsedTimeInSec() << "s";
    if (total >= Days(1))
      out << std::chrono::duration_cast<Days>(total).count() << "d ";
    if (total >= hours(1))
      out << std::chrono::duration_cast<hours>(total % Days(1)).count() << "h ";
    return out << std::chrono::duration_cast<minutes>(total % hours(1)).count() << "m "
               << std::chrono::duration<double>(total % minutes(1)).count() << "s";
  }

private:
  Clock::duration elapsed() const { return (m_running ? Clock::now() : m_stop) - m_start; }

  Clock::time_point m_start;
  Clock::time_point m_stop;
  bool m_running = false;
};

} // namespace infomap

#endif // STOPWATCH_H_
