/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Infomap.h"
#include "io/InfomapError.h"
#include "io/ProgramInterface.h"
#include "io/RunMetadata.h"
#include <iostream>
#include <stdexcept>

#ifdef _OPENMP
#include <omp.h>
#endif

#ifndef AS_LIB
#include <csignal>
#include <cstdio>
// How the command line behaves as a process -- which status it leaves behind when a
// signal stops it, how its stdout is buffered -- is POSIX behaviour. Windows has no
// signal death to report and no line buffering, and the Emscripten worker calls
// main() without being a process of its own.
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#define INFOMAP_POSIX_CLI 1
#endif
#endif

namespace infomap {

// Poll that run() installs on its InfomapWrapper, so the single-call entry (the
// pip `infomap` console script, via this AS_LIB free function) is interruptible.
// The Python binding registers a PyErr_CheckSignals poll here at module init;
// the native CLI uses its own below. Null = no polling (e.g. the R extension).
InterruptCallback g_runInterruptCallback = nullptr;

#ifndef AS_LIB
namespace {
  // Native CLI Ctrl-C (#412). The handler only assigns a volatile sig_atomic_t —
  // the one async-signal-safe operation under the C++14 core build (not a
  // std::atomic, which is signal-safe only from C++17). The owner-thread poll
  // reads it and flips the run's lock-free atomic cancel flag that workers see.
  // It holds the number of the signal that asked, zero for none, so the process
  // can end by that same signal once the run has shut down.
  volatile std::sig_atomic_t g_cliInterruptSignal = 0;
  extern "C" void cliHandleInterrupt(int sig) { g_cliInterruptSignal = sig; }
  bool cliInterruptPoll(void*) { return g_cliInterruptSignal != 0; }

#ifdef INFOMAP_POSIX_CLI
  // Ends the process by the signal that interrupted the run. main() calls this once
  // run() has unwound, so the shutdown the cancellation seam exists for -- temporary
  // files removed, the artifact's header corrected (#906) -- has already happened.
  //
  // Returning 130 instead looked the same to `$?` but not to the parent's wait():
  // a shell stops a script or a loop on Ctrl-C only when the child it waited for was
  // itself killed by SIGINT. A child that exits normally is taken to have handled
  // the key press, so `for f in *.net; do Infomap "$f" out; done` cancelled one run
  // and started the next. Dying by the signal also gives SIGTERM its own status,
  // 143, where both signals used to report 130.
  //
  // Nothing after raise() runs, so the streams are flushed here.
  void dieByInterruptSignal()
  {
    const int sig = g_cliInterruptSignal;
    if (sig == 0)
      return;
    std::cout.flush();
    std::fflush(nullptr);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
  }
#endif
} // namespace
#endif

int run(const std::string& flags)
{
  try {
    Config config;
    try {
      config = Config(flags, true);
    } catch (const InfomapError&) {
      // Preserve the typed exit code (e.g. output errors during validation).
      throw;
    } catch (const std::exception& e) {
      // Argument parsing failures surface as std::runtime_error.
      throw InfomapError(ExitCode::InvalidArguments, e.what());
    }
    // CleanExit (help/version/json-parameters) is not a std::exception, so it
    // bypasses the remapping above and is handled by the outer catch.

    if (config.printConfigFingerprint) {
      std::cout << configFingerprint(config) << '\n';
      return 0;
    }
    InfomapWrapper im(config);
#ifndef AS_LIB
    // Clear the flag first: a Ctrl-C from an earlier run() in this process must
    // not abort the next one at its first checkpoint.
    g_cliInterruptSignal = 0;
    std::signal(SIGINT, cliHandleInterrupt);
    // SIGTERM too: SLURM time limits, `timeout`, preemption and the OOM killer all send
    // it, and it was unhandled, so the process died at whatever point it had reached and
    // left an artifact nothing had a chance to describe (#906).
    std::signal(SIGTERM, cliHandleInterrupt);
    im.setInterruptHandler(&cliInterruptPoll);
#else
    if (g_runInterruptCallback != nullptr)
      im.setInterruptHandler(g_runInterruptCallback);
#endif
    im.run();
  } catch (const CleanExit&) {
    // Help / version / json-parameters CLI flags requested a clean exit.
    return 0;
  } catch (const InterruptionError&) {
#ifdef AS_LIB
    throw; // let the binding surface it (Python: the pending KeyboardInterrupt)
#else
    std::cerr << "\nInterrupted.\n";
    return exitCodeValue(ExitCode::Interrupted);
#endif
  } catch (const InfomapError& e) {
    std::cerr << "Error: " << e.what() << '\n';
    return exitCodeValue(e.code());
  } catch (const std::logic_error& e) {
    std::cerr << "Error: " << e.what() << '\n';
    return exitCodeValue(ExitCode::InternalError);
  } catch (std::exception& e) {
    std::cerr << "Error: " << e.what() << '\n';
    return exitCodeValue(ExitCode::InternalError);
  } catch (char const* e) {
    std::cerr << "Error: " << e << '\n';
    return exitCodeValue(ExitCode::InternalError);
  }

  return 0;
}

} // namespace infomap

#ifndef AS_LIB
int main(int argc, char* argv[])
{
#ifdef INFOMAP_POSIX_CLI
  // stdout carries the run log, and stdio buffers it by the block whenever it is not
  // a terminal. Through `| tee`, nohup or a batch system's log file a run therefore
  // showed nothing until it ended, and a job killed outright (SIGKILL, the OOM
  // killer) lost its log altogether, the part that would have said how far it got.
  // Line buffering is what a terminal already gets. It has to be set before the
  // first write.
  //
  // It also means a reader that stops reading ends the run at the next log line, by
  // SIGPIPE, as for any process in a pipeline: `Infomap net out | head -3` stops
  // before the result is written. A log shorter than one block used to stay in the
  // buffer until exit, so such a run happened to finish.
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
#endif

  std::ostringstream args("");

  for (int i = 1; i < argc; ++i) {
    args << argv[i] << (i + 1 == argc ? "" : " ");
  }

  const int status = infomap::run(args.str());

#ifdef INFOMAP_POSIX_CLI
  if (status == infomap::exitCodeValue(infomap::ExitCode::Interrupted))
    infomap::dieByInterruptSignal();
#endif

  return status;
}
#endif
