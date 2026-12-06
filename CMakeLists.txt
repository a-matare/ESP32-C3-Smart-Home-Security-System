cmake_minimum_required(VERSION 3.16)

set(PROJECT_VER "1.0.1")

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/espressif__ssd1306"
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(task2a)