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

# VS 2022 limits each string literal to 16 KiB. Adjacent literals retain the
# exact syntax JSON, including line endings. Only shadow the generated include.
function(ariamist_split_syntax_profiles source destination)
    file(READ "${source}" profiles)
    string(REPLACE "\n " "\n)sl_profile\" R\"sl_profile( " profiles "${profiles}")
    file(CONFIGURE OUTPUT "${destination}" CONTENT "@profiles@" @ONLY)
endfunction()

function(ariamist_adapt_richeditor)
    if (HUXERUI_LIBRARY_GRAPH_ONLY OR NOT TARGET HuxerUI::RichEditor)
        return()
    endif ()
    if (APPLE AND TARGET sweetline_core_objects)
        # SweetLine's util.cpp relies on a transitive <locale> for std::wstring_convert.
        target_compile_options(sweetline_core_objects PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include locale>")
        file(APPEND "${ARIAMIST_REPORT}" "SweetLine include locale for libc++\n")
    endif ()
    if (NOT MSVC)
        return()
    endif ()
    get_target_property(editor HuxerUI::RichEditor ALIASED_TARGET)
    get_target_property(directory ${editor} BINARY_DIR)
    set(filename richeditor_syntax_profiles.inc)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/ariamist-msvc")
    set(source "${directory}/sweetline-include/${filename}")
    if (NOT EXISTS "${source}")
        return()
    endif ()
    file(STRINGS "${source}" raw_profile REGEX "R\"sl_profile\\(" LIMIT_COUNT 1)
    if (NOT raw_profile)
        return()
    endif ()
    ariamist_split_syntax_profiles("${source}" "${output}/${filename}")
    target_include_directories(${editor} BEFORE PRIVATE "${output}")
    file(APPEND "${ARIAMIST_REPORT}" "RichEditor split syntax literals for MSVC\n")
endfunction()

function(ariamist_use_library name)
    if ((name STREQUAL "Office" AND CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            OR (name STREQUAL "LocalNetwork" AND IOS))
        # Mbed TLS can produce a GNU '/' index for libeverest.a even after
        # changing AR/RANLIB. Apple's linker and iOS archive merger need Darwin archives.
        set(CMAKE_C_CREATE_STATIC_LIBRARY
                "/usr/bin/libtool -static -o <TARGET> <LINK_FLAGS> <OBJECTS>")
    endif ()
    set(url "https://github.com/HuxerUI/Lib-${name}.git")
    ariamist_resolve("${name}" "${url}")
    huxerui_use_library(ariamist TARGET HuxerUI::${name} URL "${url}" COMMIT "${${name}_REVISION}")
    if (IOS AND NOT HUXERUI_LIBRARY_GRAPH_ONLY AND name STREQUAL "LocalNetwork")
        # LocalNetwork's iOS POST_BUILD already merges the TLS archives into its own.
        # Keep their compile settings but don't feed them to HuxerUI's -force_load archive twice.
        get_target_property(network HuxerUI::LocalNetwork ALIASED_TARGET)
        get_target_property(sources ${network} SOURCES)
        if (sources MATCHES "_ios_archive_dependencies[.]cpp" AND TARGET MbedTLS::mbedtls)
            target_include_directories(${network} PRIVATE "$<TARGET_PROPERTY:MbedTLS::mbedtls,INTERFACE_INCLUDE_DIRECTORIES>")
            target_compile_definitions(${network} PRIVATE "$<TARGET_PROPERTY:MbedTLS::mbedtls,INTERFACE_COMPILE_DEFINITIONS>")
            foreach (prop IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
                get_property(links TARGET ${network} PROPERTY ${prop})
                list(REMOVE_ITEM links MbedTLS::mbedtls "$<LINK_ONLY:MbedTLS::mbedtls>")
                set_property(TARGET ${network} PROPERTY ${prop} "${links}")
            endforeach ()
        endif ()
    endif ()
    # The iOS CLI reads Swift packages from the host library graph before Xcode runs.
    if (HUXERUI_LIBRARY_GRAPH_ONLY AND name STREQUAL "LocalNetwork")
        get_target_property(root HuxerUI::LocalNetwork SOURCE_DIR)
        if (EXISTS "${root}/platform/ios/Package.swift")
            ariamist_patch(LocalNetwork "${root}" localnetwork-ios-package.patch)
        endif ()
    endif ()
endfunction()

# Only patch our fetched dependency. Upstreamed patches pass the reverse check
# and are skipped. Never edit a developer's local override.
function(ariamist_adapt_agentkit)
    if (HUXERUI_LIBRARY_GRAPH_ONLY OR ARIAMIST_AGENTKIT_PATH)
        return()
    endif ()
    get_target_property(root HuxerUI::AgentKit SOURCE_DIR)
    # GCC 14 ICEs on inline initializer lists in AgentKit's HTTP coroutines.
    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15)
        ariamist_patch(AgentKit "${root}" agentkit-gcc14-headers.patch)
    endif ()
    # The empty state extends the timeline's history builder. Check the final form first.
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/agentkit-empty-history.patch"
            WORKING_DIRECTORY "${root}" RESULT_VARIABLE needs_empty_history ERROR_QUIET)
    # The timeline patch edits the final history builder and retry hint from these three patches.
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/agentkit-timeline.patch"
            WORKING_DIRECTORY "${root}" RESULT_VARIABLE needs_timeline ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/agentkit-editor-decoration.patch"
            WORKING_DIRECTORY "${root}" RESULT_VARIABLE needs_editor ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/agentkit-local-compaction.patch"
            WORKING_DIRECTORY "${root}" RESULT_VARIABLE needs_local_compaction ERROR_QUIET)
    foreach (name IN ITEMS agentkit-huxer-design.patch agentkit-retry.patch agentkit-optional-catalog.patch
                           agentkit-side-model.patch agentkit-custom-effort.patch
                           agentkit-composer-hooks.patch agentkit-context-compaction.patch
                           agentkit-composer-layout.patch agentkit-message-alignment.patch
                           agentkit-message-actions.patch agentkit-queue-steer.patch
                           agentkit-edge-scrollbar.patch agentkit-earlier-history.patch
                           agentkit-host-delegation.patch agentkit-host-input.patch
                           agentkit-tool-failure.patch agentkit-composer-radius.patch
                           agentkit-composer-line-height.patch
                           agentkit-no-regenerate.patch agentkit-context-visibility.patch agentkit-chat-media.patch
                           agentkit-output-tokens.patch agentkit-queue-reorder.patch agentkit-timeline.patch
                           agentkit-empty-history.patch agentkit-editor-decoration.patch agentkit-local-compaction.patch
                           agentkit-precision-scroll.patch agentkit-rewind.patch)
        # These follow-up patches change lines produced by the base patch. Check the final state first.
        if (NOT needs_local_compaction AND name STREQUAL "agentkit-context-compaction.patch")
            file(APPEND "${ARIAMIST_REPORT}" "AgentKit patch ${name} (included in local compaction)\n")
        elseif (NOT needs_editor AND name STREQUAL "agentkit-composer-layout.patch")
            file(APPEND "${ARIAMIST_REPORT}" "AgentKit patch ${name} (included in editor decoration)\n")
        elseif (NOT needs_empty_history AND name MATCHES "^agentkit-(message-actions|tool-failure|no-regenerate|timeline)[.]patch$")
            file(APPEND "${ARIAMIST_REPORT}" "AgentKit patch ${name} (included in empty history)\n")
        elseif (NOT needs_timeline AND name MATCHES "^agentkit-(message-actions|tool-failure|no-regenerate)[.]patch$")
            file(APPEND "${ARIAMIST_REPORT}" "AgentKit patch ${name} (included in timeline)\n")
        elseif (name STREQUAL "agentkit-context-visibility.patch")
            ariamist_patch(AgentKit "${root}" "${name}" agentkit-context-meter.patch)
        elseif (name STREQUAL "agentkit-side-model.patch")
            ariamist_patch(AgentKit "${root}" "${name}" agentkit-side-attachments.patch)
        elseif (name STREQUAL "agentkit-custom-effort.patch")
            ariamist_patch(AgentKit "${root}" "${name}" agentkit-reasoning-effort.patch)
        elseif (name STREQUAL "agentkit-composer-layout.patch")
            ariamist_patch(AgentKit "${root}" "${name}" agentkit-send-stop-icon.patch)
        elseif (name STREQUAL "agentkit-composer-radius.patch")
            ariamist_patch(AgentKit "${root}" "${name}" agentkit-composer-surface.patch)
        elseif (name STREQUAL "agentkit-precision-scroll.patch")
            ariamist_patch(AgentKit "${root}" "${name}" agentkit-follow-latest.patch)
        else ()
            ariamist_patch(AgentKit "${root}" "${name}")
        endif ()
    endforeach ()
    # Lib-Markdown now paints inline code via HuxerUI text spans.
    get_target_property(markdown HuxerUI::Markdown SOURCE_DIR)
    file(STRINGS "${markdown}/include/huxerui/markdown.h" native_background
         REGEX "TextSpanBackground inline_code_background")
    # AgentKit's 0.9.6 migration already uses the native span painter.
    file(STRINGS "${root}/src/markdown_selection.cpp" legacy_background
         REGEX "InlineCodeBackground" LIMIT_COUNT 1)
    if (native_background AND legacy_background)
        ariamist_patch(AgentKit "${root}" agentkit-span-background.patch)
    endif ()
