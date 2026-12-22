cmake_minimum_required(VERSION 3.22)

if(APPLE)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal binary")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()
if(MSVC)
    # Static runtime: one portable EXE without the Visual C++ redistributable.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" VSH_VERSION LIMIT_COUNT 1)
string(STRIP "${VSH_VERSION}" VSH_VERSION)
project(VirtualSurroundHost VERSION ${VSH_VERSION} LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.12
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)
# Fix for VST3 shell plugins such as Waves' WaveShell (see the script).
execute_process(COMMAND ${CMAKE_COMMAND} -DJUCE_SOURCE=${juce_SOURCE_DIR}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/PatchJuceVst3ShellIndex.cmake
                COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND ${CMAKE_COMMAND} -DJUCE_SOURCE=${juce_SOURCE_DIR}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/PatchJuceStatusItem.cmake
                COMMAND_ERROR_IS_FATAL ANY)

juce_add_gui_app(VirtualSurroundHost
    PRODUCT_NAME "Virtual Surround Host"
    COMPANY_NAME "lumen-tools"
    BUNDLE_ID io.github.lumen-tools.virtual-surround-host
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/icon.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Virtual Surround Host needs audio input to process the sound coming from your virtual audio device.")

target_sources(VirtualSurroundHost PRIVATE Source/Main.cpp)
if(UNIX AND NOT APPLE)
    target_sources(VirtualSurroundHost PRIVATE Source/SystemVolume_other.cpp Source/SpeakerSetup_other.cpp Source/DeviceNames_other.cpp Source/CableSetup_other.cpp)
    target_link_libraries(VirtualSurroundHost PRIVATE curl) # Linux test builds: downloads via libcurl
endif()
if(WIN32)
    target_sources(VirtualSurroundHost PRIVATE Source/SystemVolume_windows.cpp Source/SpeakerSetup_windows.cpp Source/DeviceNames_windows.cpp Source/CableSetup_windows.cpp Source/AsioCheck_windows.cpp Source/LoopbackCapture_windows.cpp
                                            Source/TrayMenu_windows.cpp)
    target_link_libraries(VirtualSurroundHost PRIVATE ole32)
endif()
if(APPLE)
    target_sources(VirtualSurroundHost PRIVATE Source/MicrophonePermission.mm Source/SystemVolume_mac.cpp Source/SpeakerSetup_mac.cpp Source/DeviceNames_mac.cpp Source/CableSetup_mac.cpp
                                            Source/TrayMenu_mac.mm Source/NativeClip_mac.mm)
    target_link_libraries(VirtualSurroundHost PRIVATE "-framework AVFoundation" "-framework CoreAudio")
endif()

target_compile_definitions(VirtualSurroundHost PRIVATE
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:VirtualSurroundHost,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:VirtualSurroundHost,JUCE_VERSION>"
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=0
    JUCE_ASIO=1
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=$<IF:$<PLATFORM_ID:Linux>,1,0>
    JUCE_DISPLAY_SPLASH_SCREEN=0)

# License texts shown in the app ("About & licenses"): our license plus the licenses of the
# third-party code that JUCE compiles into the program.
set(VSH_NOTICES "${CMAKE_CURRENT_BINARY_DIR}/ThirdPartyNotices.txt")
file(WRITE "${VSH_NOTICES}" "")
foreach(entry
        "JUCE framework (used under the AGPLv3)|LICENSE.md"
        "VST3 SDK (MIT)|modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt"
        "ASIO SDK (used under the GPLv3)|modules/juce_audio_devices/native/asio/LICENSE.txt"
        "FLAC (BSD)|modules/juce_audio_formats/codecs/flac/Flac Licence.txt"
        "Ogg Vorbis (BSD)|modules/juce_audio_formats/codecs/oggvorbis/Ogg Vorbis Licence.txt"
        "HarfBuzz (Old MIT)|modules/juce_graphics/fonts/harfbuzz/COPYING"
        "SheenBidi (Apache 2.0)|modules/juce_graphics/unicode/sheenbidi/LICENSE"
        "libpng (libpng/zlib licence)|modules/juce_graphics/image_formats/pnglib/LICENSE"
        "zlib (zlib licence)|modules/juce_core/zip/zlib/README"
        "Independent JPEG Group's jpeglib (IJG licence)|modules/juce_graphics/image_formats/jpglib/README")
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 title)
    list(GET parts 1 path)
    file(READ "${juce_SOURCE_DIR}/${path}" text)
    file(APPEND "${VSH_NOTICES}" "\n==============================================================================\n${title}\n==============================================================================\n\n${text}\n")
