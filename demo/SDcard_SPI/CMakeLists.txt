cmake_minimum_required(VERSION 3.5)

# 避免无 git 时 cmake 去读版本失败；有 git 时也可以保留
set(PROJECT_VER "1.0.0")

include($ENV{ARMINO_TOOLS_PATH}/build_tools/cmake/project.cmake)

set(EXTRA_COMPONENTS_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components
)

project(app)