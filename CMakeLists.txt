cmake_minimum_required(VERSION 3.31)

project(
  pig-pen
  VERSION 0.1.0
  DESCRIPTION "A small observable world for a locally hosted LLM"
  LANGUAGES CXX
)

# harnesscpp::harnesscpp supplies -freflection for the model-facing types.
# GCC 16.2 fixes reflection bugs in 16.1. Earlier 16.0.x builds are snapshots.
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16.2)
  message(FATAL_ERROR "Pig Pen requires GCC 16.2 or newer with C++26 reflection")
endif()

# Pig Pen uses no C++ modules; skip the per-TU module dependency scan.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

option(PIGPEN_BUILD_TUI "Build the FTXUI terminal application" ON)
option(PIGPEN_BUILD_TESTS "Build pig-pen's test suite" ON)
option(PIGPEN_WARNINGS_AS_ERRORS "Treat warnings in pig-pen code as errors" ON)
set(
  PIGPEN_SCRY_SOURCE
  ""
  CACHE PATH
  "Deprecated path to a local harnesscpp checkout; prefer FETCHCONTENT_SOURCE_DIR_HARNESSCPP"
)
include(cmake/dependencies.cmake)

# Standard, include root, and warnings for a pig-pen target. Fetched
# dependencies are SYSTEM and never get these warnings. Everything is C++23
# except the reflection layer, which asks for C++26 privately so the standard
# never leaks into the targets that link it.
function(pigpen_target target)
  target_compile_features(${target} PUBLIC cxx_std_23)
  set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
  target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/src")
  target_compile_options(
    ${target}
    PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow
            $<$<BOOL:${PIGPEN_WARNINGS_AS_ERRORS}>:-Werror>
  )
endfunction()

add_library(pigpen_world STATIC src/world/world.cpp)
pigpen_target(pigpen_world)

# The runtime that needs no reflection: the turn loop, prompts, and world
# actions. It never links harnesscpp or includes its headers.
add_library(pigpen_core STATIC
  src/core/cli_options.cpp
  src/core/episode_runner.cpp
  src/core/prompt.cpp
  src/core/prompt_render.cpp
  src/core/world_tools.cpp
)
target_link_libraries(pigpen_core PUBLIC pigpen_world)
pigpen_target(pigpen_core)

# Keep harnesscpp and C++26 private to the agent layer so front ends can
# use Session without enabling reflection.
add_library(pigpen_agent STATIC
  src/agent/metrics_writer.cpp
  src/agent/prompt_file.cpp
  src/agent/harness_transport.cpp
  src/agent/session.cpp
  src/agent/world_tool_binding.cpp
)
target_link_libraries(pigpen_agent PUBLIC pigpen_core PRIVATE harnesscpp::harnesscpp)
pigpen_target(pigpen_agent)
target_compile_features(pigpen_agent PRIVATE cxx_std_26)

# Front-end-agnostic presentation helpers (animation timeline and tool
# summary formatting) shared by interactive front ends and the tests.
if(PIGPEN_BUILD_TUI OR PIGPEN_BUILD_TESTS)
  add_library(pigpen_ui STATIC src/ui/tool_format.cpp src/ui/world_animation.cpp)
  target_link_libraries(pigpen_ui PUBLIC pigpen_core)
  pigpen_target(pigpen_ui)
endif()

add_executable(pig-pen-headless src/app/headless_main.cpp)
target_link_libraries(pig-pen-headless PRIVATE pigpen_agent)
pigpen_target(pig-pen-headless)

if(PIGPEN_BUILD_TUI)
  add_library(pigpen_tui STATIC src/ui/scroll_view.cpp src/ui/tui_app.cpp)
  target_link_libraries(
    pigpen_tui
    PUBLIC ftxui::screen ftxui::dom ftxui::component pigpen_ui pigpen_agent
  )
  pigpen_target(pigpen_tui)

  add_executable(pig-pen src/app/tui_main.cpp)
  target_link_libraries(pig-pen PRIVATE pigpen_tui)
  pigpen_target(pig-pen)
endif()

if(PIGPEN_BUILD_TESTS)
  include(cmake/testing.cmake)
endif()
