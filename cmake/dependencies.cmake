# Third-party dependencies, pinned. Everything is fetched SYSTEM (no warnings
# from pinned code) and EXCLUDE_FROM_ALL (only what pig-pen links is built).
# Upstream tests, examples, and install rules already default to off when a
# project is not top-level, so only non-default choices are set here.
#
# To build against a local harnesscpp checkout instead of the pinned revision:
#   cmake --preset dev -DFETCHCONTENT_SOURCE_DIR_HARNESSCPP=/absolute/path/to/harnesscpp
include(FetchContent)

# harnesscpp::testing (the scripted HTTP server) is only needed by the test suite.
set(HARNESSCPP_BUILD_TESTING_SUPPORT ${PIGPEN_BUILD_TESTS} CACHE BOOL "" FORCE)

# Honor existing local overrides after the upstream rename. Resolve legacy
# paths from the project root and reject conflicting checkouts.
foreach(legacy IN ITEMS PIGPEN_SCRY_SOURCE FETCHCONTENT_SOURCE_DIR_SCRY)
  if(${legacy})
    get_filename_component(checkout "${${legacy}}" ABSOLUTE
                           BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${checkout}/CMakeLists.txt")
      message(FATAL_ERROR "${legacy} does not contain CMakeLists.txt: ${checkout}")
    endif()
    if(FETCHCONTENT_SOURCE_DIR_HARNESSCPP)
      get_filename_component(selected "${FETCHCONTENT_SOURCE_DIR_HARNESSCPP}"
                             ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
      if(NOT checkout STREQUAL selected)
        message(FATAL_ERROR
          "${legacy} and FETCHCONTENT_SOURCE_DIR_HARNESSCPP select different checkouts")
      endif()
    endif()
    message(DEPRECATION
      "${legacy} is deprecated; use FETCHCONTENT_SOURCE_DIR_HARNESSCPP")
    set(FETCHCONTENT_SOURCE_DIR_HARNESSCPP "${checkout}")
  endif()
endforeach()

FetchContent_Declare(
  harnesscpp
  GIT_REPOSITORY https://github.com/crybo-rybo/harnesscpp.git
  GIT_TAG v0.13.0
  GIT_PROGRESS TRUE
  SYSTEM
  EXCLUDE_FROM_ALL
)

FetchContent_MakeAvailable(harnesscpp)

if(NOT TARGET harnesscpp::harnesscpp)
  message(FATAL_ERROR "The selected harnesscpp source does not provide harnesscpp::harnesscpp")
endif()

if(PIGPEN_BUILD_TUI)
  set(FTXUI_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)

  FetchContent_Declare(
    ftxui
    GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI.git
    GIT_TAG v6.1.9
    GIT_PROGRESS TRUE
    SYSTEM
    EXCLUDE_FROM_ALL
  )
  FetchContent_MakeAvailable(ftxui)
endif()
