# Keep this beside ariamist-dependencies.txt in each target build tree, including
# the native sub-builds managed by Gradle and Xcode.
if (EMSCRIPTEN)
    set(ariamist_target web)
elseif (ANDROID)
    set(ariamist_target android)
elseif (IOS)
    set(ariamist_target ios)
elseif (WIN32)
    set(ariamist_target windows)
elseif (APPLE)
    set(ariamist_target macos)
else ()
    string(TOLOWER "${CMAKE_SYSTEM_NAME}" ariamist_target)
endif ()
set(ariamist_arch "${CMAKE_SYSTEM_PROCESSOR}")
if (EMSCRIPTEN)
    math(EXPR ariamist_wasm_bits "8 * ${CMAKE_SIZEOF_VOID_P}")
    set(ariamist_arch "wasm${ariamist_wasm_bits}")
elseif (ANDROID)
    set(ariamist_arch "${ANDROID_ABI}")
elseif (CMAKE_OSX_ARCHITECTURES)
    set(ariamist_arch "${CMAKE_OSX_ARCHITECTURES}")
elseif (CMAKE_GENERATOR_PLATFORM)
    set(ariamist_arch "${CMAKE_GENERATOR_PLATFORM}")
endif ()

set(ariamist_update_key_digest "")
if (ARIAMIST_DESKTOP AND NOT ARIAMIST_UPDATE_PUBLIC_KEY STREQUAL "")
    string(SHA256 ariamist_update_key_digest "${ARIAMIST_UPDATE_PUBLIC_KEY}")
endif ()

file(WRITE "${CMAKE_BINARY_DIR}/ariamist-build.txt"
        "target=${ariamist_target}\n"
        "version=${PROJECT_VERSION}\n"
        "configuration=${CMAKE_BUILD_TYPE}\n"
        "system=${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_VERSION}\n"
        "architecture=${ariamist_arch}\n"
        "compiler=${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\n"
        "generator=${CMAKE_GENERATOR}\n"
        "cmake=${CMAKE_VERSION}\n"
        "modules=${ARIAMIST_USE_MODULES}\n"
        "tests=${ARIAMIST_BUILD_TESTS}\n"
        "update_key_sha256=${ariamist_update_key_digest}\n"
        "ndk=${CMAKE_ANDROID_NDK_VERSION}\n"
        "apple_deployment_target=${CMAKE_OSX_DEPLOYMENT_TARGET}\n"
        "windows_sdk=${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}\n")
