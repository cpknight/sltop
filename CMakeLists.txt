cmake_minimum_required(VERSION 3.16)
project(sltop VERSION 0.4.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "build type" FORCE)
endif()

find_package(CURL REQUIRED)
find_package(Threads REQUIRED)
include(GNUInstallDirs)

add_library(sltop_core STATIC
    src/app.c
    src/canvas.c
    src/dish.c
    src/discover.c
    src/pb.c
    src/probe.c
    src/series.c
    src/term.c
    src/theme.c
    src/transport.c
    src/ui.c
    src/util.c
)
target_include_directories(sltop_core PUBLIC src)
target_compile_definitions(sltop_core PUBLIC _DEFAULT_SOURCE)
target_compile_options(sltop_core PRIVATE -Wall -Wextra)
target_link_libraries(sltop_core PUBLIC CURL::libcurl Threads::Threads m)

add_executable(sltop src/main.c)
target_link_libraries(sltop PRIVATE sltop_core)
target_compile_options(sltop PRIVATE -Wall -Wextra)
option(SLTOP_INSTALL_DESKTOP "Install a .desktop launcher entry" ON)
install(TARGETS sltop RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES docs/sltop.1 DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
if(SLTOP_INSTALL_DESKTOP)
    install(FILES packaging/sltop.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
endif()

enable_testing()
add_executable(test_core tests/test_core.c)
target_link_libraries(test_core PRIVATE sltop_core)
target_compile_options(test_core PRIVATE -Wall -Wextra)
add_test(NAME core COMMAND test_core)
