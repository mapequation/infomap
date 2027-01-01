/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef TIMINGREGISTRY_H_
#define TIMINGREGISTRY_H_

#include "Stopwatch.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

// The time that each phase of a run takes. Trials that run in parallel can add to the same phase.
class TimingRegistry {
public:
  class Scope {
  public:
    Scope(TimingRegistry& registry, std::string phase)
        : m_registry(&registry),
          m_phase(std::move(phase)),
          m_timer(Stopwatch::started()),
          m_active(true)
    {
    }

    Scope(Scope&& other) noexcept
        : m_registry(other.m_registry),
          m_phase(std::move(other.m_phase)),
          m_timer(other.m_timer),
          m_active(other.m_active)
    {
      other.m_active = false;
    }

    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope& operator=(Scope&&) = delete;

    ~Scope()
    {
      if (!m_active || m_registry == nullptr)
        return;
      try {
        m_registry->addPhase(m_phase, m_timer.getElapsedTimeInSec());
      } catch (...) { // NOLINT(bugprone-empty-catch) -- without memory for its name, a phase is left out of the report
      }
    }

  private:
    TimingRegistry* m_registry;
    std::string m_phase;
    Stopwatch m_timer;
    bool m_active;
  };

  Scope scope(const std::string& phase) { return Scope(*this, phase); }

  void addPhase(const std::string& phase, double seconds)
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    secondsOf(phase) += seconds;
  }

  void setPhase(const std::string& phase, double seconds)
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    secondsOf(phase) = seconds;
  }

  std::vector<std::pair<std::string, double>> phases() const
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_phases;
  }

private:
  // Zero for a new phase. The phases are kept in the order they came.
  double& secondsOf(const std::string& phase)
  {
    auto it = std::find_if(m_phases.begin(), m_phases.end(), [&phase](const auto& entry) { return entry.first == phase; });
    if (it == m_phases.end())
      it = m_phases.emplace(it, phase, 0.0);
    return it->second;
  }

  mutable std::mutex m_mutex;
  std::vector<std::pair<std::string, double>> m_phases;
};

} // namespace infomap

#endif // TIMINGREGISTRY_H_
