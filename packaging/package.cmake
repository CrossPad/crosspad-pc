# The one description of what a CrossPad package holds: `cmake --install
# --component app` lays it out, CPack wraps it (Windows: Inno Setup installer
# and zip; macOS: CrossPad.app in a .dmg; Linux: .deb; packaging/appimage.sh
# makes the AppImage from the same layout). Installing needs a Release build
# without BUILD_TESTING (the presets *-release).
#
# Only the "app" component: the fetched libraries have install rules of their own.

if(APPLE)
    set(_app CrossPad.app/Contents)
    set(_bindir ${_app}/MacOS)
    set(_datadir ${_app}/Resources)
elseif(WIN32)
    set(_bindir .)
    set(_datadir .)
else()
    set(_bindir bin)
    set(_datadir share/crosspad)
endif()

install(TARGETS CrossPad RUNTIME DESTINATION ${_bindir} COMPONENT app)
# Where pc_platform_find_assets() looks from the binary.
install(DIRECTORY "${CMAKE_SOURCE_DIR}/bin/assets/" DESTINATION ${_datadir}/assets COMPONENT app)
install(FILES LICENSE DESTINATION ${_datadir}/licenses COMPONENT app)
install(DIRECTORY LICENSES/ DESTINATION ${_datadir}/licenses COMPONENT app)

