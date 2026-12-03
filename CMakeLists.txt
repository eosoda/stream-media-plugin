cmake_minimum_required(VERSION 3.28...3.30)

option(SM_STANDALONE_TESTS "Build standalone unit tests without OBS Studio or Qt dependencies" OFF)
option(SM_BUILD_TESTS "Build unit test suites" ON)
option(SM_ENABLE_CUE_PREVIEW "Enable isolated Cue Preview Monitor in the Dock" ON)

if(SM_STANDALONE_TESTS)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/buildspec.json" _sm_buildspec)
  string(JSON _sm_name GET ${_sm_buildspec} name)
  string(JSON _sm_version GET ${_sm_buildspec} version)
  string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" _sm_cmake_version "${_sm_version}")

  project(${_sm_name} VERSION ${_sm_cmake_version} LANGUAGES CXX)
  include(CTest)
else()
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

  string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" _cmake_version "${_version}")
  project(${_name} VERSION ${_cmake_version})

  include(CTest)

  option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
  option(ENABLE_QT "Use Qt functionality" ON)

  include(compilerconfig)
  include(defaults)
  include(helpers)

  add_library(${CMAKE_PROJECT_NAME} MODULE)

  find_package(libobs REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

  if(ENABLE_FRONTEND_API)
    find_package(obs-frontend-api REQUIRED)
    target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
  endif()

  if(ENABLE_QT)
    find_package(Qt6 REQUIRED COMPONENTS Widgets Core)
    target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
    target_compile_options(
      ${CMAKE_PROJECT_NAME}
      PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
    )
    set_target_properties(
      ${CMAKE_PROJECT_NAME}
      PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
    )
  endif()

  if(WIN32)
    target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE shell32 ole32 propsys gdi32 mfplat mfreadwrite mfuuid)
  endif()

  target_compile_features(${CMAKE_PROJECT_NAME} PRIVATE cxx_std_20)
  target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    SM_PLUGIN_VERSION="${_version}"
    SM_HAS_OBS=1
    $<$<BOOL:${ENABLE_FRONTEND_API}>:SM_HAS_FRONTEND=1>
    $<$<BOOL:${ENABLE_QT}>:SM_HAS_QT=1>
    $<$<BOOL:${SM_ENABLE_CUE_PREVIEW}>:SM_ENABLE_CUE_PREVIEW=1>
  )

  target_sources(
    ${CMAKE_PROJECT_NAME}
    PRIVATE
      src/plugin-main.cpp
      src/stream-media.cpp
      src/stream-media.h
      src/video/video-engine.cpp
      src/video/video-engine.h
      src/browser/browser-layer.cpp
      src/browser/browser-layer.h
      src/overlay/overlay-template.cpp
      src/overlay/overlay-template.h
      src/overlay/overlay-source.cpp
      src/overlay/overlay-source.h
      src/compositor/compositor.cpp
      src/compositor/compositor.h
      src/audio/audio-manager.cpp
      src/audio/audio-manager.h
      src/audio/audio-loudness.cpp
      src/audio/audio-loudness.h
      src/audio/audio-mixer.cpp
      src/audio/audio-mixer.h
      src/canvas/canvas-manager.cpp
      src/canvas/canvas-manager.h
      src/websocket/websocket-api.cpp
      src/websocket/websocket-api.h
      src/automation/stream-automation.cpp
      src/automation/stream-automation.h
      src/dragdrop/drop-handler.cpp
      src/dragdrop/drop-handler.h
      src/ui/theme.cpp
      src/ui/theme.h
      src/ui/undo-stack.cpp
      src/ui/undo-stack.h
      src/ui/dialogs.cpp
      src/ui/dialogs.h
      src/ui/overlay-template-dialogs.cpp
      src/ui/overlay-template-dialogs.h
      src/ui/overlay-dock-widget.cpp
      src/ui/overlay-dock-widget.h
      src/ui/rundown-rows.cpp
      src/ui/rundown-rows.h
      src/ui/dock-widget.cpp
      src/ui/dock-widget.h
      src/settings/settings.cpp
      src/settings/settings.h
      src/media/media-probe-cache.cpp
      src/media/media-probe-cache.h
      src/media/watch-folder.cpp
      src/media/watch-folder.h
  )

  if(SM_ENABLE_CUE_PREVIEW)
    target_sources(
      ${CMAKE_PROJECT_NAME}
      PRIVATE
        src/preview/cue-preview-widget.cpp
        src/preview/cue-preview-widget.h
    )
  endif()

  set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
