cmake_minimum_required(VERSION 3.21)

# project() 会立即试编译 C 和 C++。直接从 IDE 配置时也要先准备可写的临时目录。
if(CMAKE_HOST_WIN32)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/tmp")
    foreach(temp_var IN ITEMS TMPDIR TMP TEMP)
        set(ENV{${temp_var}} "${CMAKE_BINARY_DIR}/tmp")
    endforeach()
endif()

project(WaveTrace VERSION 2.1.0 LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network WebSockets SerialPort SerialBus Bluetooth Mqtt)
find_path(HID_INCLUDE hidapi/hidapi.h REQUIRED)
find_library(HID_LIB NAMES hidapi hidapi-hidraw REQUIRED)

if(APPLE)
    qt_add_executable(WaveTrace MACOSX_BUNDLE)
else()
    add_executable(WaveTrace WIN32)
endif()
add_subdirectory(native)
target_include_directories(WaveTrace PRIVATE native ${HID_INCLUDE})
target_link_libraries(WaveTrace PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::WebSockets
    Qt6::SerialPort Qt6::SerialBus Qt6::Bluetooth Qt6::Mqtt ${HID_LIB}
)
target_compile_definitions(WaveTrace PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

if(WIN32 OR APPLE)
    include(cmake/StepReader.cmake)
    qt_add_resources(WaveTrace step_reader BIG_RESOURCES
        PREFIX "/step" BASE "${step_dist}"
        FILES "${step_dist}/occt-import-js.js" "${step_dist}/occt-import-js.wasm")

    add_executable(WaveTrace-cli native/cli/main.cpp native/cli/http_collection.cpp native/cli/http_collection.h native/cli/ipc.cpp native/cli/ipc.h)
    target_include_directories(WaveTrace-cli PRIVATE native)
    target_link_libraries(WaveTrace-cli PRIVATE Qt6::Core Qt6::Network Qt6::Mqtt)
    target_compile_definitions(WaveTrace-cli PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(WaveTrace-cli PRIVATE /utf-8)
    elseif(MINGW)
        target_link_options(WaveTrace-cli PRIVATE "$<$<CONFIG:Release>:-Wl,-s>")
    endif()
    add_dependencies(WaveTrace WaveTrace-cli)
endif()
if(APPLE)
    target_sources(WaveTrace-cli PRIVATE native/cli/ipc_mac.cpp)
    target_link_libraries(WaveTrace-cli PRIVATE bsm)
    target_link_libraries(WaveTrace PRIVATE bsm "-framework Cocoa" "-framework WebKit"
                          "-framework IOKit" "-framework CoreFoundation")
    if(TARGET Qt6::QDarwinBluetoothPermissionPlugin)
        target_link_libraries(WaveTrace PRIVATE Qt6::QDarwinBluetoothPermissionPlugin)
    endif()
    set_target_properties(WaveTrace PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/installer/mac/Info.plist.in")
    add_custom_command(TARGET WaveTrace POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WaveTrace-cli>"
                "$<TARGET_FILE_DIR:WaveTrace>" VERBATIM)
endif()
if(WIN32)
    target_link_libraries(WaveTrace PRIVATE setupapi bluetoothapis)
    add_custom_command(TARGET WaveTrace POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/WebView2Loader.dll"
        "$<TARGET_FILE_DIR:WaveTrace>" VERBATIM)
endif()
if(MSVC)
    target_compile_options(WaveTrace PRIVATE /utf-8 /bigobj)
elseif(MINGW)
    target_compile_options(WaveTrace PRIVATE -Wa,-mbig-obj)
    # 仅精简发布版，保留 GDB 调试所需的符号和行号。
    target_link_options(WaveTrace PRIVATE "$<$<CONFIG:Release>:-Wl,-s>")
endif()

# 使用与构建相同的 UCRT64 套件收集运行库、插件及许可证。
if(MINGW AND WIN32 AND CMAKE_BUILD_TYPE STREQUAL "Release")
    install(CODE "
        set(APP \"$<TARGET_FILE:WaveTrace>\")
        set(BIN \"$<TARGET_FILE_DIR:Qt6::Core>\")
        set(STEP_DIST \"${step_dist}\")
        set(STAGE \"\${CMAKE_INSTALL_PREFIX}/WaveTrace-${PROJECT_VERSION}\")
        include(\"${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageRuntime.cmake\")
    ")
endif()