endforeach()
# The rooms of the built-in Headphone Surround (Source/BuiltinSurround.h): the same as Sidebar's, from
# Decky Headphone Surround at a fixed commit, checked by their SHA-256. They are compiled into the
# program (one portable file), their licenses are added to "About & licenses".
set(VSH_ROOMS_COMMIT 47674fffa357b6a859fa957c41e666b6bb632452)
set(VSH_ROOMS_DIR "${CMAKE_CURRENT_BINARY_DIR}/rooms")
set(VSH_ROOM_FILES "")
foreach(entry
        "1b3fb99c534fd610aac60622b24e15d0a41476ef2d35ccdc251f1284223f2f1d|LICENSE-SADIE.txt"
        "cd9832c492786274823efa8d026ba57f45b51fabf37fc67b85069e1ed0c062b7|LICENSE.txt"
        "8dc7b183654205cafea598c68c86ca842db7630a1999fccfcf41292f152c4136|No Room - KEMAR (SADIE II D02).wav"
        "76b877a8f8b305776473ea3b9fe552587b87ad0ff13446ca00009d1359c61138|No Room - Neumann KU100 (SADIE II D01).wav"
        "97ed54c119dd79ed68a0f764bc18f8b25d882c0e57b61058517c7f380714b7d2|Room Audio Lab - University of Rostock Audio Lab.wav"
        "251fd1912da7598e30653911cbf7ee4fa163ec95479615a17fabbba5153177d6|Room Conference - TU Ilmenau Conference Room.wav"
        "5e24434beb3923968f71a3ccf2cf3f83cb3af588c18b56102f325f3679b95c6e|Room Lecture Hall - TU Berlin Auditorium 3.wav"
        "80fccbc3180cd756c599bdd08695b3768ccaf68d8e567eeac62a5132ff41dc46|Room Listening - University of Salford Listening Room.wav"
        "645274ad941a6ad9ef27f0e35d14ecef18f0d576ab5755b2f6ae38e604aeb012|Studio Large - WDR Small Broadcast Studio.wav"
        "27fdfd11d89e97fc4cf205913f8b3848d65c5f5bd4dae32c1d6ef8379c5d6473|Studio Medium - WDR Control Room 7.wav"
        "c2db6ac473715493ddaa8472dd5d1af60a9b81df9c27ea0fe912d4c053c87f7c|Studio Small - WDR Control Room 1.wav"
        "59ad5371fb19a383720155392a5072b47f4b964c62436719239bad980c55889b|Studio TV - TU Ilmenau TV Studio.wav")
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 hash)
    list(GET parts 1 name)
    set(target "${VSH_ROOMS_DIR}/${name}")
    if(NOT EXISTS "${target}")
        string(REPLACE " " "%20" urlName "${name}")
        file(DOWNLOAD
            "https://raw.githubusercontent.com/lumen-tools/Decky-Headphone-Surround/${VSH_ROOMS_COMMIT}/defaults/hrir-audio/${urlName}"
            "${target}" EXPECTED_HASH SHA256=${hash} STATUS status TLS_VERIFY ON)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE "${target}")
            message(FATAL_ERROR "Room ${name} could not be downloaded: ${status}")
        endif()
    endif()
    if(name MATCHES "\\.wav$")
        list(APPEND VSH_ROOM_FILES "${target}")
    endif()
