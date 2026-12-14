cmake_minimum_required(VERSION 3.22)
project(juce_hotload VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
FetchContent_Declare(json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(json)

# Plugin SDKs, both MIT. Only the headers (and the SDK's base interface IDs) are used: no SDK CMake.
FetchContent_Declare(vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG        v3.8.0_build_66
    GIT_SHALLOW    TRUE
    GIT_SUBMODULES "pluginterfaces"
    SOURCE_SUBDIR  _no_sdk_cmake)
FetchContent_Declare(clap
    GIT_REPOSITORY https://github.com/free-audio/clap.git
    GIT_TAG        1.2.8
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _no_clap_cmake)
FetchContent_MakeAvailable(vst3sdk clap)

add_library(hotload_core STATIC src/discovery.cpp src/watch.cpp src/copies.cpp)
target_include_directories(hotload_core PUBLIC src)
target_link_libraries(hotload_core PUBLIC nlohmann_json::nlohmann_json)
if(MSVC)
    target_compile_options(hotload_core PUBLIC /W4 /utf-8)
else()
    target_compile_options(hotload_core PUBLIC -Wall -Wextra)
endif()

# The helper: one process per build, loading one plugin. Never linked into the app.
add_executable(juce-hotload-helper
    helper/main.cpp helper/module.cpp helper/vst3_plugin.cpp helper/vst3_iids.cpp helper/clap_plugin.cpp
    ${vst3sdk_SOURCE_DIR}/pluginterfaces/base/coreiids.cpp)
target_include_directories(juce-hotload-helper PRIVATE helper ${vst3sdk_SOURCE_DIR} ${clap_SOURCE_DIR}/include)
target_link_libraries(juce-hotload-helper PRIVATE nlohmann_json::nlohmann_json)
if(APPLE)
    target_link_libraries(juce-hotload-helper PRIVATE "-framework CoreFoundation")
elseif(UNIX)
    target_link_libraries(juce-hotload-helper PRIVATE dl)
endif()
if(MSVC)
    target_compile_options(juce-hotload-helper PRIVATE /W4 /utf-8)
else()
    target_compile_options(juce-hotload-helper PRIVATE -Wall -Wextra)
endif()

add_executable(juce-hotload src/main.cpp)
target_link_libraries(juce-hotload PRIVATE hotload_core)

include(CTest)
if(BUILD_TESTING)
    add_executable(hotload_tests tests/test_main.cpp)
    target_link_libraries(hotload_tests PRIVATE hotload_core)
    add_test(NAME hotload_tests COMMAND hotload_tests)

    # A tiny CLAP synth for the helper's tests: a plain file named .clap, as on Windows.
    add_library(test_sine_clap MODULE tests/fixtures/sine_clap.cpp)
    target_include_directories(test_sine_clap PRIVATE ${clap_SOURCE_DIR}/include)
    set_target_properties(test_sine_clap PROPERTIES PREFIX "" OUTPUT_NAME "Test Sine" SUFFIX ".clap")
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME helper_tests
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/helper_test.py
                $<TARGET_FILE:juce-hotload-helper> $<TARGET_FILE:test_sine_clap>)
endif()
