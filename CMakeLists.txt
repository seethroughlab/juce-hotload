cmake_minimum_required(VERSION 3.22)
# macOS 14.4: the helper and the app wake each other with os_sync_wait_on_address.
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.4" CACHE STRING "Oldest macOS supported")
project(juce_hotload VERSION 0.2.0 LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJCXX)   # the helper's window and run loop (helper/ui_mac.mm)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
# Downloaded archives get the time they are unpacked, not the archive's (CMake 3.24's DOWNLOAD_EXTRACT_TIMESTAMP,
# which CMake 3.22 does not know).
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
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

# miniaudio (public domain or MIT-0): the app's sound card, on CoreAudio, WASAPI and ALSA or PulseAudio.
FetchContent_Declare(miniaudio
    URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.26.tar.gz
    URL_HASH SHA256=838ba55a21c9142adf7b76bdc4351e5cd8b7ae128f46b25ec25f94ae9969c600
    SOURCE_SUBDIR _no_miniaudio_cmake)
FetchContent_MakeAvailable(miniaudio)

# cpp-httplib (MIT): the local page that shows the chain.
FetchContent_Declare(httplib
    URL https://github.com/yhirose/cpp-httplib/archive/refs/tags/v0.68.0.tar.gz
    SOURCE_SUBDIR _no_httplib_cmake)
FetchContent_MakeAvailable(httplib)
find_package(Threads REQUIRED)

# The shared-memory audio path, used by both the app and the helper.
add_library(hotload_ipc STATIC src/ipc.cpp)
target_include_directories(hotload_ipc PUBLIC src)
if(WIN32)
    target_link_libraries(hotload_ipc PUBLIC avrt)
endif()
if(MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)   # getenv and friends are used as the standard defines them
    target_compile_options(hotload_ipc PRIVATE /W4 /utf-8)
else()
    target_compile_options(hotload_ipc PRIVATE -Wall -Wextra)
endif()

add_library(hotload_core STATIC src/discovery.cpp src/jucer.cpp src/watch.cpp src/copies.cpp src/memory.cpp
    src/installed.cpp)
target_include_directories(hotload_core PUBLIC src)
target_link_libraries(hotload_core PUBLIC nlohmann_json::nlohmann_json)
if(MSVC)
    target_compile_options(hotload_core PUBLIC /W4 /utf-8)
else()
    target_compile_options(hotload_core PUBLIC -Wall -Wextra)
endif()

# The patterns that come with juce-hotload (420, by instrument and genre), written at build time into MIDI/ beside
# the programs; a new user's library starts with them (library.h, bundled_library()).
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(JUCE_HOTLOAD_MIDI ${CMAKE_BINARY_DIR}/MIDI)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/midi-library.stamp
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${JUCE_HOTLOAD_MIDI}
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/make_midi_library.py --out ${JUCE_HOTLOAD_MIDI}
    COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/midi-library.stamp
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/make_midi_library.py VERBATIM)
add_custom_target(midi_library ALL DEPENDS ${CMAKE_BINARY_DIR}/midi-library.stamp)

# The helper: one process per build, loading one plugin. Never linked into the app.
# Windows: each program carries its name and version (windows/version.rc.in), shown in its Properties and checked when
# it is code-signed.
function(juce_hotload_version_info target description)
    if(WIN32)
        set(JHL_FILE_NAME ${target})
        set(JHL_FILE_DESCRIPTION "${description}")
        configure_file(${CMAKE_CURRENT_SOURCE_DIR}/windows/version.rc.in ${CMAKE_CURRENT_BINARY_DIR}/${target}.rc @ONLY)
        target_sources(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/${target}.rc)
    endif()
endfunction()

add_executable(juce-hotload-helper
    helper/main.cpp helper/module.cpp helper/vst3_plugin.cpp helper/vst3_iids.cpp helper/clap_plugin.cpp
    ${vst3sdk_SOURCE_DIR}/pluginterfaces/base/coreiids.cpp)
