cmake_minimum_required(VERSION 3.15)

project(AUDIOGRIDDER_TESTS VERSION 1.0.0)

aux_source_directory(${CMAKE_CURRENT_SOURCE_DIR}/Source AG_SOURCES_TESTS)
aux_source_directory(${CMAKE_SOURCE_DIR}/Common/Source AG_SOURCES_COMMON)
aux_source_directory(${CMAKE_SOURCE_DIR}/Server/Source AG_SOURCES_SERVER)
aux_source_directory(${CMAKE_SOURCE_DIR}/Plugin/Source AG_SOURCES_PLUGIN)
list(REMOVE_ITEM AG_SOURCES_COMMON "${CMAKE_SOURCE_DIR}/Common/Source/TraceReader.cpp")

include_directories(${CMAKE_SOURCE_DIR})
include_directories(${CMAKE_SOURCE_DIR}/Tests/Source)
include_directories(${CMAKE_SOURCE_DIR}/Server/Source)
#include_directories(${CMAKE_CURRENT_SOURCE_DIR}/Source/Server)

if(AG_ENABLE_ASAN AND AG_ENABLE_TSAN)
  message(FATAL_ERROR "AG_ENABLE_ASAN and AG_ENABLE_TSAN can not be combined.")
endif()

macro(ag_add_testrunner type)
  set(BINNAME "testrunner-${type}")
  message(STATUS "Target ${BINNAME} enabled.")
  juce_add_console_app(${BINNAME} PLUGINHOST_AU TRUE)
  juce_generate_juce_header(${BINNAME})

  target_sources(${BINNAME} PRIVATE
    ${AG_SOURCES_TESTS}
    ${AG_SOURCES_COMMON})

  target_compile_definitions(${BINNAME}
    PRIVATE
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_OGGVORBIS=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    PLUGIN_DIR="${CMAKE_BINARY_DIR}/lib"
    AG_VERSION="${AG_VERSION}"
    AG_UNIT_TESTS
    AG_TESTS_DATA="${CMAKE_SOURCE_DIR}/TestsData")

  if(${type} STREQUAL "server")
    target_sources(${BINNAME} PRIVATE ${AG_SOURCES_SERVER})
    target_compile_definitions(${BINNAME} PRIVATE
      AG_UNIT_TEST_SERVER
      AG_SERVER
      JUCE_PLUGINHOST_VST3=1
      JUCE_PLUGINHOST_VST=${AG_PLUGINHOST_VST})
  elseif(${type} STREQUAL "fx")
    target_sources(${BINNAME} PRIVATE ${AG_SOURCES_PLUGIN})
    target_compile_definitions(${BINNAME} PRIVATE
      AG_UNIT_TEST_PLUGIN_FX
      AG_PLUGIN)
  endif()

  set(LINK_LIBRARIES
    ${WEBP_LIBRARIES}
    juce::juce_core
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_graphics
    juce::juce_events
    juce::juce_audio_basics
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
    juce::juce_recommended_lto_flags)

  # only the server encodes and captures with FFmpeg
  if("${type}" STREQUAL "server")
    list(INSERT LINK_LIBRARIES 0 ${FFMPEG_LIBRARIES})
    if(WIN32)
      list(APPEND LINK_LIBRARIES AudioGridderServerData oleacc minhook::minhook setupapi newdev)
    endif()
  endif()

  if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    list(APPEND LINK_LIBRARIES "-framework AVFoundation -framework CoreMedia")
    if(AG_MACOS_TARGET STRGREATER_EQUAL 10.8)
      list(APPEND LINK_LIBRARIES "-framework VideoToolbox")
    endif()
  endif()

  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    list(INSERT LINK_LIBRARIES 0 "-Wl,--start-group")
    list(APPEND LINK_LIBRARIES "-Wl,--end-group")
  endif()

  target_link_libraries(${BINNAME}
    PRIVATE
    ${LINK_LIBRARIES})

  if(AG_ENABLE_ASAN)
    set(AG_SANITIZER address)
  elseif(AG_ENABLE_TSAN)
    set(AG_SANITIZER thread)
  endif()
  if(AG_SANITIZER)
    target_compile_options(${BINNAME} PRIVATE -fsanitize=${AG_SANITIZER} -fno-omit-frame-pointer -g)
    target_link_options(${BINNAME} PRIVATE -fsanitize=${AG_SANITIZER})
  endif()

endmacro()

if(AG_SDKS_ROOT)
  set(AG_PLUGINHOST_VST 1)
else()
  set(AG_PLUGINHOST_VST 0)
endif()

# The server uses screen capturing APIs, that have been removed with the macOS 15 SDK target
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND AG_MACOS_TARGET VERSION_GREATER_EQUAL 15)
  message(STATUS "Target testrunner-server disabled: needs a macOS target below 15.")
else()
  ag_add_testrunner(server)
endif()
ag_add_testrunner(fx)