set(CPACK_PACKAGE_NAME CrossPad)
set(CPACK_PACKAGE_VENDOR CrossPad)
set(CPACK_PACKAGE_VERSION "${CP_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "CrossPad on the desktop")
set(CPACK_PACKAGE_INSTALL_DIRECTORY CrossPad)
# The names the self-updater looks for: src/updater/PcUpdater.cpp.
if(APPLE)
    list(LENGTH CMAKE_OSX_ARCHITECTURES _n_arch)
    if(_n_arch GREATER 1)
        set(_arch universal)
    elseif(CMAKE_OSX_ARCHITECTURES)
        set(_arch ${CMAKE_OSX_ARCHITECTURES})
    else()
        set(_arch ${CMAKE_SYSTEM_PROCESSOR})
    endif()
    set(CPACK_PACKAGE_FILE_NAME CrossPad-macOS-${_arch})
    set(CPACK_GENERATOR DragNDrop)
elseif(WIN32)
    set(CPACK_PACKAGE_FILE_NAME CrossPad-Windows-x64)
    set(CPACK_GENERATOR ZIP INNOSETUP)
else()
    set(CPACK_PACKAGE_FILE_NAME CrossPad-Linux-x86_64)
    set(CPACK_GENERATOR DEB)
endif()
set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${PROJECT_NAME};app;/")

if(APPLE)
    string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" CP_BUNDLE_VERSION "${CP_VERSION}")
    set(CP_MACOS_MINIMUM "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    if(NOT CP_MACOS_MINIMUM)
        set(CP_MACOS_MINIMUM 11.0)
    endif()
    configure_file(packaging/macos/Info.plist.in "${CMAKE_BINARY_DIR}/macos/Info.plist" @ONLY)
    # Also inside the binary, for bin/CrossPad run without the bundle: a
    # microphone or Bluetooth use without the texts ends the process.
    target_link_options(CrossPad PRIVATE
        "LINKER:-sectcreate,__TEXT,__info_plist,${CMAKE_BINARY_DIR}/macos/Info.plist")
    install(FILES "${CMAKE_BINARY_DIR}/macos/Info.plist" DESTINATION ${_app} COMPONENT app)

    set(_icns "${CMAKE_BINARY_DIR}/macos/CrossPad.icns")
    set(_iconset "${CMAKE_BINARY_DIR}/macos/CrossPad.iconset")
    set(_logo "${CP_GUI_DIR}/assets/crosspad.png")
    file(MAKE_DIRECTORY "${_iconset}")
    foreach(_size 16 32 128 256 512)
        math(EXPR _double "${_size} * 2")
        execute_process(COMMAND sips -z ${_size} ${_size} "${_logo}" --out "${_iconset}/icon_${_size}x${_size}.png"
                        OUTPUT_QUIET)
        execute_process(COMMAND sips -z ${_double} ${_double} "${_logo}" --out "${_iconset}/icon_${_size}x${_size}@2x.png"
                        OUTPUT_QUIET)
    endforeach()
    execute_process(COMMAND iconutil -c icns "${_iconset}" -o "${_icns}" COMMAND_ERROR_IS_FATAL ANY)
    install(FILES "${_icns}" DESTINATION ${_datadir} COMPONENT app)

    # Signs the staged bundle, last: ad hoc, or with CROSSPAD_CODESIGN_IDENTITY
    # (a Developer ID, for notarisation) from the environment.
    install(CODE "
        set(identity \"\$ENV{CROSSPAD_CODESIGN_IDENTITY}\")
        if(identity)
            set(sign --sign \"\${identity}\" --options runtime --timestamp
                     --entitlements \"${CMAKE_SOURCE_DIR}/packaging/macos/entitlements.plist\")
        else()
            set(sign --sign -)
        endif()
        execute_process(COMMAND codesign --force --deep \${sign}
                                \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/CrossPad.app\"
                        COMMAND_ERROR_IS_FATAL ANY)
    " COMPONENT app)
elseif(WIN32)
    # Whatever DLLs the build put beside the exe (a system SDL2, the Visual C++
    # runtime when it is not linked in) are part of the program.
    install(CODE "
        file(GLOB dlls \"${CMAKE_SOURCE_DIR}/bin/*.dll\")
        if(dlls)
            file(INSTALL \${dlls} DESTINATION \"\${CMAKE_INSTALL_PREFIX}\")
        endif()
    " COMPONENT app)
    # Installs for the current user, without administrator rights.
    set(CPACK_INNOSETUP_SETUP_PrivilegesRequired lowest)
    set(CPACK_INNOSETUP_SETUP_AppId "app.crosspad.pc")
    set(CPACK_INNOSETUP_SETUP_UninstallDisplayIcon "{app}\\\\CrossPad.exe")
    set(CPACK_INNOSETUP_SETUP_CloseApplications yes)
    set(CPACK_INNOSETUP_SETUP_AppMutex "CrossPad.Running")   # src/freertos_main.cpp
    set(CPACK_INNOSETUP_ICON_FILE "${CMAKE_SOURCE_DIR}/logo.ico")
    set(CPACK_INNOSETUP_USE_MODERN_WIZARD ON)
    set(CPACK_INNOSETUP_IGNORE_LICENSE_PAGE ON)
    set(CPACK_INNOSETUP_PROGRAM_MENU_FOLDER .)
    set(CPACK_PACKAGE_EXECUTABLES CrossPad CrossPad)
    set(CPACK_CREATE_DESKTOP_LINKS CrossPad)
    set(CPACK_INNOSETUP_RUN_EXECUTABLES CrossPad)
    # The installer beside the zip, told apart by its name.
    set(CPACK_PROJECT_CONFIG_FILE "${CMAKE_BINARY_DIR}/cpack_windows.cmake")
    file(WRITE "${CPACK_PROJECT_CONFIG_FILE}"
         "if(CPACK_GENERATOR STREQUAL \"INNOSETUP\")\n  string(APPEND CPACK_PACKAGE_FILE_NAME -Setup)\nendif()\n")
else()
    install(FILES CrossPad.desktop DESTINATION share/applications COMPONENT app)
    install(FILES scripts/linux/CrossPad.png DESTINATION share/icons/hicolor/256x256/apps COMPONENT app)
    set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
    set(CPACK_DEBIAN_PACKAGE_NAME crosspad)
    # dpkg sorts 0.4.0-dev.1 above 0.4.0, and 0.4.0~dev.1 below it.
    string(REPLACE "-" "~" CPACK_DEBIAN_PACKAGE_VERSION "${CP_VERSION}")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "CrossPad <https://github.com/CrossPad/crosspad-pc>")
    set(CPACK_DEBIAN_PACKAGE_SECTION sound)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    # Run, not linked: the updater's downloads, the virtual sinks without PipeWire.
    set(CPACK_DEBIAN_PACKAGE_DEPENDS curl)
    set(CPACK_DEBIAN_PACKAGE_RECOMMENDS pulseaudio-utils)
endif()

include(CPack)
