/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OPEN_MP_SCOPES_H_
#define OPEN_MP_SCOPES_H_

#ifdef _OPENMP
#include <omp.h>

namespace infomap {

class ScopedOpenMpMaxActiveLevels {
public:
  explicit ScopedOpenMpMaxActiveLevels(int value)
      : m_previous(omp_get_max_active_levels())
  {
    omp_set_max_active_levels(value);
  }

  ~ScopedOpenMpMaxActiveLevels()
  {
    omp_set_max_active_levels(m_previous);
  }

private:
  int m_previous;
};

// The run's thread budget goes into the OpenMP nthreads-var ICV so every
// parallel region inherits it, but that ICV belongs to the process, not to us.
// An embedding host that limits OpenMP programmatically -- threadpoolctl, a BLAS
// wrapper, torch -- had its limit replaced by one run and never given back, for
// the rest of the process. Restore it the same way the neighbouring guard above
// restores max-active-levels.
class ScopedOpenMpNumThreads {
public:
  explicit ScopedOpenMpNumThreads(int value)
      : m_previous(omp_get_max_threads())
  {
    omp_set_num_threads(value);
  }

  ~ScopedOpenMpNumThreads()
  {
    omp_set_num_threads(m_previous);
  }

private:
  int m_previous;
};

} // namespace infomap

#endif // _OPENMP

#endif // OPEN_MP_SCOPES_H_
