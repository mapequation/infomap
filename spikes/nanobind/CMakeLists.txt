# Prototype build of the nanobind engine binding. Mirrors the SWIG extension's
# inputs: every src/*.cpp, -DAS_LIB -DPYTHON, OpenMP, -O3.
cmake_minimum_required(VERSION 3.18)
project(infomap_nanobind_prototype LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(INFOMAP_NB_STABLE_ABI "Target the stable ABI (Python >= 3.12)" OFF)
option(INFOMAP_NB_SPLIT "Build in split mode against nanobind_backend" OFF)

find_package(Python 3.11 COMPONENTS Interpreter Development.Module OPTIONAL_COMPONENTS Development.SABIModule REQUIRED)
find_package(nanobind CONFIG REQUIRED)
find_package(OpenMP REQUIRED)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
file(GLOB_RECURSE INFOMAP_SOURCES "${REPO_ROOT}/src/*.cpp")

set(NB_ARGS "")
if(INFOMAP_NB_STABLE_ABI)
  list(APPEND NB_ARGS STABLE_ABI)
endif()
if(INFOMAP_NB_SPLIT)
  list(APPEND NB_ARGS BACKEND_MODULE nanobind_backend STABLE_ABI_VERSION 3.11)
endif()

nanobind_add_module(_infomap_nb ${NB_ARGS} infomap_nb.cpp ${INFOMAP_SOURCES})
target_include_directories(_infomap_nb PRIVATE
  "${REPO_ROOT}"
  "${REPO_ROOT}/src" "${REPO_ROOT}/src/core" "${REPO_ROOT}/src/core/iterators"
  "${REPO_ROOT}/src/io" "${REPO_ROOT}/src/utils"
  "${REPO_ROOT}/vendor/fmt/include"
  "${REPO_ROOT}/vendor/nlohmann_json/include")
target_compile_definitions(_infomap_nb PRIVATE AS_LIB PYTHON)
target_compile_options(_infomap_nb PRIVATE -O3)
target_link_libraries(_infomap_nb PRIVATE OpenMP::OpenMP_CXX)
