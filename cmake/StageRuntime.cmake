cmake_minimum_required(VERSION 3.21)

# APP 为已编译的工作台，BIN 为 UCRT64 的 bin，STAGE 专用于本次打包。
foreach(arg IN ITEMS APP BIN STAGE STEP_DIST)
    if(NOT DEFINED ${arg} OR "${${arg}}" STREQUAL "")
        message(FATAL_ERROR "缺少参数 -D${arg}=...")
    endif()
    get_filename_component(${arg} "${${arg}}" ABSOLUTE)
endforeach()
if(NOT EXISTS "${BIN}/objdump.exe" OR NOT EXISTS "${BIN}/Qt6Widgets.dll")
    message(FATAL_ERROR "BIN 必须指向完整的 UCRT64 Qt 工具链：${BIN}")
endif()
file(REAL_PATH "${BIN}" BIN)
if(NOT EXISTS "${BIN}/mosquitto.exe" OR IS_SYMLINK "${BIN}/mosquitto.exe")
    message(FATAL_ERROR "请在 MSYS2 UCRT64 安装 mingw-w64-ucrt-x86_64-mosquitto：${BIN}/mosquitto.exe")
endif()
get_filename_component(sdk "${BIN}" DIRECTORY)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(web "${root}/third_party/webview2")
set(plugins "${sdk}/share/qt6/plugins")

# 本机 MQTT 服务独立运行，和主程序一起作为递归依赖收集的入口。
get_filename_component(app_dir "${APP}" DIRECTORY)
set(sources "${APP}" "${app_dir}/WaveTrace-cli.exe" "${web}/WebView2Loader.dll" "${BIN}/mosquitto.exe")
set(targets WaveTrace.exe WaveTrace-cli.exe WebView2Loader.dll mosquitto.exe)
# Qt 动态加载的插件不会列在主程序的导入表中。
set(plugin_files platforms/qwindows.dll platforms/qoffscreen.dll
    networkinformation/qnetworklistmanager.dll tls/qschannelbackend.dll tls/qcertonlybackend.dll)
foreach(group IN ITEMS imageformats canbus styles)
    file(GLOB files LIST_DIRECTORIES false RELATIVE "${plugins}" "${plugins}/${group}/*.dll")
    if(NOT files)
        message(FATAL_ERROR "缺少 Qt 插件目录或文件：${plugins}/${group}")
    endif()
    list(APPEND plugin_files ${files})
endforeach()
foreach(name IN LISTS plugin_files)
    list(APPEND sources "${plugins}/${name}")
    list(APPEND targets "plugins/${name}")
endforeach()

# 只从指定 BIN 解析递归导入，避免打入程序旁或 PATH 中的另一套 Qt。
set(ENV{LC_ALL} C)
set(pending ${sources})
set(seen webview2loader.dll)
while(pending)
    list(POP_FRONT pending binary)
    execute_process(COMMAND "${BIN}/objdump.exe" -p "${binary}"
        OUTPUT_VARIABLE headers COMMAND_ERROR_IS_FATAL ANY)
    if(NOT headers MATCHES "file format pei-x86-64")
        message(FATAL_ERROR "需要 Windows x64 二进制文件：${binary}")
    endif()
    string(REGEX MATCHALL "DLL Name:[^\r\n]+" imports "${headers}")
    foreach(line IN LISTS imports)
        string(REGEX REPLACE "^DLL Name:[ \t]*" "" name "${line}")
        string(TOLOWER "${name}" key)
        if(NOT key MATCHES "^[a-z0-9_.+-]+[.]dll$")
            message(FATAL_ERROR "${binary} 的导入名称无效：${name}")
        endif()
        if(key IN_LIST seen OR key MATCHES "^(api|ext)-ms-")
            continue()
        endif()
        list(APPEND seen "${key}")
        if(EXISTS "${BIN}/${name}")
            file(REAL_PATH "${BIN}/${name}" dll)
            cmake_path(IS_PREFIX BIN "${dll}" NORMALIZE in_bin)
            if(NOT in_bin)
                message(FATAL_ERROR "依赖文件位于工具链外：${dll}")
            endif()
            list(APPEND pending "${dll}")
            list(APPEND sources "${dll}")
            list(APPEND targets "${name}")
        elseif(NOT EXISTS "$ENV{SystemRoot}/System32/${name}")
            message(FATAL_ERROR "${binary} 缺少依赖：${name}")
        endif()
    endforeach()
    if(binary STREQUAL APP AND NOT "qt6widgets.dll" IN_LIST seen)
        message(FATAL_ERROR "主程序未导入 Qt6Widgets.dll，请使用工作台的 Release 版本")
    endif()
