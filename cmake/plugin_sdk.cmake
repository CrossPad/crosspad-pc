# The SDK for native apps (sdk/native, docs/runtime-apps.md): in the build tree
# as <build>/sdk, and by `cmake --install <build> --component sdk --prefix P`
# with the headers it takes, for use without this source tree.
#
# The ABI string is made of the headers themselves: a CrossPad with other code
# behind the same headers still loads the app.

set(_sdk_definitions
    USE_LVGL=1 PLATFORM_PC=1 USE_FREERTOS=1 LV_CONF_INCLUDE_SIMPLE
    CP_LCD_HOR_RES=320 CP_LCD_VER_RES=240 CROSSPAD_MAX_APPS=${CROSSPAD_MAX_APPS}
    ARDUINOJSON_STRING_LENGTH_SIZE=4)

file(GLOB_RECURSE _sdk_headers
    "${CP_CORE_DIR}/include/*.h*" "${CP_GUI_DIR}/include/*.h*" "${CP_LVGL_DIR}/src/*.h")
list(APPEND _sdk_headers "${CMAKE_SOURCE_DIR}/lv_conf.h")
set(_sdk_hash "${_sdk_definitions}")
foreach(_h ${_sdk_headers})
    file(SHA1 "${_h}" _one)
    string(APPEND _sdk_hash "${_one}")
endforeach()
string(SHA1 _sdk_hash "${_sdk_hash}")
string(SUBSTRING "${_sdk_hash}" 0 12 CROSSPAD_PLUGIN_ABI)

set(_sdk_src "${CMAKE_SOURCE_DIR}/sdk/native")
configure_file("${_sdk_src}/crosspad_plugin_abi.h.in" "${CMAKE_BINARY_DIR}/generated/crosspad_plugin_abi.h" @ONLY)

set(_sdk_includes "${CMAKE_BINARY_DIR}/generated" "${_sdk_src}" "${CP_CORE_DIR}/include" "${CP_GUI_DIR}/include"
                  "${CP_LVGL_DIR}" "${CMAKE_SOURCE_DIR}" "${arduinojson_SOURCE_DIR}/src")
configure_file("${_sdk_src}/CrossPadPluginConfig.cmake.in" "${CMAKE_BINARY_DIR}/sdk/CrossPadPluginConfig.cmake" @ONLY)

set(_sdk_includes "\${CMAKE_CURRENT_LIST_DIR}/include;\${CMAKE_CURRENT_LIST_DIR}/include/lvgl")
configure_file("${_sdk_src}/CrossPadPluginConfig.cmake.in" "${CMAKE_BINARY_DIR}/sdk/install/CrossPadPluginConfig.cmake" @ONLY)
set(_to share/cmake/CrossPadPlugin)
install(FILES "${CMAKE_BINARY_DIR}/sdk/install/CrossPadPluginConfig.cmake" DESTINATION ${_to} COMPONENT sdk EXCLUDE_FROM_ALL)
install(FILES "${CMAKE_BINARY_DIR}/generated/crosspad_plugin_abi.h" "${_sdk_src}/crosspad_plugin.h"
              "${CMAKE_SOURCE_DIR}/lv_conf.h" "${CMAKE_SOURCE_DIR}/lv_assert_crosspad.h"
        DESTINATION ${_to}/include COMPONENT sdk EXCLUDE_FROM_ALL)
install(DIRECTORY "${CP_CORE_DIR}/include/" "${CP_GUI_DIR}/include/" "${arduinojson_SOURCE_DIR}/src/"
        DESTINATION ${_to}/include COMPONENT sdk EXCLUDE_FROM_ALL)
install(FILES "${CP_LVGL_DIR}/lvgl.h" "${CP_LVGL_DIR}/lv_version.h" DESTINATION ${_to}/include/lvgl COMPONENT sdk EXCLUDE_FROM_ALL)
install(DIRECTORY "${CP_LVGL_DIR}/src" DESTINATION ${_to}/include/lvgl COMPONENT sdk EXCLUDE_FROM_ALL
        FILES_MATCHING PATTERN "*.h")
