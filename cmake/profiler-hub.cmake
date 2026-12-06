set(PROFILER_HUB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PROFILER_HUB_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(PROFILER_HUB_FETCH_DEPENDENCIES ON CACHE BOOL "" FORCE)
# Download the prebuilt SQLite3 amalgamation; generating it from git needs tclsh,
# which the Linux CI runners don't have.
set(PROFILER_HUB_SQLITE3_FROM_GIT OFF CACHE BOOL
    "Generate the SQLite3 amalgamation from git (needs git, make, and tclsh)")
# HTTPS so anonymous clones work on CI runners, which have no SSH key.
set(PROFILER_HUB_REPO    "https://github.com/ROCm/rocm-systems.git" CACHE STRING
    "Git URL for rocm-systems (override with an SSH URL if preferred)")
# Set to known working commit on develop branch until profiler hub stabilizes
set(PROFILER_HUB_TAG     "5aaf51e3f3aa731805ed404e1d31064557ea2ae8")
set(PROFILER_HUB_SUBDIR  "profilers/profiler-hub")
# The hub generates its RocPD schema headers from this directory of the same checkout.
# Without it the hub falls back to its own schema clone, which can go stale.
set(PROFILER_HUB_SCHEMA_SUBDIR "projects/rocprofiler-sdk/source/share/rocprofiler-sdk-rocpd")

find_package(Git REQUIRED)

set(PROFILER_HUB_DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/_deps/rocm-systems")

# Re-fetch if the tag has changed since last configure
set(PROFILER_HUB_TAG_FILE "${PROFILER_HUB_DOWNLOAD_DIR}/.cmake_tag")
set(_needs_fetch FALSE)

if(NOT EXISTS "${PROFILER_HUB_DOWNLOAD_DIR}/${PROFILER_HUB_SUBDIR}")
    set(_needs_fetch TRUE)
elseif(EXISTS "${PROFILER_HUB_TAG_FILE}")
    file(READ "${PROFILER_HUB_TAG_FILE}" _cached_tag)
    string(STRIP "${_cached_tag}" _cached_tag)
    if(NOT _cached_tag STREQUAL PROFILER_HUB_TAG)
        message(STATUS "profiler-hub tag changed (${_cached_tag} -> ${PROFILER_HUB_TAG}), re-fetching...")
        file(REMOVE_RECURSE "${PROFILER_HUB_DOWNLOAD_DIR}")
        set(_needs_fetch TRUE)
    endif()
else()
    set(_needs_fetch TRUE)
endif()

if(_needs_fetch)
    message(STATUS "Fetching profiler-hub @ ${PROFILER_HUB_TAG}...")

    execute_process(
        COMMAND ${GIT_EXECUTABLE} clone
            --filter=blob:none --no-checkout --sparse --depth 1
            ${PROFILER_HUB_REPO}
            ${PROFILER_HUB_DOWNLOAD_DIR}
        RESULT_VARIABLE GIT_RESULT
    )
    if(NOT GIT_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to clone ${PROFILER_HUB_REPO}")
    endif()

    execute_process(
        COMMAND ${GIT_EXECUTABLE} sparse-checkout set ${PROFILER_HUB_SUBDIR}
                ${PROFILER_HUB_SCHEMA_SUBDIR}
        WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
    )

    execute_process(
        COMMAND ${GIT_EXECUTABLE} -c lfs.fetchexclude="*" fetch --depth 1
                origin ${PROFILER_HUB_TAG}
        WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
        RESULT_VARIABLE GIT_RESULT
    )
    if(NOT GIT_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to fetch ${PROFILER_HUB_TAG}")
    endif()

    execute_process(
        COMMAND ${GIT_EXECUTABLE} -c lfs.fetchexclude="*" checkout FETCH_HEAD
        WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
    )

    # Cache the tag so we can detect changes next configure
    file(WRITE "${PROFILER_HUB_TAG_FILE}" "${PROFILER_HUB_TAG}")

    message(STATUS "profiler-hub ready")
else()
    execute_process(
        COMMAND ${GIT_EXECUTABLE} status --porcelain --untracked-files=no
        WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
        OUTPUT_VARIABLE _profiler_hub_dirty
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --abbrev-ref HEAD
        WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
        OUTPUT_VARIABLE _profiler_hub_branch
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse HEAD
        WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
        OUTPUT_VARIABLE _profiler_hub_head
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT _profiler_hub_dirty STREQUAL "")
        message(STATUS "profiler-hub has local changes; leaving the checkout as-is")
    elseif(NOT _profiler_hub_branch STREQUAL "HEAD")
        message(STATUS "profiler-hub is on branch ${_profiler_hub_branch}; not updating")
    elseif(_profiler_hub_head STREQUAL PROFILER_HUB_TAG)
        message(STATUS "profiler-hub already at ${PROFILER_HUB_TAG}; not updating")
    else()
        message(STATUS "Updating profiler-hub @ ${PROFILER_HUB_TAG}...")
        execute_process(
            COMMAND ${GIT_EXECUTABLE} -c lfs.fetchexclude="*" fetch
                --depth 1 origin ${PROFILER_HUB_TAG}
            WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
            RESULT_VARIABLE GIT_RESULT
        )
        if(NOT GIT_RESULT EQUAL 0)
            message(FATAL_ERROR "Failed to update ${PROFILER_HUB_TAG}")
        endif()
        execute_process(
            COMMAND ${GIT_EXECUTABLE} -c lfs.fetchexclude="*"
                checkout --force FETCH_HEAD
            WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
            RESULT_VARIABLE GIT_RESULT
        )
        if(NOT GIT_RESULT EQUAL 0)
            message(FATAL_ERROR "Failed to check out updated ${PROFILER_HUB_TAG}")
        endif()
        message(STATUS "profiler-hub updated")
    endif()
endif()

# Checkouts made before the schema directory was added only have the hub directory.
if(NOT EXISTS "${PROFILER_HUB_DOWNLOAD_DIR}/${PROFILER_HUB_SCHEMA_SUBDIR}/versions.yml")
    message(STATUS "Adding ${PROFILER_HUB_SCHEMA_SUBDIR} to the profiler-hub checkout...")
    execute_process(
        COMMAND ${GIT_EXECUTABLE} sparse-checkout add ${PROFILER_HUB_SCHEMA_SUBDIR}
        WORKING_DIRECTORY ${PROFILER_HUB_DOWNLOAD_DIR}
        RESULT_VARIABLE GIT_RESULT
    )
    if(NOT GIT_RESULT EQUAL 0 OR
       NOT EXISTS "${PROFILER_HUB_DOWNLOAD_DIR}/${PROFILER_HUB_SCHEMA_SUBDIR}/versions.yml")
        message(FATAL_ERROR "Failed to check out ${PROFILER_HUB_SCHEMA_SUBDIR}")
    endif()
endif()

set(PROFILER_HUB_SOURCE_DIR "${PROFILER_HUB_DOWNLOAD_DIR}/${PROFILER_HUB_SUBDIR}")
set(PROFILER_HUB_SOURCE_DIR "${PROFILER_HUB_SOURCE_DIR}" PARENT_SCOPE)  # export to parent
set(PROFILER_HUB_INCLUDE_DIR ${PROFILER_HUB_SOURCE_DIR}/include)
add_subdirectory(${PROFILER_HUB_SOURCE_DIR} profiler-hub)