endwhile()
set(runtime_names ${targets})
list(REMOVE_ITEM runtime_names WaveTrace.exe)
list(SORT runtime_names CASE INSENSITIVE)
list(JOIN runtime_names "\n" runtime_list)
string(REPLACE "/" "\\" runtime_list "${runtime_list}")

# 按 SDK 原有目录保存许可证。ICU 在独立的版本号目录中提供许可文本。
set(licenses "${sdk}/share/licenses")
foreach(package IN ITEMS qt6-base qt6-serialport qt6-serialbus qt6-connectivity qt6-mqtt qt6-websockets
        mosquitto cjson openssl
        hidapi libgcc libstdc++ libwinpthread libb2 double-conversion pcre2 zlib zstd brotli
        bzip2 freetype harfbuzz graphite2 libpng libjpeg-turbo md4c glib2 gettext-runtime libiconv)
    file(GLOB_RECURSE files RELATIVE "${licenses}" "${licenses}/${package}/*")
    if(NOT files)
        message(FATAL_ERROR "缺少许可证：${licenses}/${package}")
    endif()
    foreach(name IN LISTS files)
        list(APPEND sources "${licenses}/${name}")
        list(APPEND targets "licenses/${name}")
    endforeach()
endforeach()
file(GLOB icu_licenses "${sdk}/share/icu/*/LICENSE")
if(NOT icu_licenses)
    message(FATAL_ERROR "缺少 ICU 许可证")
endif()
foreach(path IN LISTS icu_licenses)
    file(RELATIVE_PATH name "${sdk}/share" "${path}")
    list(APPEND sources "${path}")
    list(APPEND targets "licenses/${name}")
endforeach()
# SDK 的 LICENSE.txt 只声明双重授权。随包附上所选 EDL 1.0 的完整原文。
# https://github.com/eclipse-mosquitto/mosquitto/blob/v2.1.4/edl-v10
list(APPEND sources "${root}/installer/licenses/mosquitto/edl-v10.txt")
list(APPEND targets licenses/mosquitto/edl-v10.txt)
list(APPEND sources "${root}/installer/licenses/step/NOTICE.txt"
     "${STEP_DIST}/license.occt-import-js.txt" "${STEP_DIST}/license.occt.txt")
list(APPEND targets licenses/step/NOTICE.txt licenses/step/license.occt-import-js.txt licenses/step/license.occt.txt)
list(APPEND sources "${web}/LICENSE.txt" "${web}/NOTICE.txt" "${root}/docs/quickstart.txt")
list(APPEND targets licenses/webview2/LICENSE.txt licenses/webview2/NOTICE.txt README.txt)

# 打包独立的 MCU 采集库，不带内核、编译产物和测试固件。
file(GLOB_RECURSE rtos_sources RELATIVE "${root}" "${root}/integrations/freertos/*.c"
    "${root}/integrations/freertos/*.h" "${root}/integrations/freertos/*.md")
foreach(name IN LISTS rtos_sources)
    list(APPEND sources "${root}/${name}")
    list(APPEND targets "${name}")
endforeach()

# 允许重复构建，但不把上次残留或用户放入的额外文件打进发布包。
file(GLOB_RECURSE extra RELATIVE "${STAGE}" "${STAGE}/*")
list(REMOVE_ITEM extra ${targets} qt.conf THIRD-PARTY-NOTICES.txt)
if(extra)
    message(FATAL_ERROR "请使用干净的 STAGE，发现清单外文件：${extra}")
