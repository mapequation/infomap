/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_CONTROL_H_
#define RUN_CONTROL_H_

#include <atomic>
#include <stdexcept>
#include <thread>

namespace infomap {

// Asked now and then during a run: return true to stop it. It is called on the thread that
// started the run only, so it may use the API of a host language (R_CheckUserInterrupt,
// PyErr_CheckSignals).
using InterruptCallback = bool (*)(void* userData);

// Thrown out of a run that was stopped. A std::runtime_error, so that catch(std::exception)
// takes it too.
class InterruptionError : public std::runtime_error {
public:
  InterruptionError() : std::runtime_error("Infomap run interrupted.") {}
};

/**
 * What all the searches of a run share, whichever thread they are on: the flag that stops them,
 * the interrupt handler of the host, and the number of threads they have used.
 *
 * The atomics are relaxed. No other data depends on them, and the joins of OpenMP give the order.
 */
class RunControl {
public:
  // A new run on this thread. A request to stop from before it does not stop it.
  void start() noexcept
  {
    m_ownerThread = std::this_thread::get_id();
    m_isInterruptRequested.store(false, std::memory_order_relaxed);
    m_largestTeam.store(1, std::memory_order_relaxed);
  }

  // ===================================================
  // Interruption
  // ===================================================

  void setInterruptHandler(InterruptCallback callback, void* userData) noexcept
  {
    m_interruptCallback = callback;
    m_interruptUserData = userData;
  }

  bool hasInterruptHandler() const noexcept { return m_interruptCallback != nullptr; }

  void requestInterrupt() noexcept { m_isInterruptRequested.store(true, std::memory_order_relaxed); }

  bool isInterruptRequested() const noexcept { return m_isInterruptRequested.load(std::memory_order_relaxed); }

  // Not from inside an OpenMP structured block, which no exception may leave
  void throwIfInterrupted() const
  {
    if (isInterruptRequested())
      throw InterruptionError();
  }

  // Ask the handler of the host, if this is the thread that it may be called on
  void askInterruptHandler()
  {
    if (m_interruptCallback != nullptr && std::this_thread::get_id() == m_ownerThread && m_interruptCallback(m_interruptUserData))
      requestInterrupt();
  }

  // ===================================================
  // Threads
  // ===================================================

  // Call it from inside a parallel region
  void recordTeamSize(unsigned int threads) noexcept
  {
    auto largest = m_largestTeam.load(std::memory_order_relaxed);
    while (threads > largest && !m_largestTeam.compare_exchange_weak(largest, threads, std::memory_order_relaxed)) {
    }
  }

  // The most threads that a parallel region of the run got, which can be fewer than it asked for
  unsigned int largestTeam() const noexcept { return m_largestTeam.load(std::memory_order_relaxed); }

private:
  std::atomic<bool> m_isInterruptRequested { false };
  std::atomic<unsigned int> m_largestTeam { 1 };
  InterruptCallback m_interruptCallback = nullptr;
  void* m_interruptUserData = nullptr;
  std::thread::id m_ownerThread;
};

} // namespace infomap

#endif // RUN_CONTROL_H_
