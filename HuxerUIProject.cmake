if (HUXERUI_PROJECT_PLAN_OUTPUT)
    get_filename_component(HUXERUI_PROJECT_PLAN_DIRECTORY
            "${HUXERUI_PROJECT_PLAN_OUTPUT}"
            DIRECTORY
    )
    file(MAKE_DIRECTORY "${HUXERUI_PROJECT_PLAN_DIRECTORY}")
    file(WRITE "${HUXERUI_PROJECT_PLAN_OUTPUT}" [=[
{
  "schema": 1,
  "kind": "app",
  "name": "ariamist",
  "id": "org.ariamist.app",
  "target": "ariamist"
}
]=])
endif ()

if (HUXERUI_PROJECT_PLAN_ONLY)
    return()
endif ()

include("${CMAKE_CURRENT_LIST_DIR}/cmake/Dependencies.cmake")

if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
    enable_language(CXX)
    if (WIN32)
        enable_language(RC)
    elseif (APPLE)
        enable_language(OBJCXX)
        # Upstream Clang 23 can emit objc_msgSendClass$ stubs that the Xcode
        # linker cannot resolve. All Apple bindings need the older dispatch ABI.
        if (CMAKE_OBJCXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_OBJCXX_COMPILER_VERSION VERSION_GREATER_EQUAL 23)
            add_compile_options("$<$<COMPILE_LANGUAGE:OBJCXX>:-fno-objc-msgsend-class-selector-stubs>")
        endif ()
    endif ()
endif ()

if (NOT TARGET HuxerUI::huxerui AND NOT TARGET HuxerUI::huxerui_static)
    # Huxer Design landed after the 0.8.0 binary SDK. Keep the CLI and the
    # framework separate until an SDK release includes the new theme.
    set(HUXERUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(HUXERUI_BUILD_TESTING_LIBRARY "${ARIAMIST_BUILD_TESTS}" CACHE BOOL "" FORCE)
    set(HUXERUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    if (WIN32 OR (APPLE AND NOT IOS) OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Desktop PluginKit packages share one HuxerUI runtime with the host.
        set(HUXERUI_BUILD_SHARED ON CACHE BOOL "" FORCE)
        set(HUXERUI_BUILD_STATIC OFF CACHE BOOL "" FORCE)
    else ()
        set(HUXERUI_BUILD_SHARED OFF CACHE BOOL "" FORCE)
        set(HUXERUI_BUILD_STATIC ON CACHE BOOL "" FORCE)
    endif ()
    include(FetchContent)
    if (ANDROID AND ARIAMIST_ANDROID_FRAMEWORK_REVISION)
        # Gradle uses the graph's Java sources. Compile JNI from that same checkout.
        set(FETCHCONTENT_SOURCE_DIR_ARIAMIST_HUXERUI "${HUXERUI_HOME}")
        set(HuxerUI_REVISION "${ARIAMIST_ANDROID_FRAMEWORK_REVISION}")
        file(APPEND "${ARIAMIST_REPORT}" "HuxerUI ${HuxerUI_REVISION}\n")
    else ()
        ariamist_resolve(HuxerUI "https://github.com/HuxerUI/HuxerUI.git")
    endif ()
    FetchContent_Declare(ariamist_huxerui
            GIT_REPOSITORY https://github.com/HuxerUI/HuxerUI.git
            GIT_TAG "${HuxerUI_REVISION}"
    )
    FetchContent_MakeAvailable(ariamist_huxerui)
    if (NOT HUXERUI_LIBRARY_GRAPH_ONLY AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        ariamist_patch(HuxerUI "${ariamist_huxerui_SOURCE_DIR}" huxerui-wayland-picker.patch)
    endif ()
    if (NOT HUXERUI_LIBRARY_GRAPH_ONLY AND (WIN32 OR (APPLE AND NOT IOS) OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
        ariamist_patch(HuxerUI "${ariamist_huxerui_SOURCE_DIR}" huxerui-composition-report.patch)
        ariamist_patch(HuxerUI "${ariamist_huxerui_SOURCE_DIR}" huxerui-task-exception.patch)
    endif ()
    if (NOT HUXERUI_LIBRARY_GRAPH_ONLY AND WIN32)
        ariamist_patch(HuxerUI "${ariamist_huxerui_SOURCE_DIR}" huxerui-tray-icons.patch huxerui-tray-theme.patch)
    elseif (NOT HUXERUI_LIBRARY_GRAPH_ONLY AND APPLE AND NOT IOS)
        # GTK publishes a D-Bus menu whose appearance belongs to the desktop host.
        ariamist_patch(HuxerUI "${ariamist_huxerui_SOURCE_DIR}" huxerui-tray-theme.patch)
    endif ()
    if (HUXERUI_LIBRARY_GRAPH_ONLY AND HUXERUI_LIBRARY_GRAPH_OUTPUT)
        get_filename_component(graph_dir "${HUXERUI_LIBRARY_GRAPH_OUTPUT}" DIRECTORY)
        file(CONFIGURE OUTPUT "${graph_dir}/ariamist-framework.txt"
                CONTENT "@ariamist_huxerui_SOURCE_DIR@\n@HuxerUI_REVISION@\n" @ONLY)
    endif ()
    if (EMSCRIPTEN)
        # Track the transport implementation independently of unrelated framework updates.
        file(SHA256 "${ariamist_huxerui_SOURCE_DIR}/platform/web/web_http.cpp" web_http_hash)
        if (web_http_hash STREQUAL "95e33ade1bdb6d4b19a8232fc517f8cb792f4c83ce2c785b233838a3e36d7183"
                OR web_http_hash STREQUAL "c6e35bdaac498656adcc676fed2acc6e2e9ffbb0a7c99a308106fa342e5f6365")
            ariamist_patch(HuxerUI "${ariamist_huxerui_SOURCE_DIR}" huxerui-web-redirect.patch)
        endif ()
    endif ()
endif ()

if (NOT HUXERUI_LIBRARY_GRAPH_ONLY)
    if (WIN32)
        include("${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/huxerui.cmake" OPTIONAL)
    elseif (APPLE AND NOT IOS)
        include("${CMAKE_CURRENT_SOURCE_DIR}/platform/macos/huxerui.cmake" OPTIONAL)
    elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        include("${CMAKE_CURRENT_SOURCE_DIR}/platform/linux/huxerui.cmake" OPTIONAL)
    elseif (EMSCRIPTEN)
        include("${CMAKE_CURRENT_SOURCE_DIR}/platform/web/huxerui.cmake" OPTIONAL)
    endif ()
endif ()

function(huxerui_configure_project_app target_name)
    if (NOT TARGET ${target_name})
        message(FATAL_ERROR "huxerui_configure_project_app() target does not exist: ${target_name}")
    endif ()
    if (HUXERUI_LIBRARY_GRAPH_ONLY)
        return()
    endif ()

    get_target_property(HUXERUI_PROJECT_APP_INSTALL_COMPONENT
            ${target_name}
            HUXERUI_APPLICATION_INSTALL_COMPONENT
    )
    if (NOT HUXERUI_PROJECT_APP_INSTALL_COMPONENT
            OR HUXERUI_PROJECT_APP_INSTALL_COMPONENT MATCHES "-NOTFOUND$")
        message(FATAL_ERROR "HuxerUI application target is missing its install component: ${target_name}")
    endif ()

    if (COMMAND huxerui_configure_platform_app)
        huxerui_configure_platform_app(
                ${target_name}
                "${HUXERUI_PROJECT_APP_INSTALL_COMPONENT}"
        )
    endif ()
endfunction()
