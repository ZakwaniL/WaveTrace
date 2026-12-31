# 以项目内的相对路径列出源文件，避免临时文件和构建产物被自动编入程序。
target_sources(WaveTrace PRIVATE
    main.cpp
    release.h
    resources.qrc

    app/window.h
    app/window.cpp
    app/operation_log.h
    app/operation_log.cpp
    app/widgets_p.h
    app/widgets.cpp
    app/project.cpp
    app/terminal.cpp
    app/events.cpp
    app/playback.cpp
    app/dashboard.cpp
    eda/library.h
    eda/library.cpp
    eda/service.h
    eda/service.cpp
    eda/engine.cpp
    eda/metadata.h
    eda/metadata.cpp
    eda/cpp/append.h
    eda/cpp/append.cpp
    eda/cpp/types.h
    eda/cpp/geometry.cpp
    eda/cpp/preview.h
    eda/cpp/preview.cpp
    eda/cpp/source.h
    eda/cpp/source.cpp
    eda/cpp/shop.h
    eda/cpp/shop.cpp
    eda/cpp/worker.h
    eda/cpp/worker.cpp
    eda/cpp/kicad.cpp
    eda/cpp/kicad_reader.cpp
    eda/cpp/kicad_io.h
    eda/cpp/altium.cpp
    eda/cpp/cadence.cpp
    eda/cpp/cadence_capture.h
    eda/cpp/cadence_allegro.h
    web/studio.cpp
    web/web_dialog.h
    web/web_dialog.cpp
    web/form_model.h
    web/form_model.cpp
    web/form_table.cpp
    web/canvas_model.h
    web/canvas_model.cpp
    web/session_bridge.h
    web/session_bridge.cpp
    web/sidebar_preferences.h
    web/sidebar_preferences.cpp
    web/http_actions.cpp
    web/lab_actions.cpp
    web/operation_events.h
    web/operation_events.cpp
    web/diagnostics.cpp
    web/update_actions.cpp
    update/updater.h
    update/updater.cpp
    update/release_notes.h
    update/release_notes.cpp

    transport/baud.h
    transport/data_share.h
    transport/data_share.cpp
    transport/mqtt_broker.h
    transport/ota_server.h
    transport/ota_server.cpp
    transport/network_lab.h
    transport/network_lab.cpp
    transport/rate_meter.cpp
    transport/rate_meter.h
    transport/relay.h
    transport/relay.cpp
    analysis/rtos.h
    analysis/rtos.cpp
    transport/rtos_monitor.h
    transport/rtos_monitor.cpp
    transport/rtos_threads.h
    transport/rtos_threads.cpp
    transport/http_client.h
    transport/http_client.cpp
    transport/mqtt_broker.cpp
    transport/bluetooth.cpp
    transport/link.h
    transport/link.cpp
    session/session.h
    session/session.cpp
    session/trace_index.cpp
    session/encoding.cpp
    session/event_model.cpp

    protocol/protocol.h
    protocol/protocol_p.h
    protocol/protocol.cpp
    protocol/streamdecoder.h
    protocol/streamdecoder.cpp
    protocol/modbus.h
    protocol/modbus.cpp
    protocol/checksum.h
    protocol/checksum.c
    protocol/editor.cpp
    protocol/crcpage.cpp
    protocol/modbuspage.cpp
    protocol/modbus_lab.cpp
    protocol/modbus_slave.h
    protocol/modbus_slave.cpp

    analysis/analysis.h
    analysis/analysis.cpp
    analysis/analysis_common.h
    analysis/sampling.h
    analysis/analysis_common.cpp
    analysis/wave_scope.h
    analysis/wave_scope.cpp
    analysis/spectrum.h
    analysis/spectrum.cpp
    analysis/attitude.h
    analysis/attitude.cpp

    tools/tools.h
    tools/tools.cpp
    tools/common_p.h
    tools/common.cpp
    tools/bytes.cpp
    tools/glyph.cpp
    tools/firmware_p.h
    tools/firmware.cpp
    tools/debug.cpp
    tools/logic.cpp
    tools/dbc.cpp
    automation/automation.h
    automation/automation.cpp
)

if(MINGW)
    # 仅开发构建可从同一套 UCRT64 工具链启动服务，发布版仅使用随附程序。
    set_property(SOURCE transport/mqtt_broker.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "$<$<NOT:$<CONFIG:Release>>:WAVETRACE_MQTT_BIN=\"$<TARGET_FILE_DIR:Qt6::Core>\">")
endif()

if(WIN32 OR APPLE)
    target_compile_definitions(WaveTrace PRIVATE WAVETRACE_CLI)
    target_sources(WaveTrace PRIVATE cli/ipc.h cli/ipc.cpp cli/control.h cli/control.cpp)
endif()
if(APPLE)
    target_sources(WaveTrace PRIVATE cli/ipc_mac.cpp cli/ipc_mac.h web/web_host.h web/web_host_mac.mm)
    target_compile_options(WaveTrace PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
endif()
if(WIN32)
    target_sources(WaveTrace PRIVATE windows.rc transport/winble.h transport/winble.cpp
                   web/web_host.h web/web_host.cpp)
    # Ninja 增量构建时显式跟踪 windres 引用的文件，确保 EXE 属性与发布版本一致。
    set_property(SOURCE windows.rc TARGET_DIRECTORY WaveTrace APPEND PROPERTY OBJECT_DEPENDS
                 "${CMAKE_CURRENT_SOURCE_DIR}/release.h" "${PROJECT_SOURCE_DIR}/assets/wavetrace.ico")
    set(webview_sdk "${PROJECT_SOURCE_DIR}/third_party/webview2")
    target_include_directories(WaveTrace SYSTEM PRIVATE "${webview_sdk}")
    target_link_libraries(WaveTrace PRIVATE ole32 uuid)
    # 使用应用目录下的微软签名加载器，WebView2 运行时由 Windows 提供。
    set_property(TARGET WaveTrace APPEND PROPERTY LINK_DEPENDS "${webview_sdk}/WebView2Loader.dll")
endif()

get_target_property(wavetrace_sources WaveTrace SOURCES)
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${wavetrace_sources})
