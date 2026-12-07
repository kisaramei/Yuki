cmake_minimum_required(VERSION 3.25)

project(Yuki LANGUAGES CXX)

include(CTest)

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

function(yuki_enable_strict_warnings target)
  if(
    CMAKE_CXX_COMPILER_ID STREQUAL "MSVC"
    OR
      (
        CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
        AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"
      )
  )
    target_compile_options(
      ${target}
      PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:/W4>"
        "$<$<COMPILE_LANGUAGE:CXX>:/WX>"
        "$<$<COMPILE_LANGUAGE:CXX>:/permissive->"
        "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>"
    )
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "^(AppleClang|Clang|GNU)$")
    target_compile_options(
      ${target}
      PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:-Wall>"
        "$<$<COMPILE_LANGUAGE:CXX>:-Wextra>"
        "$<$<COMPILE_LANGUAGE:CXX>:-Wpedantic>"
        "$<$<COMPILE_LANGUAGE:CXX>:-Wconversion>"
        "$<$<COMPILE_LANGUAGE:CXX>:-Wshadow>"
        "$<$<COMPILE_LANGUAGE:CXX>:-Werror>"
    )
  endif()
endfunction()

add_library(
  yuki_core
  STATIC
    core/src/config/SnowConfig.cpp
    core/src/dreamy/DreamySnowConfig.cpp
    core/src/dreamy/DreamySnowEngine.cpp
    core/src/scene/SceneTracker.cpp
    core/src/simulation/DeterministicRng.cpp
    core/src/simulation/FixedStepScheduler.cpp
    core/src/simulation/SnowSimulation.cpp
)

target_sources(
  yuki_core
  PUBLIC
    FILE_SET public_headers
    TYPE HEADERS
    BASE_DIRS core/include
    FILES
      core/include/yuki/config/SnowConfig.h
      core/include/yuki/dreamy/DreamySnowConfig.h
      core/include/yuki/dreamy/DreamySnowEngine.h
      core/include/yuki/geometry/Types.h
      core/include/yuki/render/RenderFrame.h
      core/include/yuki/scene/SceneTracker.h
      core/include/yuki/scene/SceneTypes.h
      core/include/yuki/scene/WindowScene.h
      core/include/yuki/simulation/DeterministicRng.h
      core/include/yuki/simulation/FixedStepScheduler.h
      core/include/yuki/simulation/SnowSimulation.h
)

target_compile_features(yuki_core PUBLIC cxx_std_20)
target_include_directories(
  yuki_core
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/core/include>"
)
yuki_enable_strict_warnings(yuki_core)

if(WIN32)
  enable_language(RC)

  add_executable(
    yuki_windows
    WIN32
      snow/src/Main.cpp
      snow/res/snow.rc
      platform/windows/Yuki.manifest
      platform/windows/AppSettings.cpp
      platform/windows/DisplayRegistry.cpp
      platform/windows/DreamySnowRenderer.cpp
      platform/windows/LegacySceneAdapter.cpp
      platform/windows/WindowSceneProvider.cpp
      platform/windows/D2DParticleRenderer.cpp
  )

  target_compile_features(yuki_windows PRIVATE cxx_std_20)
  target_compile_definitions(yuki_windows PRIVATE NOMINMAX UNICODE _UNICODE _WINDOWS)
  target_include_directories(
    yuki_windows
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/snow/src"
      "${CMAKE_CURRENT_SOURCE_DIR}/snow/res"
      "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows"
  )
  target_link_libraries(
    yuki_windows
    PRIVATE
      yuki_core
      d2d1
      d3d11
      dxgi
      dcomp
      dwmapi
      comctl32
      shell32
      user32
      gdi32
      ole32
      shcore
  )
  yuki_enable_strict_warnings(yuki_windows)

  add_executable(
    scene_probe
      tools/windows/SceneProbe.cpp
      platform/windows/DisplayRegistry.cpp
      platform/windows/LegacySceneAdapter.cpp
      platform/windows/WindowSceneProvider.cpp
  )
  target_compile_features(scene_probe PRIVATE cxx_std_20)
  target_compile_definitions(
    scene_probe
    PRIVATE
      NOMINMAX
      UNICODE
      _UNICODE
  )
  target_include_directories(
    scene_probe
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows"
  )
  target_link_libraries(
    scene_probe
    PRIVATE
      yuki_core
      dwmapi
      gdi32
      ole32
      shcore
      user32
  )
  yuki_enable_strict_warnings(scene_probe)
endif()