target_include_directories(juce-hotload-helper PRIVATE helper ${vst3sdk_SOURCE_DIR} ${clap_SOURCE_DIR}/include)
target_link_libraries(juce-hotload-helper PRIVATE nlohmann_json::nlohmann_json hotload_ipc)
if(APPLE)
    target_sources(juce-hotload-helper PRIVATE helper/ui_mac.mm helper/au_plugin.mm)
    set_source_files_properties(helper/ui_mac.mm helper/au_plugin.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(juce-hotload-helper PRIVATE "-framework CoreFoundation" "-framework Cocoa"
                          "-framework AudioToolbox" "-framework CoreAudioKit")
elseif(WIN32)
    target_sources(juce-hotload-helper PRIVATE helper/ui_win.cpp)
    target_link_libraries(juce-hotload-helper PRIVATE user32 ole32)
elseif(UNIX)
    # The plugin window is an X11 window (plugins on Linux embed into X11, also under Wayland through XWayland).
    find_package(X11 REQUIRED)
    target_sources(juce-hotload-helper PRIVATE helper/ui_linux.cpp)
    target_link_libraries(juce-hotload-helper PRIVATE dl X11::X11)
endif()
if(MSVC)
    target_compile_options(juce-hotload-helper PRIVATE /W4 /utf-8)
else()
    target_compile_options(juce-hotload-helper PRIVATE -Wall -Wextra)
endif()

add_library(hotload_live STATIC src/live.cpp src/pattern.cpp src/grooves.cpp src/groove_control.cpp src/midi_file.cpp src/library.cpp src/keep.cpp src/helper_process.cpp src/plugin_index.cpp src/session.cpp src/miniaudio_impl.c)
target_include_directories(hotload_live PUBLIC src PRIVATE ${miniaudio_SOURCE_DIR})
target_link_libraries(hotload_live PUBLIC hotload_core hotload_ipc nlohmann_json::nlohmann_json)
if(APPLE)
    target_link_libraries(hotload_live PUBLIC "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
elseif(UNIX)
    target_link_libraries(hotload_live PUBLIC dl pthread m)
endif()
if(MSVC)
    target_compile_options(hotload_live PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4> /utf-8)
else()
    target_compile_options(hotload_live PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
endif()

add_library(hotload_panel STATIC src/panel.cpp src/panel_page.cpp src/midi_in.cpp)
target_include_directories(hotload_panel PUBLIC src)
target_include_directories(hotload_panel SYSTEM PRIVATE ${httplib_SOURCE_DIR})
target_compile_features(hotload_panel PUBLIC cxx_std_20)
target_link_libraries(hotload_panel PRIVATE Threads::Threads hotload_core)
if(APPLE)
    target_link_libraries(hotload_panel PRIVATE "-framework CoreMIDI" "-framework CoreFoundation")
elseif(WIN32)
    target_compile_options(hotload_panel PRIVATE /utf-8)
    target_link_libraries(hotload_panel PRIVATE winmm shell32 ws2_32)
elseif(UNIX)
    find_package(ALSA REQUIRED)   # MIDI input through the ALSA sequencer
    target_link_libraries(hotload_panel PRIVATE ALSA::ALSA)
endif()

if(APPLE)
    # The GUI: files copied from Antiphon's GUI base (third_party/stl_gui, MIT; see its README for what needs what)
    # and juce-hotload's own controls and theme (ui/).
    add_library(hotload_gui STATIC third_party/stl_gui/gui/mac/renderer_2d.mm third_party/stl_gui/gui/mac/view.mm
        ui/panel.cpp ui/start.cpp)
    target_include_directories(hotload_gui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stl_gui ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(hotload_gui PRIVATE -fobjc-arc)
    target_link_libraries(hotload_gui PUBLIC nlohmann_json::nlohmann_json "-framework Cocoa" "-framework CoreText")
endif()

add_executable(juce-hotload src/main.cpp)
target_link_libraries(juce-hotload PRIVATE hotload_panel)
target_link_libraries(juce-hotload PRIVATE hotload_live)
add_dependencies(juce-hotload juce-hotload-helper)
juce_hotload_version_info(juce-hotload "juce-hotload: plays your plugin and reloads it on every build")
juce_hotload_version_info(juce-hotload-helper "juce-hotload helper: runs one plugin for juce-hotload")
if(APPLE)
    # The controls in a window of their own, beside the app. (Elsewhere they open in the browser.)
    add_executable(juce-hotload-window window/main.mm)
    set_target_properties(juce-hotload-window PROPERTIES LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/window/Info.plist)
    target_compile_options(juce-hotload-window PRIVATE -fobjc-arc -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(juce-hotload-window PRIVATE hotload_gui "-framework Cocoa" "-framework UniformTypeIdentifiers"
        "-Wl,-sectcreate,__TEXT,__info_plist,${CMAKE_CURRENT_SOURCE_DIR}/window/Info.plist")
    add_dependencies(juce-hotload juce-hotload-window)

    # juce-hotload.app: the same window as an app of its own, with the engine and the helper inside.
    set(JUCE_HOTLOAD_SIGN_IDENTITY "-" CACHE STRING "Who signs juce-hotload.app (- : ad hoc, for this Mac only)")
    add_executable(juce-hotload-app MACOSX_BUNDLE window/main.mm window/icon.icns)
    set_source_files_properties(window/icon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(juce-hotload-app PROPERTIES OUTPUT_NAME juce-hotload
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/window/App.plist.in)
    target_compile_options(juce-hotload-app PRIVATE -fobjc-arc -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(juce-hotload-app PRIVATE hotload_gui "-framework Cocoa" "-framework UniformTypeIdentifiers")
    set(app $<TARGET_BUNDLE_DIR:juce-hotload-app>)
    add_custom_target(juce-hotload-bundle ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory ${app}/Contents/Helpers
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:juce-hotload> $<TARGET_FILE:juce-hotload-helper> ${app}/Contents/Helpers
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${app}/Contents/Resources/MIDI
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${JUCE_HOTLOAD_MIDI} ${app}/Contents/Resources/MIDI
        COMMAND codesign --force -s ${JUCE_HOTLOAD_SIGN_IDENTITY} ${app}/Contents/Helpers/juce-hotload-helper
        COMMAND codesign --force -s ${JUCE_HOTLOAD_SIGN_IDENTITY} ${app}/Contents/Helpers/juce-hotload
        COMMAND codesign --force -s ${JUCE_HOTLOAD_SIGN_IDENTITY} ${app}
        DEPENDS juce-hotload juce-hotload-helper juce-hotload-app midi_library VERBATIM)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(hotload_tests tests/test_main.cpp)
    target_link_libraries(hotload_tests PRIVATE hotload_live)
    add_test(NAME hotload_tests COMMAND hotload_tests)
    if(APPLE)
        # The GUI's controls: their geometry and what they draw, offscreen. JUCE_HOTLOAD_GALLERY=<png> also draws
        # the whole window to look at.
        add_executable(test_gui_controls tests/test_gui_controls.mm)
        target_compile_options(test_gui_controls PRIVATE -fobjc-arc -Wall -Wextra -Wno-unused-parameter)
        target_link_libraries(test_gui_controls PRIVATE hotload_gui)
        add_test(NAME gui_tests COMMAND test_gui_controls)
    endif()

    # A tiny CLAP synth for the helper's tests: a plain file named .clap, as on Windows.
    add_library(test_sine_clap MODULE tests/fixtures/sine_clap.cpp)
    target_include_directories(test_sine_clap PRIVATE ${clap_SOURCE_DIR}/include)
    set_target_properties(test_sine_clap PROPERTIES PREFIX "" OUTPUT_NAME "Test Sine" SUFFIX ".clap")
    # Version 2 of the same plugin, for the reload tests: same ID, another default gain.
    add_library(test_sine_clap_v2 MODULE tests/fixtures/sine_clap.cpp)
    target_include_directories(test_sine_clap_v2 PRIVATE ${clap_SOURCE_DIR}/include)
    target_compile_definitions(test_sine_clap_v2 PRIVATE TEST_SINE_VERSION="2.0.0" TEST_SINE_GAIN=0.2f)
    set_target_properties(test_sine_clap_v2 PROPERTIES PREFIX "" OUTPUT_NAME "Test Sine v2" SUFFIX ".clap")
    # A tiny CLAP effect (a saved gain) for the effect chain's tests.
    add_library(test_gain_clap MODULE tests/fixtures/gain_clap.cpp)
    target_include_directories(test_gain_clap PRIVATE ${clap_SOURCE_DIR}/include)
    set_target_properties(test_gain_clap PROPERTIES PREFIX "" OUTPUT_NAME "Test Gain" SUFFIX ".clap")
    add_test(NAME helper_tests
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/helper_test.py
                $<TARGET_FILE:juce-hotload-helper> $<TARGET_FILE:test_sine_clap>)
    add_test(NAME live_tests
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/live_test.py
                $<TARGET_FILE:juce-hotload> $<TARGET_FILE:test_sine_clap> $<TARGET_FILE:test_sine_clap_v2>)
    add_test(NAME chain_tests
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/chain_test.py
                $<TARGET_FILE:juce-hotload> $<TARGET_FILE:test_sine_clap> $<TARGET_FILE:test_sine_clap_v2>
                $<TARGET_FILE:test_gain_clap>)
endif()
