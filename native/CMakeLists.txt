# 以项目内的相对路径列出源文件，避免临时文件和构建产物被自动编入程序。
target_sources(WaveTrace PRIVATE
    main.cpp
    release.h
    resources.qrc

    app/window.h
    app/window.cpp
    app/widgets_p.h
    app/widgets.cpp
    app/project.cpp
    app/terminal.cpp
    app/events.cpp
    app/playback.cpp
    app/dashboard.cpp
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
    web/session_bridge_test.cpp
    web/update_actions.cpp
    update/updater.h
    update/updater.cpp
    update/updater_test.cpp

    transport/baud.h
    transport/bluetooth.cpp
    transport/link.h
    transport/link.cpp
    session/session.h
    session/session.cpp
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

    analysis/analysis.h
    analysis/analysis.cpp
    analysis/analysis_common.h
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

if(WIN32)
    target_sources(WaveTrace PRIVATE windows.rc transport/winble.h transport/winble.cpp
                   web/web_host.h web/web_host.cpp tests/web_capture.h tests/web_capture.cpp)
    # Ninja 增量构建时显式跟踪 windres 引用的文件，确保 EXE 属性与发布版本一致。
    set_property(SOURCE windows.rc TARGET_DIRECTORY WaveTrace APPEND PROPERTY OBJECT_DEPENDS
                 "${CMAKE_CURRENT_SOURCE_DIR}/release.h" "${PROJECT_SOURCE_DIR}/assets/wavetrace.ico")
    set(webview_sdk "${PROJECT_SOURCE_DIR}/third_party/webview2")
    target_include_directories(WaveTrace SYSTEM PRIVATE "${webview_sdk}")
    target_link_libraries(WaveTrace PRIVATE ole32 uuid)
    # 使用应用目录下的微软签名加载器，WebView2 运行时由 Windows 提供。
    set_property(TARGET WaveTrace APPEND PROPERTY LINK_DEPENDS "${webview_sdk}/WebView2Loader.dll")
endif()

# 发布包保留 --self-test 入口，便于在没有开发环境的电脑上验证依赖和数据流。
target_sources(WaveTrace PRIVATE
    tests/workbench_test.cpp
    tests/linktest.cpp
    tests/session_test.cpp
    protocol/protocoltest.cpp
    analysis/analysis_test.cpp
)

get_target_property(wavetrace_sources WaveTrace SOURCES)
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${wavetrace_sources})
