# Two Catch2 binaries (a C++23 one, and a reflection one that links harnesscpp),
# CLI checks against the headless binary, and Python loopback tests. No model
# server or external network needed; HTTP tests listen on loopback.

include(CTest)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG 56809e5282f104c5c8b570e7c2996cdc352d94f1
  GIT_PROGRESS TRUE
  SYSTEM
  EXCLUDE_FROM_ALL
)
# The tests parse logs and manifests independently of harnesscpp's codec.
FetchContent_Declare(
  nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG 65ee68451d8eb2b5f3a30b410476ab83deb3289b
  GIT_PROGRESS TRUE
  SYSTEM
  EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(Catch2 nlohmann_json)
list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)

# C++23 test TUs. They link the reflection layer's objects (Session,
# MetricsWriter) through pigpen_agent but never include a harnesscpp header.
add_executable(
  pigpen_tests
    tests/cli_options_tests.cpp
    tests/episode_runner_tests.cpp
    tests/metrics_writer_tests.cpp
    tests/prompt_file_tests.cpp
    tests/prompt_render_tests.cpp
    tests/prompt_tests.cpp
    tests/session_tests.cpp
    tests/tool_format_tests.cpp
    tests/world_animation_tests.cpp
    tests/world_tests.cpp
    tests/world_tools_tests.cpp
)
target_link_libraries(
  pigpen_tests
  PRIVATE Catch2::Catch2WithMain nlohmann_json::nlohmann_json pigpen_agent
          pigpen_ui
)
if(PIGPEN_BUILD_TUI)
  target_sources(pigpen_tests PRIVATE tests/tui_app_tests.cpp)
  target_link_libraries(pigpen_tests PRIVATE pigpen_tui)
endif()
# The prompt file tests read the checked-in prompts/ directory.
target_compile_definitions(
  pigpen_tests
  PRIVATE PIGPEN_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
)
pigpen_target(pigpen_tests)
catch_discover_tests(pigpen_tests)

# harnesscpp::harnesscpp carries C++26 and -freflection into these TUs.
add_executable(pigpen_reflection_tests tests/harness_transport_tests.cpp)
target_link_libraries(
  pigpen_reflection_tests
  PRIVATE
    Catch2::Catch2WithMain
    nlohmann_json::nlohmann_json
    pigpen_agent
    harnesscpp::harnesscpp
    harnesscpp::testing
)
pigpen_target(pigpen_reflection_tests)
catch_discover_tests(pigpen_reflection_tests)

add_test(NAME pigpen_headless_help COMMAND pig-pen-headless --help)
if(PIGPEN_BUILD_TUI)
  if(UNIX)
    add_test(
      NAME pigpen_tui_integration
      COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tui_integration_tests.py"
        "$<TARGET_FILE:pig-pen>"
    )
    set_tests_properties(pigpen_tui_integration PROPERTIES TIMEOUT 60)
  endif()
  add_test(NAME pigpen_tui_help COMMAND pig-pen --help)
  add_test(NAME pigpen_tui_requires_model COMMAND pig-pen)
  set_tests_properties(
    pigpen_tui_requires_model
    PROPERTIES PASS_REGULAR_EXPRESSION "--model is required"
  )
endif()

# Pass only when the headless binary prints the expected diagnostic.
function(pigpen_headless_rejects name diagnostic)
  add_test(NAME pigpen_headless_${name} COMMAND pig-pen-headless ${ARGN})
  set_tests_properties(
    pigpen_headless_${name}
    PROPERTIES PASS_REGULAR_EXPRESSION "${diagnostic}"
  )
endfunction()
pigpen_headless_rejects(requires_model "--model is required")
pigpen_headless_rejects(
  rejects_invalid_bounds
  "--max-tool-rounds must be in the range"
  --model m --max-tool-rounds 65
)
pigpen_headless_rejects(
  rejects_invalid_temperature
  "--temperature must be a finite number"
  --model m --temperature nan
)
pigpen_headless_rejects(
  rejects_invalid_sampling_seed
  "--sampling-seed must be in the range"
  --model m --sampling-seed 4294967296
)

add_test(
  NAME pigpen_headless_integration
  COMMAND
    "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/headless_integration_tests.py"
    "$<TARGET_FILE:pig-pen-headless>"
)
set_tests_properties(pigpen_headless_integration PROPERTIES TIMEOUT 45)

if(UNIX)
  foreach(signal IN ITEMS SIGINT SIGTERM)
    string(TOLOWER "${signal}" suffix)
    add_test(
      NAME pigpen_headless_graceful_${suffix}
      COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/headless_signal_tests.py"
        "$<TARGET_FILE:pig-pen-headless>"
        ${signal}
    )
    set_tests_properties(
      pigpen_headless_graceful_${suffix}
      PROPERTIES TIMEOUT 30
    )
  endforeach()
endif()
