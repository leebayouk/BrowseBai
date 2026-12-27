cmake_minimum_required(VERSION 3.24)
project(BrowseBai VERSION 3.7.12 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

configure_file(resources/version.hpp.in ${CMAKE_BINARY_DIR}/generated/version.hpp @ONLY)
configure_file(resources/app.rc.in ${CMAKE_BINARY_DIR}/generated/app.rc @ONLY)

set(WEBVIEW2_DIR "${CMAKE_SOURCE_DIR}/third_party/webview2" CACHE PATH "Extracted Microsoft.Web.WebView2 NuGet directory")

enable_testing()

add_executable(BrowseBaiTests
    tests/test_main.cpp
    tests/test_core_logic.cpp
    tests/test_chrome_ui.cpp
    tests/test_v350_hygiene.cpp
    tests/test_v351_optimizations.cpp
    src/core_logic.cpp
    src/core_extensions.cpp
    src/core_shield.cpp
    src/core_ui_math.cpp
    src/internal_pages.cpp
    src/ui_sounds.cpp
    src/runtime_check.cpp
    src/chrome_layout.cpp
)
target_include_directories(BrowseBaiTests PRIVATE src tests)
if(WIN32)
    target_compile_definitions(BrowseBaiTests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(BrowseBaiTests PRIVATE winmm winhttp shell32 advapi32 ole32 uuid user32 version)
endif()
add_test(NAME BrowseBaiPureLogicTests COMMAND BrowseBaiTests)

if(WIN32)
    add_executable(BrowseBai WIN32
        src/main.cpp
        src/browser_window.cpp
        src/browser_window_icons.cpp
        src/window_actions.cpp
        src/window_input.cpp
        src/window_async.cpp
        src/window_dialogs.cpp
        src/mru_strip_popup.cpp
        src/chrome_renderer.cpp
        src/chrome_renderer_hits.cpp
        src/chrome_renderer_tabs.cpp
        src/chrome_renderer_start.cpp
        src/app_menu.cpp
        src/ui_popups.cpp
        src/ui_popups_menus.cpp
        src/ui_sounds.cpp
        src/runtime_check.cpp
        src/chrome_layout.cpp
        src/core_logic.cpp
        src/core_extensions.cpp
        src/core_shield.cpp
        src/core_ui_math.cpp
        src/internal_pages.cpp
        src/config.cpp
        src/extension_store.cpp
        src/updater.cpp
        src/tab_manager.cpp
        src/tab_manager_events.cpp
        src/tab_manager_ram.cpp
        src/tab_manager_flyouts.cpp
        src/tab_manager_downloads.cpp
        ${CMAKE_BINARY_DIR}/generated/app.rc
        resources/app.manifest
    )

    target_include_directories(BrowseBai PRIVATE
        src
        ${CMAKE_BINARY_DIR}/generated
        "${WEBVIEW2_DIR}/build/native/include"
    )

    target_compile_definitions(BrowseBai PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(BrowseBai PRIVATE /W4 /utf-8 /MP /permissive- $<$<CONFIG:Release>:/O2 /Oi /Ot /GL /Gy /Gw /Zc:inline /guard:cf>)
        target_link_options(BrowseBai PRIVATE $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF /GUARD:CF>)
        target_compile_options(BrowseBaiTests PRIVATE /W4 /utf-8 /MP /permissive-)
    endif()

    target_precompile_headers(BrowseBai PRIVATE
        <windows.h>
        <d2d1_1.h>
        <d3d11.h>
        <dxgi1_3.h>
        <dcomp.h>
        <dwrite.h>
        <wrl/client.h>
        <algorithm>
        <cmath>
        <cstdint>
        <filesystem>
        <memory>
        <string>
        <string_view>
        <unordered_map>
        <unordered_set>
        <vector>
    )

    target_link_libraries(BrowseBai PRIVATE
        "${WEBVIEW2_DIR}/build/native/x64/WebView2Loader.dll.lib"
        d2d1
        d3d11
        dxgi
        dcomp
        dwrite
        dwmapi
        comctl32
        windowscodecs
        winhttp
        bcrypt
        shlwapi
        shell32
        ole32
        uuid
        advapi32
        version
        psapi
        winmm
        mfplat
        mfreadwrite
        mfuuid
    )

    add_custom_command(TARGET BrowseBai POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WEBVIEW2_DIR}/build/native/x64/WebView2Loader.dll"
            "$<TARGET_FILE_DIR:BrowseBai>/WebView2Loader.dll"
    )
endif()
