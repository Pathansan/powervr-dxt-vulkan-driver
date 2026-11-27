cmake_minimum_required(VERSION 3.22)
project(powervr_dxt_vulkan_driver LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_library(vulkan_powervr_compat SHARED
    src/log.cpp
    src/pvr_bcn.cpp
    src/pvr_tbdr.cpp
    src/icd_main.cpp
)

target_include_directories(vulkan_powervr_compat PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(vulkan_powervr_compat PRIVATE
    -Wall -Wextra -Wno-unused-parameter -fvisibility=hidden
)

target_link_libraries(vulkan_powervr_compat PRIVATE
    log
    dl
)

set_target_properties(vulkan_powervr_compat PROPERTIES
    OUTPUT_NAME "vulkan.powervr_compat"
    LINK_FLAGS "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/icd.map"
)

add_library(vulkan_powervr_wrapper SHARED
    src/log.cpp
    src/pvr_bcn.cpp
    src/pvr_tbdr.cpp
    src/pvr_wrapper.cpp
)

target_include_directories(vulkan_powervr_wrapper PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(vulkan_powervr_wrapper PRIVATE
    -Wall -Wextra -Wno-unused-parameter -fvisibility=hidden
)

target_link_libraries(vulkan_powervr_wrapper PRIVATE
    log
    dl
)

set_target_properties(vulkan_powervr_wrapper PROPERTIES
    OUTPUT_NAME "vulkan_powervr_wrapper"
    LINK_FLAGS "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/wrapper.map"
)

add_executable(pvr_icd_test
    tests/pvr_icd_test.cpp
)

target_include_directories(pvr_icd_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(pvr_icd_test PRIVATE
    dl
)

# Standalone Turnip-style open-source Vulkan ICD talking directly to /dev/dri/renderD128
add_library(vulkan_dxt SHARED
    src/dxt/dxt_drm.cpp
    src/dxt/dxt_shader.cpp
    src/dxt/dxt_icd.cpp
)

target_include_directories(vulkan_dxt PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src/dxt
)

target_compile_options(vulkan_dxt PRIVATE
    -Wall -Wextra -Wno-unused-parameter -fvisibility=hidden
)

target_link_libraries(vulkan_dxt PRIVATE
    log
)

set_target_properties(vulkan_dxt PROPERTIES
    OUTPUT_NAME "vulkan_dxt"
    LINK_FLAGS "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/dxt/dxt.map"
)

add_executable(dxt_drm_test
    src/dxt/dxt_drm.cpp
    src/dxt/dxt_shader.cpp
    tests/dxt_drm_test.cpp
)

target_include_directories(dxt_drm_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src/dxt
)

target_link_libraries(dxt_drm_test PRIVATE
    dl
)
