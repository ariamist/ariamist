function(huxerui_configure_platform_app target_name install_component)
    if (NOT TARGET ${target_name})
        message(FATAL_ERROR "huxerui_configure_platform_app() target does not exist: ${target_name}")
    endif ()
    if (NOT HUXERUI_PACKAGE)
        return()
    endif ()

    set(package_directory usr)
    if (HUXERUI_LINUX_SYSTEM_PACKAGE)
        set(package_directory "usr/lib/ariamist")
        install(TARGETS ${target_name}
                RUNTIME DESTINATION "${package_directory}/bin"
                COMPONENT "${install_component}"
        )
        # Keep resources and the private runtime beside the executable. Both
        # package managers own the relative link, including on uninstall.
        set(launcher_dir "${CMAKE_CURRENT_BINARY_DIR}/huxerui-package/bin")
        file(MAKE_DIRECTORY "${launcher_dir}")
        file(RELATIVE_PATH launcher_target "/usr/bin" "/${package_directory}/bin/${target_name}")
        file(CREATE_LINK "${launcher_target}" "${launcher_dir}/ariamist" SYMBOLIC)
        install(FILES "${launcher_dir}/ariamist" DESTINATION usr/bin COMPONENT "${install_component}")
        # The system package path skips the AppImage dependency scanner. PDFium
        # comes from the SDK and must be in the app's private runtime directory.
        install(FILES "$<TARGET_FILE:PDFium::PDFium>"
                DESTINATION "${package_directory}/lib" COMPONENT "${install_component}")
        install(FILES "$<TARGET_FILE_DIR:PDFium::PDFium>/../LICENSE"
                DESTINATION "usr/share/doc/ariamist/pdfium" COMPONENT "${install_component}")
        install(DIRECTORY "$<TARGET_FILE_DIR:PDFium::PDFium>/../licenses"
                DESTINATION "usr/share/doc/ariamist/pdfium" COMPONENT "${install_component}")
        set(huxerui_runtime_target "")
        foreach (candidate HuxerUI::huxerui huxerui)
            if (TARGET ${candidate})
                get_target_property(aliased ${candidate} ALIASED_TARGET)
                if (aliased)
                    set(candidate ${aliased})
                endif ()
                get_target_property(kind ${candidate} TYPE)
                if (kind STREQUAL "SHARED_LIBRARY")
                    set(huxerui_runtime_target ${candidate})
                endif ()
                break()
            endif ()
        endforeach ()
        set_target_properties(${target_name} PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
        if (huxerui_runtime_target)
            install(TARGETS ${huxerui_runtime_target}
                    LIBRARY DESTINATION "${package_directory}/lib"
                    COMPONENT "${install_component}"
            )
        endif ()
    else ()
        install(TARGETS ${target_name}
                RUNTIME DESTINATION "${package_directory}/bin"
                COMPONENT "${install_component}"
        )
        _huxerui_install_runtime_dependencies(${target_name} "${install_component}"
                "${package_directory}" "bin/$<TARGET_FILE_NAME:${target_name}>"
        )
    endif ()
    get_target_property(HUXERUI_LINUX_APP_RESOURCES
            ${target_name}
            HUXERUI_RESOURCE_PACKAGE
    )
    if (HUXERUI_LINUX_APP_RESOURCES
            AND NOT HUXERUI_LINUX_APP_RESOURCES MATCHES "-NOTFOUND$")
        install(DIRECTORY "${HUXERUI_LINUX_APP_RESOURCES}/"
                DESTINATION "${package_directory}/bin/$<TARGET_FILE_BASE_NAME:${target_name}>.resources"
                COMPONENT "${install_component}"
        )
    endif ()
    if (HUXERUI_LINUX_SYSTEM_PACKAGE)
        set(repository_files "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../site/public")
        install(FILES "${repository_files}/ariamist.asc" "${repository_files}/install.sh"
                DESTINATION usr/share/ariamist COMPONENT "${install_component}")
        file(READ "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/package/ariamist.desktop" desktop_entry)
        string(REGEX REPLACE "(^|\n)Exec=[^\n]*" "\\1Exec=/${package_directory}/bin/$<TARGET_FILE_NAME:${target_name}>"
                desktop_entry "${desktop_entry}")
        string(REGEX REPLACE "(^|\n)Icon=[^\n]*" "\\1Icon=org.ariamist.app" desktop_entry "${desktop_entry}")
        set(installed_desktop_entry "${CMAKE_CURRENT_BINARY_DIR}/huxerui-package/$<CONFIG>/org.ariamist.app.desktop")
        file(GENERATE OUTPUT "${installed_desktop_entry}" CONTENT "${desktop_entry}")
        install(FILES "${installed_desktop_entry}" DESTINATION usr/share/applications COMPONENT "${install_component}")
        install(FILES "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/package/ariamist.svg"
                DESTINATION usr/share/icons/hicolor/scalable/apps
                RENAME "org.ariamist.app.svg" COMPONENT "${install_component}")
        file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/huxerui-package/LinuxCPack.cmake" CONTENT [=[
set(CPACK_PACKAGE_NAME "ariamist")
set(CPACK_PACKAGE_VENDOR "Ariamist")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Ariamist")
set(CPACK_PACKAGE_DESCRIPTION "Ariamist")
set(CPACK_PACKAGING_INSTALL_PREFIX "/")
set(CPACK_PACKAGE_RELOCATABLE OFF)

set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Ariamist")
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "@CMAKE_CURRENT_FUNCTION_LIST_DIR@/package/postinst")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "librsvg2-common, libgtk-4-media-gstreamer, gstreamer1.0-plugins-good")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "gstreamer1.0-libav, gstreamer1.0-pipewire, ssh-askpass-gnome | ssh-askpass")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)

set(CPACK_RPM_PACKAGE_DESCRIPTION "Ariamist")
set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE "@CMAKE_CURRENT_FUNCTION_LIST_DIR@/package/rpm_post.sh")
set(CPACK_RPM_PACKAGE_REQUIRES "gtk4 >= 4.14")
set(CPACK_RPM_PACKAGE_RECOMMENDS "openssh-askpass pipewire-gstreamer")
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
        /usr/share/applications /usr/share/icons /usr/share/icons/hicolor
        /usr/share/icons/hicolor/scalable /usr/share/icons/hicolor/scalable/apps)
set(HUXERUI_PACKAGE_APP_DIRECTORY "@package_directory@")
set(CPACK_PRE_BUILD_SCRIPTS "@CMAKE_CURRENT_FUNCTION_LIST_DIR@/package/rpm_dependencies.cmake")
]=] @ONLY)
        return()
    endif ()
    install(PROGRAMS "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/package/AppRun"
            DESTINATION .
            COMPONENT "${install_component}"
    )
    install(FILES
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/package/ariamist.desktop"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/package/ariamist.svg"
            DESTINATION .
            COMPONENT "${install_component}"
    )
endfunction()
