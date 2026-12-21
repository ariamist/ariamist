# Resolve the default branch to an exact revision for this configure. The same
# revision drives the HuxerUI graph, the checkout and the build report.
find_package(Git REQUIRED)
option(ARIAMIST_OFFLINE "Reuse the last resolved revisions without querying GitHub" OFF)
if (ARIAMIST_OFFLINE)
    set(FETCHCONTENT_FULLY_DISCONNECTED ON)
endif ()
set(ARIAMIST_REPORT "${CMAKE_BINARY_DIR}/ariamist-dependencies.txt")
file(WRITE "${ARIAMIST_REPORT}" "")

function(ariamist_resolve name url)
    set(key "ARIAMIST_RESOLVED_${name}")
    if (NOT ARIAMIST_OFFLINE)
        execute_process(COMMAND "${GIT_EXECUTABLE}" ls-remote --exit-code "${url}" HEAD
                RESULT_VARIABLE result OUTPUT_VARIABLE head ERROR_VARIABLE reason TIMEOUT 20)
        string(REGEX MATCH "^[0-9a-f]+" sha "${head}")
        string(LENGTH "${sha}" length)
        if (result EQUAL 0 AND length EQUAL 40)
            set(${key} "${sha}" CACHE INTERNAL "Last resolved ${name} revision" FORCE)
        elseif (DEFINED ${key})
            message(WARNING "Cannot refresh ${name}. Using cached revision. ${reason}")
        else ()
            message(FATAL_ERROR "Cannot resolve ${url} HEAD. ${reason}")
        endif ()
    elseif (NOT DEFINED ${key})
        message(FATAL_ERROR "No cached revision for ${name}. Configure once with ARIAMIST_OFFLINE=OFF.")
    endif ()
    message(STATUS "${name}: ${${key}}")
    file(APPEND "${ARIAMIST_REPORT}" "${name} ${${key}}\n")
    set(${name}_REVISION "${${key}}" PARENT_SCOPE)
endfunction()

function(ariamist_use_library name)
    set(url "https://github.com/HuxerUI/Lib-${name}.git")
    ariamist_resolve("${name}" "${url}")
    huxerui_use_library(ariamist TARGET HuxerUI::${name} URL "${url}" COMMIT "${${name}_REVISION}")
endfunction()

# The upstream AgentKit revision predates Huxer Design's SurfaceStyle migration.
# Only patch our fetched dependency. Never edit a developer's local override.
function(ariamist_adapt_agentkit)
    if (HUXERUI_LIBRARY_GRAPH_ONLY OR ARIAMIST_AGENTKIT_PATH OR NOT ARIAMIST_RESOLVED_AgentKit STREQUAL "df67ebf099a71dc8e9a11a90d39de6ce0ef80569")
        return()
    endif ()
    get_target_property(root HuxerUI::AgentKit SOURCE_DIR)
    # GCC 14 ICEs on inline initializer lists in AgentKit's HTTP coroutines.
    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15)
        ariamist_patch(AgentKit "${root}" agentkit-gcc14-headers.patch)
    endif ()
    foreach (name IN ITEMS agentkit-huxer-design.patch agentkit-retry.patch agentkit-optional-catalog.patch
                           agentkit-side-attachments.patch)
        ariamist_patch(AgentKit "${root}" "${name}")
    endforeach ()
endfunction()

function(ariamist_patch library root name)
    cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${root}" NORMALIZE managed)
    if (NOT managed)
        message(FATAL_ERROR "Refusing to patch ${library} outside the build directory.")
    endif ()
    file(APPEND "${ARIAMIST_REPORT}" "${library} patch ${name}\n")
    set(patch "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${name}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${patch}"
            WORKING_DIRECTORY "${root}" RESULT_VARIABLE needs_patch ERROR_QUIET)
    if (needs_patch)
        execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${patch}" WORKING_DIRECTORY "${root}"
                COMMAND_ERROR_IS_FATAL ANY)
    endif ()
endfunction()
