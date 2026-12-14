1.创建最小工程
创建方案目录并复制
在SDK里面创建了一个demo的文件来存放自己的程序，这个没有要求根据自己的需要来。命令如下所示：
(创建一个hello的目录并将标准工程的代码复制到hello目录下)
cd ~/shizhanpai_bk7258/bk_avdk_smp_sdk
mkdir -p  ./demo/hello
cp -a ./projects/app/* cd
cd ./demo/hello
ls


2.只保留 BK7258，删掉无关内容
SDK 的 app 同时带了 BK7257 配置和自测入口，最小工程只保留 BK7258：
(删除BK7257的配置和自测入口)
(删除BK7257的分区)
(删除BK7257的配置文件)
(删除BK7257的自测入口)
cd ~/shizhanpai_bk7258/bk_avdk_smp_sdk/demo/hello
rm -rf ap/config/bk7257_ap
rm -rf cp/config/bk7257
rm -rf partitions/bk7257
rm -rf .ci app.rst
rm -rf build

3.修正 Makefile 中的 SDK 路径
复制到工程后，工程在 bk_avdk_smp_sdk/demo/hello下，需要指定路径与 SDK 同级，更改内容改为：


SDK_DIR ?= $(abspath ../../)

PROJECT_MAKE_FILE := $(SDK_DIR)/tools/build_tools/build_files/project_main.mk
ifeq ($(wildcard $(PROJECT_MAKE_FILE)),)
    $(error "$(PROJECT_MAKE_FILE) not exist, please check sdk directory.")
endif
include $(PROJECT_MAKE_FILE)

4.让方案 components/ 参与构建
把根 CMakeLists.txt 改成：
cmake_minimum_required(VERSION 3.5)

# 避免无 git 时 cmake 去读版本失败；有 git 时也可以保留
set(PROJECT_VER "1.0.0")

include($ENV{ARMINO_TOOLS_PATH}/build_tools/cmake/project.cmake)

set(EXTRA_COMPONENTS_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components
)

project(app)
components/ 一开始可以为空；后续板级驱动、业务组件都放这里，由工程通过 PRIV_REQUIRES 引用。不要把 SDK 内部源码拷进方案仓库。