if(BUILD_TESTING)
  add_executable(yuki_dreamy_snow_tests tests/core/DreamySnowTests.cpp)
  target_compile_features(yuki_dreamy_snow_tests PRIVATE cxx_std_20)
  target_link_libraries(yuki_dreamy_snow_tests PRIVATE yuki_core)
  yuki_enable_strict_warnings(yuki_dreamy_snow_tests)
  add_test(NAME yuki_dreamy_snow_tests COMMAND yuki_dreamy_snow_tests)
  set_tests_properties(yuki_dreamy_snow_tests PROPERTIES LABELS "core;dreamy")

  add_executable(yuki_core_tests tests/core/CoreTests.cpp)
  target_compile_features(yuki_core_tests PRIVATE cxx_std_20)
  target_link_libraries(yuki_core_tests PRIVATE yuki_core)
  yuki_enable_strict_warnings(yuki_core_tests)

  add_test(NAME yuki_core_tests COMMAND yuki_core_tests)
  set_tests_properties(yuki_core_tests PROPERTIES LABELS "core")

  add_executable(
    yuki_scene_tracker_window_tests
    tests/core/SceneTrackerWindowTests.cpp
  )
  target_compile_features(
    yuki_scene_tracker_window_tests
    PRIVATE cxx_std_20
  )
  target_link_libraries(
    yuki_scene_tracker_window_tests
    PRIVATE yuki_core
  )
  yuki_enable_strict_warnings(yuki_scene_tracker_window_tests)
  add_test(
    NAME yuki_scene_tracker_window_tests
    COMMAND yuki_scene_tracker_window_tests
  )
  set_tests_properties(
    yuki_scene_tracker_window_tests
    PROPERTIES LABELS "core;scene"
  )

  add_test(
    NAME yuki_core_public_headers_are_platform_neutral
    COMMAND
      "${CMAKE_COMMAND}"
      "-DYUKI_CORE_INCLUDE_DIR:PATH=${CMAKE_CURRENT_SOURCE_DIR}/core/include"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckCoreHeaders.cmake"
  )
  set_tests_properties(
    yuki_core_public_headers_are_platform_neutral
    PROPERTIES LABELS "core;architecture"
  )

  if(WIN32)
    add_executable(
      yuki_windows_tests
      tests/windows/DisplayRegistryTests.cpp
      platform/windows/DisplayRegistry.cpp
      platform/windows/Yuki.manifest
    )
    target_compile_features(yuki_windows_tests PRIVATE cxx_std_20)
    target_compile_definitions(
      yuki_windows_tests
      PRIVATE
        NOMINMAX
        UNICODE
        _UNICODE
    )
    target_include_directories(
      yuki_windows_tests
      PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows"
    )
    target_link_libraries(
      yuki_windows_tests
      PRIVATE
        yuki_core
        user32
        shcore
    )
    yuki_enable_strict_warnings(yuki_windows_tests)

    add_test(NAME yuki_windows_display_tests COMMAND yuki_windows_tests)
    set_tests_properties(
      yuki_windows_display_tests
      PROPERTIES LABELS "windows;display"
    )

    add_executable(
      yuki_windows_display_retry_tests
      tests/windows/DisplayRefreshRetryTests.cpp
    )
    target_compile_features(yuki_windows_display_retry_tests PRIVATE cxx_std_20)
    target_include_directories(
      yuki_windows_display_retry_tests
      PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows"
    )
    yuki_enable_strict_warnings(yuki_windows_display_retry_tests)
    add_test(
      NAME yuki_windows_display_retry_tests
      COMMAND yuki_windows_display_retry_tests
    )
    set_tests_properties(
      yuki_windows_display_retry_tests
      PROPERTIES LABELS "windows;display"
    )

    add_executable(
      yuki_windows_scene_tests
      tests/windows/WindowSceneProviderTests.cpp
      platform/windows/WindowSceneProvider.cpp
    )
    target_compile_features(yuki_windows_scene_tests PRIVATE cxx_std_20)
    target_compile_definitions(
      yuki_windows_scene_tests
      PRIVATE
        NOMINMAX
        UNICODE
        _UNICODE
    )
    target_include_directories(
      yuki_windows_scene_tests
      PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows"
    )
    target_link_libraries(
      yuki_windows_scene_tests
      PRIVATE
        yuki_core
        user32
        dwmapi
        gdi32
        ole32
    )
    yuki_enable_strict_warnings(yuki_windows_scene_tests)
    add_test(NAME yuki_windows_scene_tests COMMAND yuki_windows_scene_tests)
    set_tests_properties(
      yuki_windows_scene_tests
      PROPERTIES LABELS "windows;scene"
    )

    add_executable(
      yuki_windows_scene_fixture_tests
      tests/windows/WindowSceneFixtureTests.cpp
      platform/windows/WindowSceneProvider.cpp
      platform/windows/LegacySceneAdapter.cpp
      platform/windows/DisplayRegistry.cpp
    )
    target_compile_features(
      yuki_windows_scene_fixture_tests
      PRIVATE cxx_std_20
    )
    target_compile_definitions(
      yuki_windows_scene_fixture_tests
      PRIVATE
        NOMINMAX
        UNICODE
        _UNICODE
    )
    target_include_directories(
      yuki_windows_scene_fixture_tests
      PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows"
    )
    target_link_libraries(
      yuki_windows_scene_fixture_tests
      PRIVATE
        yuki_core
        user32
        dwmapi
        gdi32
        ole32
        shcore
    )
    yuki_enable_strict_warnings(yuki_windows_scene_fixture_tests)
    add_test(
      NAME yuki_windows_scene_fixture_tests
      COMMAND yuki_windows_scene_fixture_tests
    )
    set_tests_properties(
      yuki_windows_scene_fixture_tests
      PROPERTIES LABELS "windows;scene;fixture"
    )

    add_executable(
      yuki_windows_scene_adapter_tests
      tests/windows/LegacySceneAdapterTests.cpp
      platform/windows/LegacySceneAdapter.cpp
      platform/windows/DisplayRegistry.cpp
    )
    target_compile_features(
      yuki_windows_scene_adapter_tests
      PRIVATE cxx_std_20
    )
    target_compile_definitions(
      yuki_windows_scene_adapter_tests
      PRIVATE
        NOMINMAX
        UNICODE
        _UNICODE
    )
    target_include_directories(
      yuki_windows_scene_adapter_tests
      PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows"
    )
    target_link_libraries(
      yuki_windows_scene_adapter_tests
      PRIVATE
        yuki_core
        user32
        shcore
    )
    yuki_enable_strict_warnings(yuki_windows_scene_adapter_tests)
    add_test(
      NAME yuki_windows_scene_adapter_tests
      COMMAND yuki_windows_scene_adapter_tests
    )
    set_tests_properties(
      yuki_windows_scene_adapter_tests
      PROPERTIES LABELS "windows;scene;adapter"
    )
  endif()
endif()
