cmake_minimum_required(VERSION 3.20)

# CMake initializes Apple deployment defaults during the first project() call.
# Explicit settings and toolchains retain ownership of their target platform.
if (CMAKE_HOST_APPLE AND (NOT CMAKE_SYSTEM_NAME OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        AND NOT CMAKE_TOOLCHAIN_FILE AND "$ENV{CMAKE_TOOLCHAIN_FILE}" STREQUAL ""
        AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET AND "$ENV{MACOSX_DEPLOYMENT_TARGET}" STREQUAL "")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS deployment target")
endif ()

project(ariamist VERSION 0.1.21 LANGUAGES NONE)

option(ARIAMIST_BUILD_TESTS "Build offline host tests" OFF)
include("${CMAKE_CURRENT_SOURCE_DIR}/HuxerUIProject.cmake")

file(GLOB_RECURSE ARIAMIST_CORE_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/agent/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/config/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/mcp/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/projects/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/storage/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/updates/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workspace/*.cpp"
)
list(REMOVE_ITEM ARIAMIST_CORE_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workspace/command.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workspace/posix.cpp"
)
set(ARIAMIST_PROCESS_HOOK_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workspace/command.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/workspace/posix.cpp"
)
file(GLOB_RECURSE ARIAMIST_UI_SHARED_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/*.cpp"
)
list(APPEND ARIAMIST_UI_SHARED_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app.cpp"
        ${ARIAMIST_PROCESS_HOOK_SOURCES}
)
set(APP_SOURCE_FILES
        ${ARIAMIST_UI_SHARED_SOURCES}
        "${CMAKE_CURRENT_SOURCE_DIR}/src/application.cpp"
)
set(ARIAMIST_DESKTOP OFF)
# The CLI resolves the Android/iOS library graph on the host before cross-compiling.
if (NOT HUXERUI_LIBRARY_GRAPH_ONLY AND (WIN32 OR (APPLE AND NOT IOS) OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    set(ARIAMIST_DESKTOP ON)
    if (APPLE)
        list(APPEND APP_SOURCE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/platform/linux/addresses.cpp")
    endif ()
    set(ARIAMIST_UPDATE_PUBLIC_KEY "" CACHE STRING "Base64 Ed25519 release verification public key")
    if (NOT ARIAMIST_UPDATE_PUBLIC_KEY STREQUAL "")
        string(LENGTH "${ARIAMIST_UPDATE_PUBLIC_KEY}" key_length)
        if (NOT key_length EQUAL 44 OR NOT ARIAMIST_UPDATE_PUBLIC_KEY MATCHES "^[A-Za-z0-9+/]+=$")
            message(FATAL_ERROR "ARIAMIST_UPDATE_PUBLIC_KEY must be a Base64-encoded 32-byte Ed25519 public key")
        endif ()
    endif ()
endif ()
if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
    if (WIN32)
        file(GLOB APP_PLATFORM_SOURCE_FILES CONFIGURE_DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/*.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/*.cc"
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/*.cxx"
        )
        list(APPEND APP_SOURCE_FILES ${APP_PLATFORM_SOURCE_FILES})
    elseif (APPLE AND NOT IOS)
        file(GLOB APP_PLATFORM_SOURCE_FILES CONFIGURE_DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/macos/*.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/macos/*.cc"
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/macos/*.cxx"
        )
        list(APPEND APP_SOURCE_FILES ${APP_PLATFORM_SOURCE_FILES})
    elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        file(GLOB APP_PLATFORM_SOURCE_FILES CONFIGURE_DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/linux/*.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/linux/*.cc"
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/linux/*.cxx"
        )
        list(APPEND APP_SOURCE_FILES ${APP_PLATFORM_SOURCE_FILES})
    endif ()
endif ()

huxerui_add_app(ariamist
        SOURCES
            ${APP_SOURCE_FILES}
        BUNDLE_NAME
            "Ariamist"
        BUNDLE_IDENTIFIER
            "org.ariamist.app"
)
if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
    set_property(SOURCE src/application.cpp APPEND PROPERTY COMPILE_DEFINITIONS
            "ARIAMIST_DEBUG_BUILD=$<CONFIG:Debug>")
    # Older CMake, Makefiles and toolchains without a scanner use the same API via headers.
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(ARIAMIST_GLIB REQUIRED IMPORTED_TARGET glib-2.0 gio-2.0)
        pkg_check_modules(ARIAMIST_GTK REQUIRED IMPORTED_TARGET gtk4>=4.14)
    endif ()
    # GCC 14 scans modules but rejects shared global declarations when importing
    # multiple Ariamist modules. Retain the C++23 header path on that toolchain.
    set(ARIAMIST_MODULES_DEFAULT OFF)
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.28 AND
            CMAKE_GENERATOR MATCHES "^(Ninja|Visual Studio (17|18) )" AND
            ((CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 15) OR
             (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16 AND
              CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS) OR
             (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND MSVC_VERSION GREATER_EQUAL 1934)))
        set(ARIAMIST_MODULES_DEFAULT ON)
    endif ()
    option(ARIAMIST_USE_MODULES "Build Ariamist with named C++ modules" ${ARIAMIST_MODULES_DEFAULT})
    function(ariamist_configure_cpp target)
        ariamist_configure_common(${target})
        if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
            pkg_check_modules(ARIAMIST_SCREEN REQUIRED IMPORTED_TARGET gio-unix-2.0 gstreamer-app-1.0 gstreamer-video-1.0 x11)
            find_library(ARIAMIST_XTEST NAMES Xtst libXtst.so.6 REQUIRED)
            # PDFium exports a bundled FreeType that renders variable CJK fonts at
            # their thinnest weight. Resolve Pango's FT_* calls against the system
            # library first, even with --as-needed and no direct FT_* calls.
            find_library(ARIAMIST_FREETYPE NAMES freetype libfreetype.so.6 REQUIRED)
            target_link_options(${target} PRIVATE
                    "LINKER:--push-state,--no-as-needed,${ARIAMIST_FREETYPE},--pop-state")
            target_link_libraries(${target} PRIVATE PkgConfig::ARIAMIST_GTK PkgConfig::ARIAMIST_SCREEN ${ARIAMIST_XTEST})
        elseif (WIN32)
            target_link_libraries(${target} PRIVATE comctl32 dwmapi ole32 oleaut32 uiautomationcore)
        elseif (APPLE)
            if (IOS)
                target_sources(${target} PRIVATE platform/ios/window.mm)
            else ()
                target_sources(${target} PRIVATE platform/macos/window.mm)
                target_link_libraries(${target} PRIVATE "-framework ApplicationServices")
            endif ()
            target_link_libraries(${target} PRIVATE "-framework QuartzCore")
            set_target_properties(${target} PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED YES)
        endif ()
        if (ARIAMIST_USE_MODULES)
            set_property(TARGET ${target} PROPERTY CXX_SCAN_FOR_MODULES ON)
        endif ()
    endfunction()
    function(ariamist_configure_common target)
        target_compile_features(${target} PRIVATE cxx_std_23)
        if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
            target_compile_definitions(${target} PRIVATE ARIAMIST_LINUX_WORKSPACE=1)
            target_link_libraries(${target} PRIVATE PkgConfig::ARIAMIST_GLIB)
        endif ()
        if (ARIAMIST_DESKTOP)
            if (WIN32)
                target_link_libraries(${target} PRIVATE advapi32 iphlpapi ws2_32)
                if (MSVC)
                    target_compile_options(${target} PRIVATE /utf-8)
                endif ()
            elseif (APPLE)
                target_link_libraries(${target} PRIVATE "-framework CoreFoundation")
            endif ()
            target_compile_definitions(${target} PRIVATE ARIAMIST_DESKTOP=1
                ARIAMIST_UPDATE_PUBLIC_KEY="${ARIAMIST_UPDATE_PUBLIC_KEY}")
        endif ()
        set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
        target_compile_definitions(${target} PRIVATE ARIAMIST_VERSION="${PROJECT_VERSION}" ARIAMIST_USE_MODULES=$<BOOL:${ARIAMIST_USE_MODULES}>)
        if (NOT EMSCRIPTEN)
            target_compile_definitions(${target} PRIVATE ARIAMIST_HAS_GIT=1)
        endif ()
        if (ARIAMIST_DESKTOP)
            target_compile_definitions(${target} PRIVATE ARIAMIST_HAS_PLUGINS=1)
        endif ()
        if (MSVC)
            target_compile_options(${target} PRIVATE /bigobj)
        endif ()
    endfunction()
    add_library(ariamist_core STATIC ${ARIAMIST_CORE_SOURCES})
    # Emscripten's -fPIC enables extra Wasm features (including mutable-globals).
    # Let the static core inherit the same PIC default as its module importers.
    if (NOT EMSCRIPTEN)
        set_target_properties(ariamist_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif ()
    target_include_directories(ariamist_core PUBLIC src)
    ariamist_configure_common(ariamist_core)
    if (ARIAMIST_USE_MODULES)
        set_property(TARGET ariamist_core PROPERTY CXX_SCAN_FOR_MODULES ON)
        target_sources(ariamist_core PUBLIC FILE_SET CXX_MODULES FILES
            src/agent/runtime.cppm src/storage/profile.cppm src/projects/tree.cppm
            src/config/providers.cppm src/workspace/access.cppm src/mcp/connection.cppm)
        if (ARIAMIST_DESKTOP)
            target_sources(ariamist_core PUBLIC FILE_SET CXX_MODULES FILES src/updates/updates.cppm)
        endif ()
    endif ()
    ariamist_configure_cpp(ariamist)
    target_link_libraries(ariamist PRIVATE ariamist_core)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildReport.cmake")
endif ()
huxerui_add_resources(ariamist
        ROOT resources
        NAMESPACE app
)

huxerui_configure_project_app(ariamist)

# Select the ecosystem libraries before AgentKit requests its bundled revisions.
ariamist_use_library(Media)
ariamist_use_library(AlphaVideo)
ariamist_use_library(Terminal)
ariamist_use_library(WebView)
ariamist_adapt_webview()
ariamist_use_library(CodeEditor)
ariamist_use_library(Charts)
if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
    target_compile_definitions(ariamist PRIVATE ARIAMIST_ALPHA_VIDEO=1)
endif ()
 ariamist_use_library(Markdown)
 ariamist_use_library(RichEditor)
 ariamist_adapt_richeditor()
ariamist_use_library(Speech)
if (NOT EMSCRIPTEN)
    # libgit2 probes struct stat nanosecond fields before adding -D_GNU_SOURCE.
    list(APPEND CMAKE_REQUIRED_DEFINITIONS "-D_GNU_SOURCE")
    unset(HAVE_STRUCT_STAT_ST_MTIM CACHE)
    unset(HAVE_STRUCT_STAT_ST_MTIMESPEC CACHE)
    unset(HAVE_STRUCT_STAT_ST_MTIME_NSEC CACHE)
    ariamist_use_library(Git)
    if (IOS AND NOT HUXERUI_LIBRARY_GRAPH_ONLY)
        # libgit2 uses the SDK's zlib. Keep it explicit so HuxerUI writes -lz
        # to the Xcode shell's link.rsp when merging the static archives.
        target_link_libraries(ariamist PRIVATE z)
    endif ()
    # libgit2 sets these as global cache entries during its configure. Keep later
    # third-party C libraries on the compiler default instead of strict C90.
    unset(CMAKE_C_STANDARD CACHE)
    unset(CMAKE_C_EXTENSIONS CACHE)
endif ()
if (ARIAMIST_DESKTOP)
    if (APPLE OR WIN32)
        ariamist_resolve(ScreenCapture "https://github.com/HuxerUI/Lib-ScreenCapture.git")
        huxerui_use_library(ariamist TARGET HuxerUI::DesktopCapture
                URL "https://github.com/HuxerUI/Lib-ScreenCapture.git" COMMIT "${ScreenCapture_REVISION}")
    endif ()
    # Office and PluginKit reuse this target when present, otherwise each requests a pinned revision.
    ariamist_use_library(Archive)
    ariamist_use_library(Office)
    target_link_libraries(ariamist_core PRIVATE HuxerUI::Office)
    if (MSVC AND TARGET huxerui_office)
        # The generated Office ribbon exceeds the standard COFF section limit (C1128).
        target_compile_options(huxerui_office PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/bigobj>")
    endif ()
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET huxerui_print)
        # GNU extensions define linux as a macro, colliding with the SDK namespace.
        target_compile_options(huxerui_print PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Ulinux>")
    endif ()
    if (APPLE)
        target_link_libraries(ariamist PRIVATE "-framework CoreGraphics" "-framework ImageIO")
    else ()
        ariamist_use_library(PDF)
        huxerui_pdf_copy_runtime(ariamist)
        if (HUXERUI_PDF_RUNTIME_FILE)
            huxerui_add_runtime_dependencies(ariamist FILES "${HUXERUI_PDF_RUNTIME_FILE}")
        elseif (NOT WIN32)
            # PDFium is imported as UNKNOWN, so automatic shared-target discovery cannot see it.
            huxerui_add_runtime_dependencies(ariamist SEARCH_DIRECTORIES "$<TARGET_FILE_DIR:PDFium::PDFium>")
        endif ()
    endif ()
    set(HPK_BUILD_GENERATOR OFF CACHE BOOL "" FORCE)
    ariamist_use_library(PluginKit)
    if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
        hpk_add_sdk(ariamist HEADERS src/plugins/contract.h BASE_DIRECTORY src/plugins)
    endif ()
endif ()
if (NOT EMSCRIPTEN)
    set(HUXERUI_LOCALNETWORK_BUILD_WEB_BRIDGE OFF CACHE BOOL "Ariamist uses native paired streams")
    ariamist_use_library(LocalNetwork)
    if (IOS AND NOT HUXERUI_LIBRARY_GRAPH_ONLY)
        # ZXing imports Threads in a child directory. HuxerUI walks the link
        # graph here and would otherwise emit -lThreads::Threads in link.rsp.
        find_package(Threads REQUIRED)
    endif ()
    ariamist_use_library(QRCode)
    if (ANDROID OR IOS OR HUXERUI_LIBRARY_GRAPH_ONLY)
        ariamist_use_library(AudioCapture)
        ariamist_use_library(Camera)
    endif ()
endif ()
set(ARIAMIST_AGENTKIT_PATH "" CACHE PATH "Optional local Lib-AgentKit checkout")
if (ARIAMIST_AGENTKIT_PATH)
    file(APPEND "${ARIAMIST_REPORT}" "AgentKit local override\n")
    huxerui_use_library(ariamist TARGET HuxerUI::AgentKit PATH "${ARIAMIST_AGENTKIT_PATH}")
else ()
    ariamist_use_library(AgentKit)
    ariamist_adapt_agentkit()
endif ()

if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
    # A package found in AgentKit's subdirectory can be scoped to that directory.
    if (NOT TARGET nlohmann_json::nlohmann_json)
        find_package(nlohmann_json 3.12 REQUIRED)
    endif ()
    target_link_libraries(ariamist PRIVATE nlohmann_json::nlohmann_json)
    target_link_libraries(ariamist_core PUBLIC HuxerUI::AgentKit nlohmann_json::nlohmann_json)
    if (TARGET HuxerUI::huxerui)
        target_link_libraries(ariamist_core PUBLIC HuxerUI::huxerui)
    elseif (TARGET HuxerUI::huxerui_static)
        target_link_libraries(ariamist_core PUBLIC HuxerUI::huxerui_static)
    endif ()
endif ()

if (ARIAMIST_DESKTOP)
    ariamist_use_library(DesktopUpdater)
    if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
        if (APPLE AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            # The macOS SDK's CF_ENUM expansion uses an extended enum typedef in C++.
            get_target_property(updater_target HuxerUI::DesktopUpdater ALIASED_TARGET)
            target_compile_options(${updater_target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wno-error=elaborated-enum-base>")
        endif ()
        target_link_libraries(ariamist_core PUBLIC HuxerUI::DesktopUpdater)
    endif ()
    add_executable(ariamist_release EXCLUDE_FROM_ALL tools/release/main.cpp tools/release/manifest.cpp)
    target_compile_definitions(ariamist_release PRIVATE ARIAMIST_USE_MODULES=$<BOOL:${ARIAMIST_USE_MODULES}>)
    if (ARIAMIST_USE_MODULES)
        set_property(TARGET ariamist_release PROPERTY CXX_SCAN_FOR_MODULES ON)
        target_sources(ariamist_release PRIVATE FILE_SET CXX_MODULES FILES tools/release/manifest.cppm)
    endif ()
    target_compile_features(ariamist_release PRIVATE cxx_std_23)
    set_target_properties(ariamist_release PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(ariamist_release PRIVATE HuxerUI::DesktopUpdater HuxerUI::huxerui nlohmann_json::nlohmann_json)
endif ()

if (EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
    if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
        get_target_property(ARIAMIST_AGENTKIT_ROOT HuxerUI::AgentKit SOURCE_DIR)
        target_sources(ariamist PRIVATE platform/web/profile.cpp platform/web/notifications.cpp)
        target_include_directories(ariamist PRIVATE "${ARIAMIST_AGENTKIT_ROOT}/support" platform/web)
        target_include_directories(ariamist_core PRIVATE "${ARIAMIST_AGENTKIT_ROOT}/support" platform/web)
        target_compile_definitions(ariamist PRIVATE ARIAMIST_WEB_STORAGE=1)
        target_compile_definitions(ariamist_core PUBLIC ARIAMIST_WEB_STORAGE=1)
    endif ()
else ()
    ariamist_use_library(SQLite)
    ariamist_use_library(SecureStorage)
    if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
        if (APPLE)
            # Darwin needs this opt-in before any header transitively includes string.h.
            get_target_property(storage_target HuxerUI::SecureStorage ALIASED_TARGET)
            target_compile_definitions(${storage_target} PRIVATE __STDC_WANT_LIB_EXT1__=1)
        endif ()
        target_compile_definitions(ariamist PRIVATE ARIAMIST_HAS_VAULT=1)
        target_compile_definitions(ariamist_core PUBLIC ARIAMIST_HAS_VAULT=1)
        get_target_property(ARIAMIST_AGENTKIT_ROOT HuxerUI::AgentKit SOURCE_DIR)
        add_library(ariamist_sqlite STATIC "${ARIAMIST_AGENTKIT_ROOT}/support/sqlite_session_store.cpp")
        target_include_directories(ariamist_sqlite PUBLIC "${ARIAMIST_AGENTKIT_ROOT}/support")
        target_link_libraries(ariamist_sqlite PUBLIC HuxerUI::AgentKitRuntime HuxerUI::SQLite PRIVATE HuxerUI::huxerui)
        target_compile_features(ariamist_sqlite PUBLIC cxx_std_23)
        target_compile_definitions(ariamist_sqlite INTERFACE ARIAMIST_HAS_SQLITE=1)
        target_link_libraries(ariamist_core PUBLIC ariamist_sqlite HuxerUI::SecureStorage)
        target_link_libraries(ariamist PRIVATE ariamist_sqlite)
    endif ()
endif ()

if (ARIAMIST_BUILD_TESTS AND NOT HUXERUI_LIBRARY_GRAPH_ONLY)
    enable_testing()
    if (NOT TARGET HuxerUI::testing)
        find_package(HuxerUI CONFIG REQUIRED COMPONENTS testing)
    endif ()
    add_executable(ariamist_tests tests/app_test.cpp ${ARIAMIST_UI_SHARED_SOURCES})
    target_link_libraries(ariamist_tests PRIVATE ariamist_core)
    target_include_directories(ariamist_tests PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/huxerui-resources/ariamist/include")
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_definitions(ariamist_tests PRIVATE ARIAMIST_PROCESS_TESTS=1)
        target_sources(ariamist_tests PRIVATE tests/protocols.cpp tests/bindings.cpp tests/mcp.cpp tests/catalog.cpp tests/images.cpp tests/presets.cpp tests/exchange.cpp
                tests/workspace.cpp tests/review.cpp platform/linux/mcp.cpp platform/linux/notifications.cpp platform/linux/window.cpp
                tests/web_profile.cpp platform/web/profile.cpp)
        target_include_directories(ariamist_tests PRIVATE platform/web)
    endif ()
    huxerui_enable_codegen(ariamist_tests)
    ariamist_configure_cpp(ariamist_tests)
    target_link_libraries(ariamist_tests PRIVATE HuxerUI::testing HuxerUI::AgentKit HuxerUI::Charts HuxerUI::Markdown
            HuxerUI::Terminal HuxerUI::WebView HuxerUI::CodeEditor HuxerUI::Speech nlohmann_json::nlohmann_json)
    if (NOT EMSCRIPTEN)
        target_link_libraries(ariamist_tests PRIVATE HuxerUI::Git HuxerUI::LocalNetwork HuxerUI::QRCode)
    endif ()
    if (ARIAMIST_DESKTOP)
        if (WIN32)
            target_sources(ariamist_tests PRIVATE platform/windows/addresses.cpp)
        else ()
            target_sources(ariamist_tests PRIVATE platform/linux/addresses.cpp)
        endif ()
        if (APPLE OR WIN32)
            target_link_libraries(ariamist_tests PRIVATE HuxerUI::DesktopCapture)
        endif ()
        if (APPLE)
            target_sources(ariamist_tests PRIVATE platform/macos/computer.cpp)
        elseif (WIN32)
            target_sources(ariamist_tests PRIVATE platform/windows/computer.cpp)
        else ()
            target_sources(ariamist_tests PRIVATE platform/linux/computer.cpp)
        endif ()
        target_link_libraries(ariamist_tests PRIVATE HuxerUI::PluginKit)
        add_dependencies(ariamist_tests ariamist_release)
        target_link_libraries(ariamist_tests PRIVATE HuxerUI::DesktopUpdater HuxerUI::Office)
        if (APPLE)
            target_sources(ariamist_tests PRIVATE platform/macos/pdf.cpp)
            target_link_libraries(ariamist_tests PRIVATE "-framework CoreGraphics" "-framework ImageIO")
        else ()
            target_link_libraries(ariamist_tests PRIVATE HuxerUI::PDF)
            huxerui_pdf_copy_runtime(ariamist_tests)
        endif ()
        target_sources(ariamist_tests PRIVATE tests/directories.cpp tests/directory_policy.cpp)
        if (WIN32)
            target_sources(ariamist_tests PRIVATE platform/windows/workspace.cpp platform/windows/diagnostics.cpp platform/windows/window.cpp)
        endif ()
        add_test(NAME ariamist.directories COMMAND ariamist_tests directories)
        add_test(NAME ariamist.directory_policy COMMAND ariamist_tests directory_policy)
        set_tests_properties(ariamist.directories ariamist.directory_policy PROPERTIES TIMEOUT 30)
    endif ()
    if (TARGET ariamist_sqlite)
        target_link_libraries(ariamist_tests PRIVATE ariamist_sqlite HuxerUI::SecureStorage)
        target_compile_definitions(ariamist_tests PRIVATE ARIAMIST_HAS_VAULT=1)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_test(NAME ariamist.notifications COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/notifications.py" $<TARGET_FILE:ariamist_tests>)
            set_tests_properties(ariamist.notifications PROPERTIES TIMEOUT 40 SKIP_RETURN_CODE 77)
            add_test(NAME ariamist.release_manifest COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/release.py" $<TARGET_FILE:ariamist_release>)
            set_tests_properties(ariamist.release_manifest PROPERTIES TIMEOUT 45)
            add_test(NAME ariamist.signed_updates COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/signed_updates.py" $<TARGET_FILE:ariamist_tests> "${PROJECT_VERSION}")
            set_tests_properties(ariamist.signed_updates PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
            add_test(NAME ariamist.review COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/workspace.py" $<TARGET_FILE:ariamist_tests> review)
            add_test(NAME ariamist.projects COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/workspace.py" $<TARGET_FILE:ariamist_tests> projects)
            add_test(NAME ariamist.office COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/workspace.py" $<TARGET_FILE:ariamist_tests> office)
            set_tests_properties(ariamist.projects ariamist.review ariamist.office PROPERTIES TIMEOUT 65 SKIP_RETURN_CODE 77)
            foreach (scenario IN ITEMS protocols changes workspace updates mcp catalog images presets exchange web_profile)
                add_test(NAME ariamist.${scenario} COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/${scenario}.py" $<TARGET_FILE:ariamist_tests>)
                set_tests_properties(ariamist.${scenario} PROPERTIES TIMEOUT 65 SKIP_RETURN_CODE 77)
            endforeach ()
        endif ()
        set(storage_tests browser-control restart store interrupted migration upgrade metadata models locale schedules side-chat retry-input recovery)
        if (ARIAMIST_DESKTOP)
            list(APPEND storage_tests rewind computer-control)
        endif ()
        foreach (scenario IN LISTS storage_tests)
            add_test(NAME ariamist.${scenario} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/storage.py" $<TARGET_FILE:ariamist_tests> ${scenario})
            set_tests_properties(ariamist.${scenario} PROPERTIES TIMEOUT 40
                    ENVIRONMENT "ARIAMIST_API_KEY=;ARIAMIST_MODEL=;ARIAMIST_BASE_URL=")
        endforeach ()
        if (ARIAMIST_DESKTOP)
            set_tests_properties(ariamist.rewind PROPERTIES TIMEOUT 120)
        endif ()
    endif ()
    add_dependencies(ariamist_tests ariamist_huxerui_resources)
    target_compile_definitions(ariamist_tests PRIVATE
            ARIAMIST_TEST_THUMBNAIL="${CMAKE_CURRENT_SOURCE_DIR}/resources/images/ariamist.png"
            ARIAMIST_RESOURCES="$<TARGET_PROPERTY:ariamist,HUXERUI_RESOURCE_PACKAGE>")
    if (ARIAMIST_DESKTOP)
        add_test(NAME ariamist.connections COMMAND ariamist_tests connections)
        set_tests_properties(ariamist.connections PROPERTIES TIMEOUT 45
                ENVIRONMENT "ARIAMIST_API_KEY=;ARIAMIST_MODEL=;ARIAMIST_BASE_URL=")
    endif ()
    foreach (scenario IN ITEMS echo chat-media retry stream cancel queue-reorder queue-touch compact-stop commands failure shutdown capabilities switch pagination delete-dialog sidebar-swipe)
        add_test(NAME ariamist.${scenario} COMMAND ariamist_tests ${scenario})
        set_tests_properties(ariamist.${scenario} PROPERTIES TIMEOUT 30
                ENVIRONMENT "ARIAMIST_API_KEY=;ARIAMIST_MODEL=;ARIAMIST_BASE_URL=")
    endforeach ()
endif ()
