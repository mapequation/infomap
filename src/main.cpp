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

#include <cstdio>

// How the command line behaves as a process -- which status it leaves behind when a
// signal stops it or its stdout fails, how that stdout is buffered -- is POSIX
// behaviour. Windows has no signal death to report and no line buffering, and the
// Emscripten worker calls main() without being a process of its own.
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#define INFOMAP_POSIX_PROCESS 1
#endif

#ifndef AS_LIB
#include <csignal>
#ifdef INFOMAP_POSIX_PROCESS
#include <signal.h>
#include <time.h>
#endif
#endif

namespace infomap {

#ifdef INFOMAP_POSIX_PROCESS
namespace {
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
  //
  // run() does this rather than main(), so that the Python console script, which
  // enters at run(), logs the same way. Once per process is enough.
  void lineBufferStdout()
  {
    static const int once = std::setvbuf(stdout, nullptr, _IOLBF, 0);
    static_cast<void>(once);
  }
} // namespace
#endif

// Poll that run() installs on its InfomapWrapper, so the single-call entry (the
// pip `infomap` console script, via this AS_LIB free function) is interruptible.
// The Python binding registers a PyErr_CheckSignals poll here at module init;
// the native CLI uses its own below. Null = no polling (e.g. the R extension).
InterruptCallback g_runInterruptCallback = nullptr;

#ifndef AS_LIB
namespace {
  // Native CLI Ctrl-C (#412). The handler talks to the run through a volatile
  // sig_atomic_t — the one object a handler may assign under the C++14 core build
  // (not a std::atomic, which is signal-safe only from C++17). The owner-thread poll
  // reads it and flips the run's lock-free atomic cancel flag that workers see.
  // It holds the number of the signal that asked, zero for none, so the process
  // can end by that same signal once the run has shut down.
  volatile std::sig_atomic_t g_cliInterruptSignal = 0;

#ifdef INFOMAP_POSIX_PROCESS
  // When the first request arrived: milliseconds on the monotonic clock, wrapped to
  // 30 bits so the value fits a sig_atomic_t. Only differences are read.
  const long kMillisMask = 0x3fffffffL;
  volatile std::sig_atomic_t g_cliInterruptMillis = 0;

  // How long after the first request a further signal stops being a duplicate of it
  // and becomes a demand to stop now.
  const long kForceQuitAfterMillis = 1000;

  long cliMonotonicMillis()
  {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
      return 0;
    return static_cast<long>((static_cast<long long>(now.tv_sec) * 1000 + now.tv_nsec / 1000000) & kMillisMask);
  }
#endif

  // The first signal asks the run to stop at its next checkpoint. The cancellation is
  // cooperative, and some phases have no checkpoint: reading a 54 MB network took
  // eight seconds to notice a Ctrl-C, and pressing it again changed nothing, since
  // the handler stays installed. So a signal that arrives at least a second after
  // the first one is taken at its word and kills the process the default way,
  // without the shutdown.
  //
  // The wait is there because one request can arrive as two signals: GNU timeout
  // signals its child and then the child's process group, microseconds apart. The
  // kernel usually merges the pair into one delivery, but nothing promises that, and
  // when it does not, treating the duplicate as "stop now" would take the clean
  // shutdown away from exactly the callers it was added for (#906).
  //
  // Everything called here is async-signal-safe under POSIX: clock_gettime, signal
  // and raise. raise() is delivered when the handler returns, since the signal is
  // blocked while its handler runs.
  extern "C" void cliHandleInterrupt(int sig)
  {
#ifdef INFOMAP_POSIX_PROCESS
    const long now = cliMonotonicMillis();
    if (g_cliInterruptSignal != 0) {
      if (((now - g_cliInterruptMillis) & kMillisMask) >= kForceQuitAfterMillis) {
        std::signal(sig, SIG_DFL);
        std::raise(sig);
      }
      return;
    }
    // Before the flag, so a handler that sees the flag also sees its timestamp.
    g_cliInterruptMillis = static_cast<std::sig_atomic_t>(now);
#endif
    g_cliInterruptSignal = sig;
  }

  bool cliInterruptPoll(void*) { return g_cliInterruptSignal != 0; }

  // Installs the handler with SA_RESTART, so a blocking call the signal interrupts
  // (opening a FIFO nobody writes to yet, a read) resumes and the run gets to its
  // next checkpoint. std::signal gives that on glibc only by the C library's choice:
  // ThreadSanitizer's interceptor installs the handler without SA_RESTART, and a
  // Ctrl-C during the open then failed it with EINTR, ending the run as an input
  // error instead of a cooperative shutdown (#1456).
  void installCliInterruptHandler(int sig)
  {
#ifdef INFOMAP_POSIX_PROCESS
    struct sigaction action {};
    action.sa_handler = cliHandleInterrupt;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(sig, &action, nullptr);
#else
    std::signal(sig, cliHandleInterrupt);
#endif
  }

#ifdef INFOMAP_POSIX_PROCESS
  // Whether anything written to stdout failed to get there. A stream remembers a
  // failed write, and the flush surfaces one still sitting in the buffer, so asking
  // once at the end covers the whole run.
  bool stdoutWriteFailed()
  {
    std::cout.flush();
    return std::cout.fail() || std::fflush(stdout) != 0 || std::ferror(stdout) != 0;
  }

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
#ifdef INFOMAP_POSIX_PROCESS
  lineBufferStdout();
#endif

  try {
    Config config;
    try {
      config = Config(flags, true);
    } catch (const InfomapError&) {
      // Preserve the typed exit code (e.g. output errors during validation).
      throw;
    } catch (const UsageError& e) {
      // The version-and-usage hint is part of the diagnostic, so it goes where the
      // error goes. It used to be written to stdout while the error went to stderr,
      // which put two stray lines into whatever was reading the output and left
      // them out of a captured error.
#ifdef __EMSCRIPTEN__
      // Not in the JavaScript worker, which posts each stderr line as an error of
      // its own and stops the run at the first: the hint would become the reported
      // error and the reason would never arrive. It stays on stdout there.
      std::cout << e.usage();
#else
      std::cerr << e.usage();
#endif
      throw InfomapError(ExitCode::InvalidArguments, e.what());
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
    installCliInterruptHandler(SIGINT);
    // SIGTERM too: SLURM time limits, `timeout`, preemption and the OOM killer all send
    // it, and it was unhandled, so the process died at whatever point it had reached and
    // left an artifact nothing had a chance to describe (#906).
    installCliInterruptHandler(SIGTERM);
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
  std::ostringstream args("");

  for (int i = 1; i < argc; ++i) {
    args << argv[i] << (i + 1 == argc ? "" : " ");
  }

  int status = infomap::run(args.str());

#ifdef INFOMAP_POSIX_PROCESS
  // A run that could not write its stdout has not delivered what it was asked for:
  // the report behind `--summary-json -`, the help text, or the log. It used to exit
  // 0 with the output gone, into a full disk or a pipe nobody reads any more. Only a
  // success is turned into a failure, so an error that came first keeps its code.
  if (status == 0 && infomap::stdoutWriteFailed()) {
    std::cerr << "Error: Cannot write to standard output.\n";
    status = infomap::exitCodeValue(infomap::ExitCode::OutputError);
  }

  if (status == infomap::exitCodeValue(infomap::ExitCode::Interrupted))
    infomap::dieByInterruptSignal();
#endif

  return status;
}
#endif
