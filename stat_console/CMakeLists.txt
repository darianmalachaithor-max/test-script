set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../extern/imgui")

nfsmw_add_plugin(NFSMWStatConsole
    SOURCES
        main.cpp
        "${IMGUI_DIR}/imgui.cpp"
        "${IMGUI_DIR}/imgui_draw.cpp"
        "${IMGUI_DIR}/imgui_tables.cpp"
        "${IMGUI_DIR}/imgui_widgets.cpp"
        "${IMGUI_DIR}/backends/imgui_impl_dx9.cpp"
        "${IMGUI_DIR}/backends/imgui_impl_win32.cpp")

target_include_directories(NFSMWStatConsole PRIVATE "${IMGUI_DIR}")
target_link_libraries(NFSMWStatConsole PRIVATE d3d9 user32 gdi32 dwmapi)

if(MSVC)
    set_property(TARGET NFSMWStatConsole PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
