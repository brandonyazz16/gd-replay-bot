cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(GDReplayBot VERSION 0.1.0)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Set GEODE_SDK to where the Geode SDK is")
endif()

# The Rust half becomes a library that goes inside the mod.
set(BRAIN_TARGET x86_64-pc-windows-msvc)
set(BRAIN_LIB ${CMAKE_BINARY_DIR}/brain/${BRAIN_TARGET}/release/brain.lib)
file(GLOB BRAIN_SOURCES CONFIGURE_DEPENDS brain/src/*.rs brain/Cargo.toml)
add_custom_command(
    OUTPUT ${BRAIN_LIB}
    COMMAND cargo build --release --target ${BRAIN_TARGET} --target-dir ${CMAKE_BINARY_DIR}/brain
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/brain
    DEPENDS ${BRAIN_SOURCES}
)
add_custom_target(brain DEPENDS ${BRAIN_LIB})

file(GLOB SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(${PROJECT_NAME} SHARED ${SOURCES})
add_dependencies(${PROJECT_NAME} brain)
target_link_libraries(${PROJECT_NAME} ${BRAIN_LIB} ntdll userenv ws2_32 bcrypt synchronization)

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)
setup_geode_mod(${PROJECT_NAME})
