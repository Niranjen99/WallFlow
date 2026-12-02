include(FetchContent)

# GoogleTest is downloaded at configure time and used only by the tests.
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.17.0
  GIT_SHALLOW TRUE
)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
# Use the same C runtime as our code. In the ASan build that is the DLL one (/MD); without
# this GoogleTest would pick the static one and the linker would report a mismatch. Otherwise
# CMAKE_MSVC_RUNTIME_LIBRARY (top-level CMakeLists.txt) sets it for every target.
set(gtest_force_shared_crt ${WALLFLOW_SANITIZE} CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(wallflow_tests
  test_version.cpp
  test_desktop_layout.cpp
  test_coverage.cpp
  test_load_failures.cpp
  test_loop_range.cpp
  test_command_line.cpp
  test_playlist.cpp
  test_rotation.cpp
  test_monitors.cpp
  test_groups.cpp
  test_monitor_form.cpp
  test_folder_watcher.cpp
  test_settings.cpp
  test_settings_form.cpp
  test_settings_file.cpp
  test_autostart.cpp
  test_mpv_player.cpp
)
target_link_libraries(wallflow_tests PRIVATE wallflow_core GTest::gtest_main)
target_compile_definitions(wallflow_tests PRIVATE WALLFLOW_EXPECTED_VERSION="${PROJECT_VERSION}")
wallflow_copy_libmpv(wallflow_tests)

include(GoogleTest)
# PRE_TEST: list the tests when ctest runs, not while building.
gtest_discover_tests(wallflow_tests DISCOVERY_MODE PRE_TEST)