endfunction()

function(ariamist_adapt_webview)
    if (HUXERUI_LIBRARY_GRAPH_ONLY OR NOT TARGET HuxerUI::WebView)
        return()
    endif ()
    get_target_property(root HuxerUI::WebView SOURCE_DIR)
    ariamist_patch(WebView "${root}" webview-macos-cookie-keys.patch)
    ariamist_patch(WebView "${root}" webview-ios-cookie-keys.patch)
    ariamist_patch(WebView "${root}" webview-windows-host.patch)
endfunction()

function(ariamist_patch library root name)
    cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${root}" NORMALIZE managed)
    if (NOT managed)
        message(FATAL_ERROR "Refusing to patch ${library} outside the build directory.")
    endif ()
    set(patch "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${name}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${patch}"
            WORKING_DIRECTORY "${root}" RESULT_VARIABLE needs_patch ERROR_QUIET)
    if (needs_patch)
        if (ARGC GREATER 3)
            ariamist_patch("${library}" "${root}" "${ARGV3}")
        endif ()
        execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${patch}" WORKING_DIRECTORY "${root}"
                COMMAND_ERROR_IS_FATAL ANY)
        file(APPEND "${ARIAMIST_REPORT}" "${library} patch ${name}\n")
    else ()
        file(APPEND "${ARIAMIST_REPORT}" "${library} patch ${name} (already present)\n")
    endif ()
endfunction()
