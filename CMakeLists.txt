cmake_minimum_required(VERSION 3.24)
project(BrowseBai VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

configure_file(resources/version.hpp.in ${CMAKE_BINARY_DIR}/generated/version.hpp @ONLY)
configure_file(resources/app.rc.in ${CMAKE_BINARY_DIR}/generated/app.rc @ONLY)

set(WEBVIEW2_DIR "${CMAKE_SOURCE_DIR}/third_party/webview2" CACHE PATH "Extracted Microsoft.Web.WebView2 NuGet directory")
set(ADBLOCK_FFI_LIB "${CMAKE_SOURCE_DIR}/adblock_ffi/target/x86_64-pc-windows-msvc/release/adblock_ffi.lib" CACHE FILEPATH "Compiled Rust adblock_ffi static library")

enable_testing()

add_executable(BrowseBaiTests
    tests/test_browsebai.cpp
    src/core_logic.cpp
)
target_include_directories(BrowseBaiTests PRIVATE src)
add_test(NAME BrowseBaiPureLogicTests COMMAND BrowseBaiTests)

if(WIN32)
    add_executable(BrowseBai WIN32
        src/main.cpp
        src/core_logic.cpp
        src/config.cpp
        src/adblock_engine.cpp
        src/updater.cpp
        src/tab_manager.cpp
        ${CMAKE_BINARY_DIR}/generated/app.rc
        resources/app.manifest
    )

    target_include_directories(BrowseBai PRIVATE
        src
        adblock_ffi/include
        ${CMAKE_BINARY_DIR}/generated
        "${WEBVIEW2_DIR}/build/native/include"
    )

    target_compile_definitions(BrowseBai PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

    target_link_libraries(BrowseBai PRIVATE
        "${WEBVIEW2_DIR}/build/native/x64/WebView2Loader.dll.lib"
        "${ADBLOCK_FFI_LIB}"
        d2d1
        dwrite
        dwmapi
        winhttp
        bcrypt
        shlwapi
        shell32
        ole32
        uuid
        ws2_32
        userenv
        ntdll
        synchronization
        advapi32
        version
    )

    add_custom_command(TARGET BrowseBai POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:BrowseBai>/filters"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/filters/default_filters.txt"
            "$<TARGET_FILE_DIR:BrowseBai>/filters/default_filters.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WEBVIEW2_DIR}/build/native/x64/WebView2Loader.dll"
            "$<TARGET_FILE_DIR:BrowseBai>/WebView2Loader.dll"
    )
endif()
