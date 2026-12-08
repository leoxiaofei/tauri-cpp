# Copyright 2019-2026 Tauri-C++ contributors
# SPDX-License-Identifier: MIT OR Apache-2.0
#
# CPack configuration for the HelloTauri example.
#
# Outputs (under <build>/packages):
#   Windows : HelloTauri-<version>-win64.exe (NSIS) and .zip
#   macOS   : HelloTauri.app (Bundle) and .tar.gz
#   Linux   : HelloTauri-<version>-Linux-<arch>.deb and .tar.gz
#
# Run with `cmake --build <build> --target package` or scripts/package.*.

include(GNUInstallDirs)

set(CPACK_PACKAGE_NAME "HelloTauri")
set(CPACK_PACKAGE_VENDOR "leoxiaofei")
set(CPACK_PACKAGE_CONTACT "leoxiaofei <leoxiaofei@users.noreply.github.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "HelloTauri - a tauri-cpp example application")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "HelloTauri")
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}/packages")
set(CPACK_PACKAGE_EXECUTABLES "HelloTauri;HelloTauri")
set(CPACK_SOURCE_PACKAGE_FILE_NAME "tauri-cpp-${PROJECT_VERSION}-src")

if(WIN32)
  find_program(MAKENSIS_EXECUTABLE
               NAMES makensis
               HINTS "C:/Program Files (x86)/NSIS" "C:/Program Files/NSIS")
  if(MAKENSIS_EXECUTABLE)
    set(CPACK_GENERATOR "NSIS;ZIP")
    message(STATUS "  packaging       : NSIS + ZIP (${MAKENSIS_EXECUTABLE})")
  else()
    set(CPACK_GENERATOR "ZIP")
    message(STATUS "  packaging       : ZIP only (install NSIS for an .exe installer)")
  endif()
  set(CPACK_NSIS_DISPLAY_NAME "HelloTauri")
  set(CPACK_NSIS_PACKAGE_NAME "HelloTauri")
  set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
  set(CPACK_NSIS_MODIFY_PATH ON)
  set(CPACK_NSIS_MUI_FINISHPAGE_RUN "HelloTauri.exe")
  set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
  set(CPACK_NSIS_MUI_ICON "${PROJECT_SOURCE_DIR}/packaging/macos/hello.ico")
  set(CPACK_NSIS_INSTALLED_ICON_NAME "HelloTauri.exe")
elseif(APPLE)
  # The install rules assemble HelloTauri.app/Contents/... directly, so the
  # DragNDrop generator only has to wrap that tree into a .dmg.
  set(CPACK_GENERATOR "DragNDrop;TGZ")
  file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/packaging")
  configure_file("${PROJECT_SOURCE_DIR}/packaging/macos/Info.plist.in"
                 "${CMAKE_BINARY_DIR}/packaging/Info.plist" @ONLY)
  set(CPACK_DMG_VOLUME_NAME "HelloTauri")
  message(STATUS "  packaging       : DMG (.app) + TGZ")
else()
  set(CPACK_GENERATOR "DEB;TGZ")
  set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
  set(CPACK_DEBIAN_PACKAGE_NAME "hellotauri")
  set(CPACK_DEBIAN_PACKAGE_MAINTAINER "leoxiaofei <leoxiaofei@users.noreply.github.com>")
  set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
  set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
  set(CPACK_DEBIAN_PACKAGE_DEPENDS
      "libgtk-3-0, libwebkit2gtk-4.1-0, libcurl4t64 | libcurl4, libx11-6, libayatana-appindicator3-1")
  set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "libayatana-appindicator3-1")
  message(STATUS "  packaging       : DEB + TGZ")
endif()

include(CPack)





