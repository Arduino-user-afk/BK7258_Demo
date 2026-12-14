# BK7258 工程配置、编译与烧录指南

本文说明在 Armino AVDK SDK 中如何**新建并配置一个工程**、**工程目录里每个文件的含义**、以及**如何正确编译和烧录**。
以 `demo/ws2812_flash` 为例，其余工程结构完全一致。

---

## 1. 环境准备

### 1.1 SDK 目录

```
bk_avdk_smp/
├── ap/            AP 侧组件与驱动适配
├── cp/            CP 侧组件
├── components/    自定义组件（由工程显式引用）
├── demo/          自建工程（本文主角）
├── projects/      官方示例工程
├── tools/         构建脚本、打包与烧录工具
└── Makefile       顶层构建入口
```

### 1.2 工具链

| 项目 | 要求 |
| --- | --- |
| 编译器 | `arm-none-eabi-gcc` 10.3 系列（如 `gcc-arm-none-eabi-10.3-2021.10`） |
| 构建 | `make`、`cmake` (≥ 3.5)、Python 3 |
| 环境变量 | `arm-none-eabi-*` 所在 `bin` 目录必须在 `PATH` 中 |

验证：

```bash
arm-none-eabi-gcc -v      # 应输出 10.3.x
python3 --version
```

> 工具链压缩包体积超过 GitHub 单文件 100MB 上限，仓库未收录，需自行下载安装。

---

## 2. 新建一个工程

工程不是"从零写 Makefile"，而是**复制官方最小工程后裁剪**。

### 2.1 复制模板

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp
mkdir -p demo/my_app
cp -a projects/app/* demo/my_app/
cd demo/my_app
```

### 2.2 只保留 BK7258

官方模板同时带 BK7257 的配置与自测入口，需删除：

```bash
rm -rf ap/config/bk7257_ap
rm -rf cp/config/bk7257
rm -rf partitions/bk7257
rm -rf .ci app.rst build
```

### 2.3 修正 Makefile 的 SDK 路径

`demo/<工程>/Makefile` 中 `SDK_DIR` 必须指向 SDK 根目录（工程在 `demo/` 下，因此是 `../../`）：

```makefile
SDK_DIR ?= $(abspath ../../)

PROJECT_MAKE_FILE := $(SDK_DIR)/tools/build_tools/build_files/project_main.mk
ifeq ($(wildcard $(PROJECT_MAKE_FILE)),)
    $(error "$(PROJECT_MAKE_FILE) not exist, please check sdk directory.")
endif
include $(PROJECT_MAKE_FILE)
```

### 2.4 让根 `components/` 参与构建

`demo/<工程>/CMakeLists.txt`：

```cmake
cmake_minimum_required(VERSION 3.5)

# 避免无 git 时 cmake 读取版本失败
set(PROJECT_VER "1.0.0")

include($ENV{ARMINO_TOOLS_PATH}/build_tools/cmake/project.cmake)

set(EXTRA_COMPONENTS_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components
)

project(app)
```

`components/` 可以一开始为空，后续板级驱动、业务组件放这里，由工程通过 `PRIV_REQUIRES` 引用。
**不要把 SDK 内部源码拷进工程目录。**

---

## 3. 工程目录结构

```
demo/ws2812_flash/
├── CMakeLists.txt          工程顶层 CMake，声明 EXTRA_COMPONENTS_DIRS
├── Makefile                构建入口，定义 SDK_DIR
├── pj_config.mk            工程级构建变量（默认空）
├── 说明.md                 本工程的功能、引脚、命令说明
├── ap/                     AP 核（CM33 主核）代码
│   ├── CMakeLists.txt      源文件清单与依赖声明
│   ├── ap_main.c           AP 侧入口
│   ├── *.c / *.h           业务源文件
│   └── config/bk7258_ap/   AP 侧配置
│       ├── config              Kconfig 生成的工程配置（CONFIG_*）
│       ├── no_cli.config       关闭 CLI 的精简配置
│       ├── lwipopts_custom.h   lwIP 协议栈参数
│       ├── mbedtls_custom_config_file.h  mbedTLS 裁剪配置
│       └── usr_gpio_cfg.h      引脚复用与上电默认电平
├── cp/                     CP 核（协处理核）代码
│   ├── cp_main.c           CP 侧入口
│   └── config/bk7258/
│       ├── config, no_cli.config, usr_gpio_cfg.h   同上
│       ├── qspi_dl.csv         烧录工具的下载/分区描述
│       └── sub.bin             CP 侧子固件，打包时并入整包
├── partitions/bk7258/
│   ├── auto_partitions.csv     分区表（bootloader/app/数据区布局）
│   └── ram_regions.csv         内存区域划分
└── build/                  编译产物（不纳入仓库）
```

### 3.1 关键文件说明

| 文件 | 作用 | 何时改 |
| --- | --- | --- |
| `Makefile` | 把 `make bk7258` 转发给 SDK 顶层构建 | 工程位置变动时改 `SDK_DIR` |
| `CMakeLists.txt` | 声明额外组件目录 | 新增 `components/` 子目录后一般不用改 |
| `ap/CMakeLists.txt` | **源文件清单**与依赖（`PRIV_REQUIRES`） | 新增/删除 `.c` 必须改 `srcs` |
| `ap/ap_main.c` | AP 侧应用入口 | 业务初始化放这里 |
| `ap/config/bk7258_ap/config` | Kconfig 配置，形如 `CONFIG_XXX=y` | 开关功能、改日志等级等 |
| `usr_gpio_cfg.h` | 引脚复用表 | 换引脚、改上电电平 |
| `partitions/*.csv` | Flash 分区与 RAM 布局 | 改分区大小/新增数据区 |
| `cp/config/bk7258/sub.bin` | CP 子固件 | 由 SDK 提供，一般不动 |

### 3.2 如何查看工程目录

```bash
# 只看两层结构，忽略 build
tree -L 2 -I build demo/ws2812_flash

# 不装 tree 时
find demo/ws2812_flash -maxdepth 2 -not -path '*/build*' | sort

