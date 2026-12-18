cmake_minimum_required(VERSION 3.24)
project(TruekeysUiBridge VERSION 0.1.0 LANGUAGES CXX)

set(VISE_SDK_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.sdk/sdk/include" CACHE PATH
    "VISE SDK include folder (0.6.2 headers, C ABI 1.7)")

if(NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise.hpp")
    message(FATAL_ERROR
        "VISE SDK headers not found in ${VISE_SDK_INCLUDE_DIR}. Run plugin/build.sh first, "
        "or pass -DVISE_SDK_INCLUDE_DIR=<path to SDK include>.")
endif()

add_library(truekeys_ui_bridge MODULE truekeys_ui_bridge.cpp)
target_include_directories(truekeys_ui_bridge PRIVATE "${VISE_SDK_INCLUDE_DIR}")
target_compile_features(truekeys_ui_bridge PRIVATE cxx_std_20)
target_link_libraries(truekeys_ui_bridge PRIVATE shell32)

set_target_properties(truekeys_ui_bridge PROPERTIES
    PREFIX ""
    SUFFIX ".asi"
    CXX_EXTENSIONS OFF
)

if(MSVC)
    target_compile_options(truekeys_ui_bridge PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(truekeys_ui_bridge PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
