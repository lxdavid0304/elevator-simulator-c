cmake_minimum_required(VERSION 3.16)
project(elevator_sim C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Strict warning flags for project-owned sources only (never applied to third_party)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    set(PROJECT_WARNING_FLAGS -Wall -Wextra -Wpedantic -Wshadow -Werror)
elseif(MSVC)
    set(PROJECT_WARNING_FLAGS /W4 /WX)
else()
    set(PROJECT_WARNING_FLAGS)
endif()

# Headless core simulation library (zero curses dependency)
add_library(elevator_core STATIC
    src/sim.c
)
target_include_directories(elevator_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(elevator_core PRIVATE ${PROJECT_WARNING_FLAGS})

# Platform curses backend
if(WIN32)
    file(GLOB PDCURSES_CORE_SRCS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pdcurses/pdcurses/*.c")
    file(GLOB PDCURSES_WINCON_SRCS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pdcurses/wincon/*.c")

    add_library(pdcurses STATIC
        ${PDCURSES_CORE_SRCS}
        ${PDCURSES_WINCON_SRCS}
    )
    # SYSTEM suppresses -Wpedantic/-Werror on third-party curses.h when included by ui.c
    target_include_directories(pdcurses SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pdcurses")
    set_target_properties(pdcurses PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS ON
    )
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(pdcurses PRIVATE -std=gnu99 -w)
    endif()
    set(CURSES_TARGET pdcurses user32)
else()
    find_package(Curses REQUIRED)
    set(CURSES_TARGET ${CURSES_LIBRARIES})
endif()

# Main interactive simulator executable
add_executable(elevator_sim
    src/main.c
    src/ui.c
)
target_include_directories(elevator_sim PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(NOT WIN32)
    target_include_directories(elevator_sim SYSTEM PRIVATE ${CURSES_INCLUDE_DIRS})
endif()
target_compile_options(elevator_sim PRIVATE ${PROJECT_WARNING_FLAGS})
target_link_libraries(elevator_sim PRIVATE elevator_core ${CURSES_TARGET})
if(MINGW)
    target_link_options(elevator_sim PRIVATE -static-libgcc)
endif()

# Automated unit test executable (headless, standard <assert.h>)
enable_testing()
add_executable(test_elevator
    tests/test_elevator.c
)
target_include_directories(test_elevator PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(test_elevator PRIVATE ${PROJECT_WARNING_FLAGS})
target_link_libraries(test_elevator PRIVATE elevator_core)
if(MINGW)
    target_link_options(test_elevator PRIVATE -static-libgcc)
endif()

add_test(NAME test_elevator COMMAND test_elevator)