# 看某个工程实际参与编译的源文件
cat demo/ws2812_flash/ap/CMakeLists.txt
```

### 3.3 新增源文件的正确姿势

1. 把 `.c` / `.h` 放进 `ap/`（或 `components/<模块>/`）；
2. 修改 `ap/CMakeLists.txt` 的 `srcs`：

```cmake
set(incs .)
set(srcs ap_main.c ws2812.c uart.c)      # ← 在这里加文件名

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES cm33 driver bk7258_ap bsp_gpio bk_cli
)
```

3. 用到的 SDK 驱动要在 `PRIV_REQUIRES` 中声明，否则链接报未定义。

---

## 4. 编译

### 4.1 编译命令

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp/demo/ws2812_flash
make bk7258 -j8
```

- `bk7258` 是 **SOC 目标**（`TARGET := $(MAKECMDGOALS)`），必须作为 make 目标传入；
- 工程名自动取目录名（`PROJECT_NAME := $(notdir $(PROJECT_PATH))`）；
- 首次编译会完整配置 CMake，耗时较长，之后增量编译。

清理：

```bash
make clean          # 等价于 rm -rf ./build
```

### 4.2 编译产物

```
demo/<工程名>/build/bk7258/<工程名>/package/
├── all_final_qspi_dl.bin   整包固件（推荐烧录用这个）
├── all-app.bin             应用整包
├── app_pack.rbl            OTA / 升级用的打包文件
└── build_summary.txt       内存占用与镜像信息
```

### 4.3 编译成功判据

终端无 `error`，且上述 `package/` 目录中生成 `.bin`。
若修改过 `config` 或分区表，建议先 `make clean` 再编译，避免缓存配置残留。

---

## 5. 烧录

1. 开发板通过 USB Type-C 连接电脑；
2. 打开 **BKFIL / Beken 烧录工具**，选择
   `demo/<工程名>/build/bk7258/<工程名>/package/all_final_qspi_dl.bin`；
3. 按工具提示进入下载模式并开始烧录；
4. 烧录完成后复位开发板。

### 串口日志

| 项目 | 说明 |
| --- | --- |
| 端口 | CP UART0（USB Type-C / CH340K 对应的串口） |
| 波特率 | 115200，8N1 |
| 用途 | AP/CP 日志与 CLI 命令 |

看到启动日志（如 `READY: ...`）即说明固件运行正常。

---

## 6. 常见问题

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| `project_main.mk not exist` | `Makefile` 里 `SDK_DIR` 路径不对 | 改为 `$(abspath ../../)` |
| `please input soc target` | 没有传 SOC 目标 | 用 `make bk7258`，不要只写 `make` |
| 新增的 `.c` 没被编译 | 未加入 `ap/CMakeLists.txt` 的 `srcs` | 补充文件名后重新编译 |
| 链接报未定义符号 | 依赖未声明 | 在 `PRIV_REQUIRES` 中加入对应驱动组件 |
| 改了 `config` 不生效 | 构建缓存 | `make clean` 后重编 |
| 烧录成功但无日志 | 串口选错/波特率不对/占用 | 选 CP UART0，115200，关闭占用串口的程序 |
| 编译占用空间过大 | `build/` 未清理 | `make clean`；`build/` 不纳入版本管理 |
