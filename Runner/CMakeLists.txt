cmake_minimum_required(VERSION 3.20)
project(DelveRunner LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# The same source files Unreal builds, minus the one that registers the Unreal module.
set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../Source/DelveCore)
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS ${CORE_DIR}/Private/*.cpp)
list(FILTER CORE_SOURCES EXCLUDE REGEX "DelveCoreModule\\.cpp$")

add_library(DelveCore STATIC ${CORE_SOURCES})
target_include_directories(DelveCore PUBLIC ${CORE_DIR}/Public)
target_compile_features(DelveCore PUBLIC cxx_std_20)
set_target_properties(DelveCore PROPERTIES CXX_EXTENSIONS OFF)

# Match Unreal's limits, so code that only works here is caught here.
if(MSVC)
  target_compile_options(DelveCore PUBLIC /W4 /WX /permissive- /fp:precise /utf-8 /D_HAS_EXCEPTIONS=0)
else()
  target_compile_options(DelveCore PUBLIC -Wall -Wextra -Wshadow -Wconversion -Wdouble-promotion -Werror
    -fno-exceptions -fno-rtti)
endif()

find_package(Threads REQUIRED)
add_executable(delve main.cpp)
target_link_libraries(delve PRIVATE DelveCore Threads::Threads)
target_compile_definitions(delve PRIVATE DELVE_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../Data")

enable_testing()
add_test(NAME rules COMMAND delve test)
