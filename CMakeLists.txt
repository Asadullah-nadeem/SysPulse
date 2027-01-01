cmake_minimum_required(VERSION 3.16)
project(SysPulse VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Wpedantic)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SQLITE3 REQUIRED sqlite3)
pkg_check_modules(OPENSSL REQUIRED openssl)
pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
pkg_check_modules(APPIND REQUIRED ayatana-appindicator3-0.1)
pkg_check_modules(WEBKIT2GTK REQUIRED webkit2gtk-4.1)

add_library(syspulse_core STATIC
    src/common.cpp
    src/db.cpp
    src/metrics.cpp
    src/packages.cpp
    src/services.cpp
    src/system_extras.cpp
)

target_include_directories(syspulse_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${SQLITE3_INCLUDE_DIRS}
    ${OPENSSL_INCLUDE_DIRS}
)

target_link_libraries(syspulse_core PUBLIC
    ${SQLITE3_LIBRARIES}
    ${OPENSSL_LIBRARIES}
    pthread
)

add_executable(syspulse src/cli_main.cpp)
target_link_libraries(syspulse PRIVATE syspulse_core)

add_executable(syspulsed src/daemon_main.cpp)
target_link_libraries(syspulsed PRIVATE syspulse_core)

add_executable(syspulse-bar src/ui_main.cpp)
target_include_directories(syspulse-bar PRIVATE
    ${GTK3_INCLUDE_DIRS}
    ${APPIND_INCLUDE_DIRS}
    ${WEBKIT2GTK_INCLUDE_DIRS}
)
target_compile_options(syspulse-bar PRIVATE
    ${GTK3_CFLAGS_OTHER}
    ${APPIND_CFLAGS_OTHER}
    ${WEBKIT2GTK_CFLAGS_OTHER}
)
target_link_libraries(syspulse-bar PRIVATE
    syspulse_core
    ${GTK3_LIBRARIES}
    ${APPIND_LIBRARIES}
    ${WEBKIT2GTK_LIBRARIES}
)

enable_testing()
add_executable(syspulse_tests tests/test_core.cpp)
target_link_libraries(syspulse_tests PRIVATE syspulse_core)
add_test(NAME SysPulseCoreTests COMMAND syspulse_tests)

include(GNUInstallDirs)
install(TARGETS syspulse syspulsed syspulse-bar RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY assets/ui DESTINATION ${CMAKE_INSTALL_DATADIR}/syspulse)
install(DIRECTORY assets/icons DESTINATION ${CMAKE_INSTALL_DATADIR}/syspulse)
