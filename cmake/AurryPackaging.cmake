# ============================================================================
# AurryPackaging.cmake
# Cross-platform minimal-intrusion RPATH, optional macOS .app bundle, and
# portable deployment target (deploy_portable) using macdeployqt / windeployqt.
# ============================================================================

include(GNUInstallDirs)

option(AURRY_MACOS_BUNDLE
    "Build aurry as a macOS .app bundle (OFF preserves build/aurry for CLI & test runs)"
    OFF)

option(AURRY_WIN32_GUI_SUBSYSTEM
    "Build aurry as a WIN32 GUI subsystem executable on Windows"
    OFF)

function(aurry_configure_executable_packaging target_name)
    # Locate Qt6 bin directory portably from Qt6::qmake (never hardcoded)
    set(_qt6_bin_dir "")
    if(TARGET Qt6::qmake)
        get_target_property(_qmake_exe Qt6::qmake IMPORTED_LOCATION)
        if(_qmake_exe)
            get_filename_component(_qt6_bin_dir "${_qmake_exe}" DIRECTORY)
        endif()
    endif()

    if(APPLE)
        set_target_properties(${target_name} PROPERTIES
            MACOSX_RPATH ON
            BUILD_WITH_INSTALL_RPATH OFF
            INSTALL_RPATH "@executable_path/../Frameworks;@executable_path/../lib"
        )
        set_property(TARGET ${target_name} APPEND PROPERTY
            BUILD_RPATH "@executable_path/../Frameworks"
        )

        set(AURRY_BUNDLE_EXECUTABLE "${target_name}")
        set(_info_plist "${CMAKE_BINARY_DIR}/generated/AurryInfo.plist")
        configure_file(
            "${CMAKE_SOURCE_DIR}/cmake/Info.plist.in"
            "${_info_plist}"
            @ONLY
        )

        if(AURRY_MACOS_BUNDLE)
            set_target_properties(${target_name} PROPERTIES
                MACOSX_BUNDLE TRUE
                MACOSX_BUNDLE_INFO_PLIST "${_info_plist}"
            )
        endif()

        find_program(AURRY_MACDEPLOYQT_EXECUTABLE
            NAMES macdeployqt
            HINTS "${_qt6_bin_dir}"
        )

        set(_portable_root "${CMAKE_BINARY_DIR}/portable")
        set(_portable_app "${_portable_root}/Aurry.app")

        if(AURRY_MACDEPLOYQT_EXECUTABLE)
            if(AURRY_MACOS_BUNDLE)
                add_custom_target(deploy_portable
                    COMMAND ${CMAKE_COMMAND} -E rm -rf "${_portable_app}"
                    COMMAND ${CMAKE_COMMAND} -E make_directory "${_portable_root}"
                    COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:${target_name}>" "${_portable_app}"
                    COMMAND "${AURRY_MACDEPLOYQT_EXECUTABLE}" "${_portable_app}" -always-overwrite
                    DEPENDS ${target_name}
                    COMMENT "Deploying self-contained portable macOS bundle to ${_portable_app}"
                    VERBATIM
                )
            else()
                # Non-intrusive: wraps the flat build/aurry binary into portable/Aurry.app
                # without disturbing build/aurry CLI/test execution.
                add_custom_target(deploy_portable
                    COMMAND ${CMAKE_COMMAND} -E rm -rf "${_portable_app}"
                    COMMAND ${CMAKE_COMMAND} -E make_directory "${_portable_app}/Contents/MacOS"
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${target_name}>" "${_portable_app}/Contents/MacOS/${target_name}"
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_info_plist}" "${_portable_app}/Contents/Info.plist"
                    COMMAND "${AURRY_MACDEPLOYQT_EXECUTABLE}" "${_portable_app}" -always-overwrite
                    DEPENDS ${target_name}
                    COMMENT "Deploying self-contained portable macOS bundle to ${_portable_app}"
                    VERBATIM
                )
            endif()
        endif()
    elseif(WIN32)
        if(AURRY_WIN32_GUI_SUBSYSTEM)
            set_target_properties(${target_name} PROPERTIES WIN32_EXECUTABLE TRUE)
        endif()

        find_program(AURRY_WINDEPLOYQT_EXECUTABLE
            NAMES windeployqt windeployqt6
            HINTS "${_qt6_bin_dir}"
        )

        set(_portable_root "${CMAKE_BINARY_DIR}/portable")
        if(AURRY_WINDEPLOYQT_EXECUTABLE)
            add_custom_target(deploy_portable
                COMMAND ${CMAKE_COMMAND} -E rm -rf "${_portable_root}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${_portable_root}"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${target_name}>" "${_portable_root}/"
                COMMAND "${AURRY_WINDEPLOYQT_EXECUTABLE}"
                    --no-translations
                    --no-compiler-runtime
                    --no-system-d3d-compiler
                    --no-opengl-sw
                    "${_portable_root}/$<TARGET_FILE_NAME:${target_name}>"
                DEPENDS ${target_name}
                COMMENT "Deploying self-contained portable Windows package to ${_portable_root}"
                VERBATIM
            )
        endif()
    elseif(UNIX)
        set_target_properties(${target_name} PROPERTIES
            BUILD_WITH_INSTALL_RPATH OFF
            INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib"
        )
        set_property(TARGET ${target_name} APPEND PROPERTY
            BUILD_RPATH "$ORIGIN;$ORIGIN/../lib"
        )

        set(_portable_root "${CMAKE_BINARY_DIR}/portable")
        add_custom_target(deploy_portable
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${_portable_root}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_portable_root}/bin"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${target_name}>" "${_portable_root}/bin/"
            DEPENDS ${target_name}
            COMMENT "Staging portable Linux binary to ${_portable_root}/bin"
            VERBATIM
        )
    endif()

    install(TARGETS ${target_name}
        BUNDLE DESTINATION .
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endfunction()
