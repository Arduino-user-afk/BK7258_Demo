# BK7258 示例工程集合

[English](README_EN.md) | 中文（默认）

基于 **Beken Armino AVDK SMP** SDK 的 BK7258 示例工程集合，适配**立创实战派 BK7258 模组**（AP + CP 双核）。
所有工程均为 GCC + CMake/Make 构建，编译产物可直接烧录。

### 硬件平台与引脚

- BK7258 引脚图：[点击查看 BK7258 引脚图](https://wiki.lckfb.com/storage/html/bk7258-pinout/index.html)
- 本教程适配的开发板实物图：

![立创实战派 BK7258 开发板](docs/images/bk7258_board.jpg)

---

## 1. 分支说明

当前仓库只维护 `main` 分支，包含**完整 SDK 环境 + 全部 demo 示例工程**；示例工程统一位于 `demo/` 目录，克隆后即可直接编译。

## 2. 示例工程

| 工程 | 说明 | 主要引脚 |
| --- | --- | --- |
| `Hello` | 最小双核启动与串口日志示例，用于确认构建、启动、AP 入口正常 | — |
| `Button` | 轮询三个按键，通过 PWM 驱动 12 颗 WS2812B 显示对应纯色 | GPIO17/16/14，P18 |
| `EXTI` | 三个按键的 GPIO 外部中断（内部上拉、下降沿触发） | GPIO17/16/14 |
| `Timer` | 硬件定时器每 500ms 翻转状态，控制 WS2812 绿色亮/灭 | P18 |
| `Servo_test1` | 舵机 PWM 测试，0~180° 每秒递增 10° 循环 | P25 |
| `Servo_test2` | 4 路舵机库，默认软件 PWM（可切换硬件 PWM），接口兼容 Arduino Servo | P22~P25 |
| `SDcard_SPI` | SPI 模式 TF 卡读写：FatFs + VFS，演示创建、写入、追加、读取、删除和列目录 | SPI1: GPIO2/3/4/5，CD=GPIO15 |
| `Max98357_SD_MusicPlayer` | MAX98357 I2S 功放 + TF 卡多格式音乐播放器，三按键控制 | I2S: P6/P7/P9；SPI1: P2/3/4/5，CD=P15；KEY: P17/16/14 |
| `Uart1_test` | AP UART1 发送与硬件环回测试，CP UART0 查看日志 | UART1: GPIO0/1 |
| `Wifi` | 2.4GHz Wi-Fi AT 测试 | — |
| `Ws2812_flash` | 12 颗 WS2812 灯带驱动，串口命令控制灯效 | P18 / PWM0 |
| `I2C_0.96_OLED` | 0.96 寸 I2C OLED 显示（移植 STM32 显示库） | I2C1: SCL=P0, SDA=P1 |
| `U8g2_menu` | U8g2 驱动 128×64 SSD1306，多级菜单 + 按键操作 | I2C1，GPIO17/16 |
| `TFT_LCD_Test` | 240×240 ST7789 SPI 彩屏测试：上电刷红绿蓝并显示六色彩条 | 软件 SPI：SCL=P0，SDA=P1，CS=P20，RST=P40，DC=P41，BLK=P19 |
| `TFT_LCD_GIF` | 240×240 ST7789 彩屏 GIF 动画播放：静态图 → wait 提示 → 120×160 RLE GIF 循环 | 软件 SPI：SCL=P0，SDA=P1，CS=P20，RST=P40，DC=P41，BLK=P19 |
| `TFT_LCD_Video` | 240×240 ST7789 彩屏串口视频播放（FFmpeg 转 RGB565 流，921600bps 带 ACK 流控） | 软件 SPI 同上；视频串口 UART0：RX=P10，TX=P11（CP 控制台改 UART2 P30/P31） |
| `Local_TTS` | 离线 TTS 语音合成，MAX98357 播放，模型内嵌 AP Flash，串口输入中文合成 | I2S：BCLK=P6，LRC=P7，DIN=P9；串口 UART0：RX=P10，TX=P11 |
| `Lvgl_clock` | LVGL 8.3 海岸时钟 UI（ShoreUI 移植），240×240 方屏，支持 NTP/WiFi 实时时钟与串口切换场景/全景/自定义时钟 | 软件 SPI：SCL=P0，SDA=P1，CS=P20，RST=P40，DC=P41，BLK=P19 |
| `Servo_dog` / `Servo_dog2` | 四路舵机机器狗：动作/表情、WiFi 配网与网页控制、语音指令、SD 卡音乐和语音播报 | 舵机 P22~P25、I2C1 OLED P42/P43、音频 P6/P7/P8/P9/P28 |
| `Bluetooth_Player` | 蓝牙 A2DP 音箱，MAX98357 输出、AVRCP 音量与播放控制 | I2S: P6/P7/P9；模块控制 |
| `Bluetooth_Player2` | 蓝牙 A2DP 音箱，ES8311 + NS4150B 输出 | I2S0 与 I2C1 |
| `ES8311+NS4150B` | ES8311 编解码器 + NS4150B 功放音频环回测试 | I2S0 P6/P7/P8/P9/P28，I2C1 P42/P43 |
| `INMP441_Speaker` | INMP441 麦克风采集与 MAX98357 播放示例 | I2S 麦克风与功放引脚 |
| `Local_ASR` | 本地语音唤醒词识别（CMSIS DSP/NN 加速） | 麦克风/I2S |
| `Online_ASR` | 在线语音识别示例 | 麦克风/I2S |
| `Web_Audio_Input` | 网页端语音文字输入与控制示例 | 音频输入 + WiFi |
| `Web_Music_Player` | 网页控制 SD 卡音乐播放器，OLED 频谱显示 | SD 卡 SPI + ES8311/NS4150B |
| `Voice_Recording1` | 语音录音测试示例 | 麦克风/I2S |

每个工程的实现细节、串口命令和注意事项见 `demo/<工程名>/说明.md`。

## 3. 环境准备

### 3.1 SDK 目录

```
bk_avdk_smp/
├── ap/           AP 侧组件与驱动适配
├── cp/           CP 侧组件
├── components/   自定义组件（由工程显式引用）
├── demo/         自建工程
├── projects/     官方示例工程
├── tools/        构建脚本、打包与烧录工具
└── Makefile      顶层构建入口
```

### 3.2 工具链

| 项目 | 要求 |
| --- | --- |
| 编译器 | `arm-none-eabi-gcc` 10.3 系列（如 `gcc-arm-none-eabi-10.3-2021.10`） |
| 构建 | `make`、`cmake`（≥ 3.5）、Python 3 |
| 环境变量 | `arm-none-eabi-*` 所在 `bin` 目录必须在 `PATH` 中 |

验证：

```bash
arm-none-eabi-gcc -v      # 应输出 10.3.x
python3 --version
```

> 工具链压缩包体积超过 GitHub 单文件 100MB 上限，仓库未收录，需自行下载安装。

### 3.3 Windows 下使用 WSL2 + VS Code 搭建编译环境

BK7258 SDK 依赖 Linux 工具链，Windows 上推荐用 WSL2（Ubuntu 22.04）编译，Windows 侧负责烧录和串口查看。

#### 3.3.1 安装 WSL2 和 Ubuntu

要求 Windows 10 2004 及以上或 Windows 11，并在 BIOS 中开启 CPU 虚拟化（Intel VT-x / AMD-V）。

以管理员身份打开 PowerShell：

```powershell
# 一条命令安装 WSL2 和默认 Ubuntu，首次安装后按提示重启
wsl --install
```

也可以手动启用相关功能：

```powershell
dism.exe /online /enable-feature /featurename:Microsoft-Windows-Subsystem-Linux /all /norestart
dism.exe /online /enable-feature /featurename:VirtualMachinePlatform /all /norestart
```

重启电脑后继续：

```powershell
wsl --update
wsl --set-default-version 2
wsl --install -d Ubuntu-22.04
```

从开始菜单启动 Ubuntu，按提示设置 Linux 用户名和密码。安装完成后检查版本：

```powershell
wsl -l -v
```

确认 Ubuntu 的 `VERSION` 为 `2`；如果不是，执行：

```powershell
wsl --set-version Ubuntu-22.04 2
```

#### 3.3.2 在 WSL 中安装依赖并编译

打开 Ubuntu 终端，先安装基础依赖并配置 Git：

```bash
sudo apt update
sudo apt install -y git make cmake python3 python3-pip python3-venv unzip wget
git config --global user.name "your name"
git config --global user.email "you@example.com"
```

建议把源码放在 WSL 家目录，不要放在 `/mnt/c` 下，速度和权限更稳定：

```bash
mkdir -p ~/shizhanpai_bk7258
cd ~/shizhanpai_bk7258
git clone https://github.com/Arduino-user-afk/BK7258_Demo.git bk_avdk_smp
```

进入 SDK 根目录运行官方环境安装脚本（自动安装 arm-none-eabi-gcc、工具链依赖等）：

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp
sudo bash tools/env_tools/setup/armino_env_setup.sh
```

按脚本提示操作：

- 语言选择中文或英文均可；
- SOC 型号必须输入 `BK7258`；
- Python pip 国内源切换按需选择 `N` 或 `Y`；
- 安装完成后重新打开终端，或执行 `source ~/.bashrc`。

验证工具链：

```bash
arm-none-eabi-gcc -v   # 应显示 10.3.x
python3 --version
```

编译本工程：

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp/demo/Max98357_SD_MusicPlayer
make bk7258 -j8
```

产物位于：

```text
build/bk7258/Max98357_SD_MusicPlayer/package/all-app.bin
```

#### 3.3.3 使用 VS Code 连接 WSL

1. 在 Windows 上安装 VS Code。
2. 在扩展市场安装 **WSL** 扩展（`ms-vscode-remote.remote-wsl`），按需安装 **C/C++** 扩展。
3. 打开 Ubuntu 终端，进入 SDK 根目录并启动 VS Code：

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp
code .
```

4. 如果提示找不到 `code` 命令，也可以在 VS Code 左下角点击 `><`（Open a Remote Window）-> 选择 **Connect to WSL**，再打开 `/home/<用户名>/shizhanpai_bk7258/bk_avdk_smp`。
5. 连接成功后 VS Code 左下角应显示 `WSL: Ubuntu-22.04`。按 ``Ctrl + ` `` 打开集成终端，此时已经是 WSL 的 bash，直接执行 `make bk7258 -j8` 编译即可。
6. 建议把源码放在 WSL 文件系统内，不要直接打开 `C:\...` 下的目录，避免编译和文件监听变慢；可在 WSL 中执行 `git config --global core.autocrlf input` 避免 Windows 换行符问题。

#### 3.3.4 烧录与串口查看

WSL 内生成的固件可以在 Windows 烧录工具 BKFIL 中通过 UNC 路径访问：

```text
\\wsl$\Ubuntu\home\<用户名>\shizhanpai_bk7258\bk_avdk_smp\demo\Max98357_SD_MusicPlayer\build\bk7258\Max98357_SD_MusicPlayer\package\all-app.bin
```

也可以把 `all-app.bin` 复制到 Windows 目录后再选择。USB 烧录和 CP UART0 串口日志查看都在 Windows 侧进行，不需要把 USB 设备透传到 WSL。

## 4. 新建一个工程

工程不是“从零写 Makefile”，而是**复制官方最小工程后裁剪**。

### 4.1 复制模板

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp
mkdir -p demo/my_app
cp -a projects/app/* demo/my_app/
cd demo/my_app
```

### 4.2 只保留 BK7258

官方模板同时带 BK7257 的配置与自测入口，需删除：

```bash
rm -rf ap/config/bk7257_ap
rm -rf cp/config/bk7257
rm -rf partitions/bk7257
rm -rf .ci app.rst build
```

### 4.3 修正 Makefile 的 SDK 路径

`demo/<工程>/Makefile` 中 `SDK_DIR` 必须指向 SDK 根目录（工程在 `demo/` 下，因此是 `../../`）：

```makefile
SDK_DIR ?= $(abspath ../../)

PROJECT_MAKE_FILE := $(SDK_DIR)/tools/build_tools/build_files/project_main.mk
ifeq ($(wildcard $(PROJECT_MAKE_FILE)),)
    $(error "$(PROJECT_MAKE_FILE) not exist, please check sdk directory.")
endif
include $(PROJECT_MAKE_FILE)
```

### 4.4 让根 `components/` 参与构建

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

## 5. 工程目录结构

```
demo/Ws2812_flash/
├── CMakeLists.txt          工程顶层 CMake，声明 EXTRA_COMPONENTS_DIRS
├── Makefile                构建入口，定义 SDK_DIR
├── pj_config.mk            工程级构建变量（默认空）
├── 说明.md                 本工程的功能、引脚、命令说明
├── ap/                     AP 核（CM33 主核）代码
│   ├── CMakeLists.txt      源文件清单与依赖声明
│   ├── ap_main.c           AP 侧入口
│   ├── *.c / *.h           业务源文件
│   └── config/bk7258_ap/   AP 侧配置
│       ├── config                          Kconfig 生成的工程配置（CONFIG_*）
│       ├── no_cli.config                   关闭 CLI 的精简配置
│       ├── lwipopts_custom.h               lwIP 协议栈参数
│       ├── mbedtls_custom_config_file.h    mbedTLS 裁剪配置
│       └── usr_gpio_cfg.h                  引脚复用与上电默认电平
├── cp/                     CP 核（协处理核）代码
│   ├── cp_main.c           CP 侧入口
│   └── config/bk7258/
│       ├── config, no_cli.config, usr_gpio_cfg.h   同上
│       ├── qspi_dl.csv         烧录工具的下载/分区描述
│       └── sub.bin             CP 侧子固件，打包时并入整包
├── partitions/bk7258/
│   ├── auto_partitions.csv     分区表（bootloader / app / 数据区布局）
│   └── ram_regions.csv         内存区域划分
└── build/                  编译产物（不纳入仓库）
```

### 5.1 关键文件说明

| 文件 | 作用 | 何时改 |
| --- | --- | --- |
| `Makefile` | 把 `make bk7258` 转发给 SDK 顶层构建 | 工程位置变动时改 `SDK_DIR` |
| `CMakeLists.txt` | 声明额外组件目录 | 一般不用改 |
| `ap/CMakeLists.txt` | **源文件清单**与依赖（`PRIV_REQUIRES`） | 新增/删除 `.c` 必须改 `srcs` |
| `ap/ap_main.c` | AP 侧应用入口 | 业务初始化放这里 |
| `ap/config/bk7258_ap/config` | Kconfig 配置，形如 `CONFIG_XXX=y` | 开关功能、改日志等级等 |
| `usr_gpio_cfg.h` | 引脚复用表 | 换引脚、改上电电平 |
| `partitions/*.csv` | Flash 分区与 RAM 布局 | 改分区大小/新增数据区 |
| `cp/config/bk7258/sub.bin` | CP 子固件 | 由 SDK 提供，一般不动 |

### 5.2 如何查看工程目录

```bash
# 只看两层结构，忽略 build
tree -L 2 -I build demo/Ws2812_flash

# 不装 tree 时
find demo/Ws2812_flash -maxdepth 2 -not -path '*/build*' | sort

# 看某个工程实际参与编译的源文件
cat demo/Ws2812_flash/ap/CMakeLists.txt
```

### 5.3 新增源文件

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

## 6. 编译

### 6.1 编译命令

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp/demo/Ws2812_flash
make bk7258 
```

- `bk7258` 是 **SOC 目标**（`TARGET := $(MAKECMDGOALS)`），必须作为 make 目标传入；
- 工程名自动取目录名（`PROJECT_NAME := $(notdir $(PROJECT_PATH))`）；
- 首次编译会完整配置 CMake，耗时较长，之后增量编译。

清理：

```bash
make clean          # 等价于 rm -rf ./build
```

### 6.2 编译产物

```
demo/<工程名>/build/bk7258/<工程名>/package/
├── all-app.bin             应用固件（烧录用这个）
├── app_pack.rbl            OTA / 升级用的打包文件
└── build_summary.txt       内存占用与镜像信息
```

### 6.3 编译成功判据

终端无 `error`，且上述 `package/` 目录中生成 `.bin`。
若修改过 `config` 或分区表，建议先 `make clean` 再编译，避免缓存配置残留。

## 7. 烧录

1. 开发板通过 USB Type-C 连接电脑；
2. 打开 **BKFIL / Beken 烧录工具**，选择
   `demo/<工程名>/build/bk7258/<工程名>/package/all-app.bin`；
3. 按工具提示进入下载模式并开始烧录；
4. 烧录完成后复位开发板。

### 串口日志

| 项目 | 说明 |
| --- | --- |
| 端口 | CP UART0（USB Type-C / CH340K 对应的串口） |
| 波特率 | 115200，8N1 |
| 用途 | AP/CP 日志与 CLI 命令 |

看到启动日志（如 `READY: ...`）即说明固件运行正常。

## 8. 常见问题

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| `project_main.mk not exist` | `Makefile` 里 `SDK_DIR` 路径不对 | 改为 `$(abspath ../../)` |
| `please input soc target` | 没有传 SOC 目标 | 用 `make bk7258`，不要只写 `make` |
| 新增的 `.c` 没被编译 | 未加入 `ap/CMakeLists.txt` 的 `srcs` | 补充文件名后重新编译 |
| 链接报未定义符号 | 依赖未声明 | 在 `PRIV_REQUIRES` 中加入对应驱动组件 |
| 改了 `config` 不生效 | 构建缓存 | `make clean` 后重编 |
| 烧录成功但无日志 | 串口选错/波特率不对/占用 | 选 CP UART0，115200，关闭占用串口的程序 |
| 仓库体积过大 | `build/` 未清理 | `make clean`；`build/` 不纳入版本管理 |
| `Unknown CMake command "idf_component_register"` | 根目录 `components/` 中存在 ESP-IDF 组件（如 `TFT_eSPI`），且工程 CMake 加入了 `EXTRA_COMPONENTS_DIRS` | 不使用该组件时移除 `EXTRA_COMPONENTS_DIRS`，或把不兼容的 ESP-IDF 组件移出 `components/` |

## 9. 说明

- 仓库**不包含** `build/` 编译产物，克隆后需自行编译。
- 仓库**不包含**工具链压缩包（超过 GitHub 单文件 100MB 限制）。
- AP 侧日志默认通过 CP 串口（USB Type-C / CH340K）输出，具体端口与波特率以各工程 `说明.md` 为准。
