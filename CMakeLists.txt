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

add_library(hotload_core STATIC src/discovery.cpp src/watch.cpp)
target_include_directories(hotload_core PUBLIC src)
target_link_libraries(hotload_core PUBLIC nlohmann_json::nlohmann_json)
if(MSVC)
    target_compile_options(hotload_core PUBLIC /W4 /utf-8)
else()
    target_compile_options(hotload_core PUBLIC -Wall -Wextra)
endif()

add_executable(juce-hotload src/main.cpp)
target_link_libraries(juce-hotload PRIVATE hotload_core)

include(CTest)
if(BUILD_TESTING)
    add_executable(hotload_tests tests/test_main.cpp)
    target_link_libraries(hotload_tests PRIVATE hotload_core)
    add_test(NAME hotload_tests COMMAND hotload_tests)
endif()