endif()

if(SM_BUILD_TESTS OR SM_STANDALONE_TESTS)
  enable_testing()

  set(SM_CORE_SOURCES
    src/settings/settings.cpp
    src/settings/settings.h
    src/canvas/canvas-manager.cpp
    src/canvas/canvas-manager.h
    src/compositor/compositor.cpp
    src/compositor/compositor.h
    src/video/video-engine.cpp
    src/video/video-engine.h
    src/browser/browser-layer.cpp
    src/browser/browser-layer.h
    src/overlay/overlay-template.cpp
    src/overlay/overlay-template.h
    src/overlay/overlay-source.cpp
    src/overlay/overlay-source.h
    src/audio/audio-manager.cpp
    src/audio/audio-manager.h
    src/audio/audio-loudness.cpp
    src/audio/audio-loudness.h
    src/audio/audio-mixer.cpp
    src/audio/audio-mixer.h
    src/automation/stream-automation.cpp
    src/automation/stream-automation.h
    src/dragdrop/drop-handler.cpp
    src/dragdrop/drop-handler.h
    src/ui/theme.cpp
    src/ui/theme.h
    src/ui/undo-stack.cpp
    src/ui/undo-stack.h
    src/websocket/websocket-api.cpp
    src/websocket/websocket-api.h
    src/media/media-probe-cache.cpp
    src/media/media-probe-cache.h
    src/media/watch-folder.cpp
    src/media/watch-folder.h
  )

  if(SM_ENABLE_CUE_PREVIEW)
    list(APPEND SM_CORE_SOURCES
      src/preview/cue-preview-widget.cpp
      src/preview/cue-preview-widget.h
    )
  endif()

  add_library(sm-core-tests STATIC ${SM_CORE_SOURCES})
  target_compile_features(sm-core-tests PUBLIC cxx_std_20)
  target_include_directories(sm-core-tests PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_compile_definitions(sm-core-tests PUBLIC
    SM_STANDALONE_TESTS=1
    SM_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    $<$<BOOL:${SM_ENABLE_CUE_PREVIEW}>:SM_ENABLE_CUE_PREVIEW=1>
  )
  if(MSVC)
    target_compile_options(sm-core-tests PUBLIC /W4 /WX /utf-8)
  else()
    target_compile_options(sm-core-tests PUBLIC -Wall -Wextra -Wpedantic -Werror)
  endif()

  function(sm_add_unit_test test_target test_source)
    add_executable(${test_target} ${test_source})
    target_link_libraries(${test_target} PRIVATE sm-core-tests)
    add_test(NAME ${test_target} COMMAND ${test_target})
  endfunction()

  sm_add_unit_test(sm-video-tests tests/video-tests/video-tests.cpp)
  sm_add_unit_test(sm-browser-tests tests/browser-tests/browser-tests.cpp)
  sm_add_unit_test(sm-composition-tests tests/composition-tests/composition-tests.cpp)
  sm_add_unit_test(sm-websocket-tests tests/websocket-tests/websocket-tests.cpp)
  sm_add_unit_test(sm-dragdrop-tests tests/dragdrop-tests/dragdrop-tests.cpp)
  sm_add_unit_test(sm-automation-tests tests/automation-tests/automation-tests.cpp)
endif()