endif()
foreach(source target IN ZIP_LISTS sources targets)
    get_filename_component(folder "${STAGE}/${target}" DIRECTORY)
    file(MAKE_DIRECTORY "${folder}")
    file(COPY_FILE "${source}" "${STAGE}/${target}" ONLY_IF_DIFFERENT)
endforeach()

# 只显示帮助，不监听端口。使用安装目录和系统 DLL 验证，防止 PATH 掩盖漏打包的依赖。
set(saved_path "$ENV{PATH}")
set(ENV{PATH} "$ENV{SystemRoot}/System32")
execute_process(COMMAND "${STAGE}/mosquitto.exe" -h WORKING_DIRECTORY "${STAGE}"
    OUTPUT_VARIABLE broker_help ERROR_QUIET RESULT_VARIABLE broker_result TIMEOUT 10)
execute_process(COMMAND "${STAGE}/WaveTrace-cli.exe" --version WORKING_DIRECTORY "${STAGE}"
    OUTPUT_VARIABLE cli_version ERROR_QUIET RESULT_VARIABLE cli_result TIMEOUT 10)
set(ENV{PATH} "${saved_path}")
if(NOT cli_result STREQUAL "0" OR NOT cli_version MATCHES "WaveTrace-cli [0-9]+[.][0-9]+[.][0-9]+")
    message(FATAL_ERROR "运行目录中的命令行工具无法独立启动，返回值：${cli_result}")
endif()
if(NOT broker_result STREQUAL "0" OR NOT broker_help MATCHES "mosquitto version ([0-9]+[.][0-9]+[.][0-9]+)")
    message(FATAL_ERROR "运行目录中的 Mosquitto 无法独立启动，返回值：${broker_result}")
endif()
set(broker_version "${CMAKE_MATCH_1}")

file(CONFIGURE OUTPUT "${STAGE}/qt.conf" CONTENT "[Paths]\nPrefix=.\nPlugins=plugins\n" NEWLINE_STYLE CRLF)
file(STRINGS "${root}/native/release.h" version REGEX "^#define WAVETRACE_VERSION ")
string(REGEX REPLACE "^[^\"]*\"([^\"]+)\".*" "\\1" version "${version}")
file(CONFIGURE OUTPUT "${STAGE}/THIRD-PARTY-NOTICES.txt" CONTENT [=[WaveTrace @version@ for Windows x64
Keep the executables, adjacent DLLs, qt.conf, plugins and licenses together.
The licenses directory includes third-party notices from the MSYS2 UCRT64 SDK.
Qt runtime modules include Qt Base, Qt Serial Port, Qt Serial Bus, Qt Bluetooth, Qt MQTT and Qt WebSockets.
Qt TLS uses Windows Schannel. Hardware adapters may require their own vendor drivers.
The HTML dashboard uses the Windows WebView2 Runtime and the Microsoft WebView2 loader.
The STEP viewer uses occt-import-js and Open CASCADE Technology. See licenses/step/NOTICE.txt.

Local MQTT broker
Eclipse Mosquitto @broker_version@ (mosquitto.exe and libmosquitto_common.dll)
Copyright (c) 2009-2021 Roger Light and contributors.
Distributed under the Eclipse Distribution License 1.0 (EDL-1.0).
See licenses/mosquitto/LICENSE.txt and licenses/mosquitto/edl-v10.txt.
Source: https://github.com/eclipse-mosquitto/mosquitto/tree/v@broker_version@
cJSON (MIT) - licenses/cjson/LICENSE
OpenSSL (Apache-2.0) - licenses/openssl/LICENSE

Bundled runtime files
@runtime_list@
]=] @ONLY NEWLINE_STYLE CRLF)
list(LENGTH targets count)
math(EXPR count "${count} + 2")
message(STATUS "WaveTrace ${version} 运行目录已就绪，共 ${count} 个文件")