endforeach()
file(READ "${VSH_ROOMS_DIR}/LICENSE.txt" text)
file(APPEND "${VSH_NOTICES}" "\n==============================================================================\nRooms of the built-in Headphone Surround (ASH IR Dataset, CC BY-NC-SA 4.0)\n==============================================================================\n\n${text}\n")
file(READ "${VSH_ROOMS_DIR}/LICENSE-SADIE.txt" text)
file(APPEND "${VSH_NOTICES}" "\n==============================================================================\nDry rooms of the built-in Headphone Surround (SADIE II, Apache 2.0)\n==============================================================================\n\n${text}\n")

# AutoEq profiles that come with the program: the "Recommended Results" (one measurement per
# headphone) of a fixed AutoEq commit, so the headphone correction search works offline from the
# first start. Online, VSH still loads the current list and profiles (see AutoEqData.h).
set(VSH_AUTOEQ_COMMIT 7ae0f56d53074872b028649617a22bbb4232feb7)
set(VSH_AUTOEQ_DATA "${CMAKE_CURRENT_BINARY_DIR}/AutoEqProfiles.dat")
if(NOT EXISTS "${VSH_AUTOEQ_DATA}")
    find_package(Git REQUIRED)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(autoeq "${CMAKE_CURRENT_BINARY_DIR}/autoeq-src")
    file(REMOVE_RECURSE "${autoeq}")
    foreach(step
            "init|-q|${autoeq}"
            "-C|${autoeq}|remote|add|origin|https://github.com/jaakkopasanen/AutoEq.git"
            "-C|${autoeq}|config|core.longpaths|true"
            "-C|${autoeq}|sparse-checkout|set|--no-cone|/LICENSE|/results/README.md|/results/**/*ParametricEQ.txt"
            "-C|${autoeq}|fetch|-q|--depth|1|--filter=blob:none|origin|${VSH_AUTOEQ_COMMIT}"
            "-C|${autoeq}|checkout|-q|FETCH_HEAD")
        string(REPLACE "|" ";" args "${step}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" ${args} COMMAND_ERROR_IS_FATAL ANY)
    endforeach()
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_autoeq_data.py"
                            "${GIT_EXECUTABLE}" "${autoeq}" "${VSH_AUTOEQ_DATA}"
                    COMMAND_ERROR_IS_FATAL ANY)
    file(COPY_FILE "${autoeq}/LICENSE" "${CMAKE_CURRENT_BINARY_DIR}/AutoEq-LICENSE.txt")
endif()
file(READ "${CMAKE_CURRENT_BINARY_DIR}/AutoEq-LICENSE.txt" text)
file(APPEND "${VSH_NOTICES}" "\n==============================================================================\nAutoEq headphone profiles (MIT)\n==============================================================================\n\n${text}\n")

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/OFL.txt" text)
file(APPEND "${VSH_NOTICES}" "\n==============================================================================\nHanken Grotesk typeface (SIL Open Font License 1.1)\n==============================================================================\n\n${text}\n")

juce_add_binary_data(VirtualSurroundHostData SOURCES
    assets/fonts/HankenGrotesk_400Regular.ttf
    assets/fonts/HankenGrotesk_500Medium.ttf
    assets/fonts/HankenGrotesk_600SemiBold.ttf
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/icon.png"
    "${VSH_NOTICES}"
    "${VSH_AUTOEQ_DATA}"
    ${VSH_ROOM_FILES})

# Diagnose build (Mac): AddressSanitizer stops the app at the very first wrong memory access
# and writes a report naming the code that did it (see Source/AsanOptions.cpp).
option(VSH_ASAN "Build with AddressSanitizer (diagnose build)" OFF)
if(VSH_ASAN)
    target_sources(VirtualSurroundHost PRIVATE Source/AsanOptions.cpp)
    target_compile_definitions(VirtualSurroundHost PRIVATE VSH_ASAN=1)
    target_compile_options(VirtualSurroundHost PRIVATE -fsanitize=address -fno-omit-frame-pointer -g)
    target_link_options(VirtualSurroundHost PRIVATE -fsanitize=address)
endif()

target_link_libraries(VirtualSurroundHost
    PRIVATE
        VirtualSurroundHostData
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_osc
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
