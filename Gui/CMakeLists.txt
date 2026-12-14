cmake_minimum_required(VERSION 3.15)
project(OrionGui)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# GUI dùng lại class RobloxDumper trong Dumping/dumper_core.hpp và kernel_client.cpp
add_executable(OrionGui WIN32
    OrionGui.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../Dumping/kernel_client.cpp
)

target_include_directories(OrionGui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../Dumping)

set_target_properties(OrionGui PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}
)

if(WIN32)
    target_link_libraries(OrionGui PRIVATE psapi comdlg32 shell32 user32 gdi32)
    # Yeu cau quyen Administrator (can de doc bo nho / nap kernel driver)
    if(MSVC)
        set_target_properties(OrionGui PROPERTIES
            LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\"")
    endif()
endif()
