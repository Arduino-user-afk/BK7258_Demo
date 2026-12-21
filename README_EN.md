# BK7258 Example Projects

[中文](README.md) | English

A collection of BK7258 example projects built on the **Beken Armino AVDK SMP** SDK, targeting the LCKFB (立创实战派) BK7258 development board with AP + CP dual cores.
All projects are built with GCC + CMake/Make, and the generated images can be flashed directly.

---

## 1. Branches

| Branch | Content |
| --- | --- |
| `main` | Demo projects only — each project sits at the repository root |
| `full-sdk` | **Complete SDK environment + demo projects**, with projects under `demo/` and ready to build |

The two branches have independent histories and do not affect each other.

> `Max98357_SD_MusicPlayer` also depends on SDK changes in the `full-sdk` branch (FatFs CP936 long Chinese file names, player/pipeline log tweaks). Sync those changes when using it alone on `main`, or use the `full-sdk` branch directly.

## 2. Demo projects

| Project | Description | Main pins |
| --- | --- | --- |
| `Hello` | Minimal dual-core boot and UART log example, verifies build, boot and AP entry | — |
| `Button` | Polls three buttons and drives 12 WS2812B LEDs with solid colors via PWM | GPIO17/16/14, P18 |
| `EXTI` | GPIO external interrupts for three buttons (pull-up, falling edge) | GPIO17/16/14 |
| `Timer` | Hardware timer toggles the WS2812 strip (green on/off) every 500 ms | P18 |
| `Servo_test1` | PWM servo test: sweeps 0-180° by 10° per second | P25 |
| `Servo_test2` | 4-channel servo library, software PWM by default (hardware PWM optional) | P22~P25 |
| `SDcard_SPI` | TF card over SPI with FatFs + VFS: create, write, append, read, delete and list demo | SPI1: GPIO2/3/4/5, CD=GPIO15 |
| `Max98357_SD_MusicPlayer` | MAX98357 I2S amp + TF-card multi-format music player with three-button control | I2S: P6/P7/P9; SPI1: P2/3/4/5, CD=P15; KEY: P17/16/14 |
| `Uart1_test` | AP UART1 transmit and hardware loopback; logs on CP UART0 | UART1: GPIO0/1 |
| `Wifi` | 2.4 GHz Wi-Fi AT test | — |
| `Ws2812_flash` | 12-LED WS2812 strip driver with CLI-controlled effects | P18 / PWM0 |
| `I2C_0.96_OLED` | 0.96" I2C OLED display (STM32 display library port) | I2C1: SCL=P0, SDA=P1 |
| `U8g2_menu` | U8g2 driven 128×64 SSD1306 with a multi-level menu and buttons | I2C1, GPIO17/16 |
| `Servo_dog` | Quad-servo robot dog actions, OLED expressions, web control and angle calibration | Servos P22~P25, OLED I2C1 |
| `Voice_Recording1` | ES8311 microphone recording to WAV on a SPI TF card | ES8311 I2C1/I2S, TF SPI1, key P17 |
| `ES8311+NS4150B` | ES8311 mic capture + NS4150B speaker loopback test | I2C1, I2S |
| `INMP441_Speaker` | INMP441 digital mic capture with real-time MAX98357 playback | I2S RX P40/P41/P42, I2S TX P6/P7/P9 |
| `Bluetooth_Player` | Classic Bluetooth A2DP speaker with SBC decode and MAX98357 output | Bluetooth, I2S P6/P7/P9 |
| `Bluetooth_Player2` | Classic Bluetooth A2DP speaker with SBC decode and ES8311 + NS4150B output | Bluetooth, I2C1, I2S |
| `Online_ASR` | ES8311/INMP441 capture + VAD sentence upload to FunASR | I2C1/I2S or I2S RX |
| `Local_ASR` | Local offline speech recognition project (minimal entry for now) | — |

Implementation details, CLI commands and caveats for each project are in `<project>/说明.md`.

## 3. Environment

### 3.1 SDK layout

```
bk_avdk_smp/
├── ap/           AP side components and driver adaptation
├── cp/           CP side components
├── components/   Custom components referenced explicitly by projects
├── demo/         User projects
├── projects/     Official example projects
├── tools/        Build scripts, packaging and flashing tools
└── Makefile      Top-level build entry
```

### 3.2 Toolchain

| Item | Requirement |
| --- | --- |
| Compiler | `arm-none-eabi-gcc` 10.3 series (e.g. `gcc-arm-none-eabi-10.3-2021.10`) |
| Build tools | `make`, `cmake` (>= 3.5), Python 3 |
| Environment | The `bin` directory of the toolchain must be in `PATH` |

Verify:

```bash
arm-none-eabi-gcc -v      # should print 10.3.x
python3 --version
```

> The toolchain archive exceeds GitHub's 100 MB per-file limit and is not included in this repository.

### 3.3 Windows build environment: WSL2 + VS Code

The BK7258 SDK relies on a Linux toolchain. On Windows, the recommended setup is to build inside WSL2 (Ubuntu 22.04) and use Windows only for flashing and serial logs.

#### 3.3.1 Install WSL2 and Ubuntu

Requires Windows 10 2004+ or Windows 11, with CPU virtualization enabled in BIOS (Intel VT-x / AMD-V).

Open PowerShell as Administrator:

```powershell
# Install WSL2 and the default Ubuntu; reboot if prompted
wsl --install
```

Or enable the features manually:

```powershell
dism.exe /online /enable-feature /featurename:Microsoft-Windows-Subsystem-Linux /all /norestart
dism.exe /online /enable-feature /featurename:VirtualMachinePlatform /all /norestart
```

After rebooting:

```powershell
wsl --update
wsl --set-default-version 2
wsl --install -d Ubuntu-22.04
```

Launch Ubuntu from the Start menu and set the Linux username and password. Check the version:

```powershell
wsl -l -v
```

Make sure Ubuntu shows `VERSION` as `2`; otherwise run:

```powershell
wsl --set-version Ubuntu-22.04 2
```

#### 3.3.2 Install dependencies and build inside WSL

Open the Ubuntu terminal and install the base packages and configure Git:

```bash
sudo apt update
sudo apt install -y git make cmake python3 python3-pip python3-venv unzip wget
git config --global user.name "your name"
git config --global user.email "you@example.com"
```

Keep the source tree in the WSL home directory instead of `/mnt/c` for better performance and permissions:

```bash
mkdir -p ~/shizhanpai_bk7258
cd ~/shizhanpai_bk7258
git clone -b full-sdk https://github.com/Arduino-user-afk/BK7258_Demo.git bk_avdk_smp
```

Run the official environment setup script from the SDK root (installs arm-none-eabi-gcc and tool dependencies):

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp
sudo bash tools/env_tools/setup/armino_env_setup.sh
```

Follow the prompts:

- Choose Chinese or English language;
- Enter `BK7258` as the SOC model;
- Choose `N` or `Y` for the pip mirror switch as needed;
- Reopen the terminal after installation, or run `source ~/.bashrc`.

Verify the toolchain:

```bash
arm-none-eabi-gcc -v   # should print 10.3.x
python3 --version
```

Build this project:

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp/demo/Max98357_SD_MusicPlayer
make bk7258 -j8
```

Output:

```text
build/bk7258/Max98357_SD_MusicPlayer/package/Max98357_SD_MusicPlayer.bin
```

#### 3.3.3 Connect VS Code to WSL

1. Install VS Code on Windows.
2. Install the **WSL** extension (`ms-vscode-remote.remote-wsl`) from the marketplace, and optionally the **C/C++** extension.
3. In the Ubuntu terminal, enter the SDK root and launch VS Code:

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp
code .
```

4. If the `code` command is not found, click `><` (Open a Remote Window) at the bottom-left of VS Code -> **Connect to WSL**, then open `/home/<user>/shizhanpai_bk7258/bk_avdk_smp`.
5. The bottom-left corner should show `WSL: Ubuntu-22.04`. Press ``Ctrl + ` `` to open the integrated terminal (already a WSL bash) and run `make bk7258 -j8`.
6. Keep sources inside the WSL filesystem rather than opening directories under `C:\...` to avoid slow builds and file watching; run `git config --global core.autocrlf input` in WSL to avoid CRLF issues.

#### 3.3.4 Flashing and serial logs

The firmware generated inside WSL can be selected directly in the BKFIL flash tool on Windows through the UNC path:

```text
\\wsl$\Ubuntu\home\<user>\shizhanpai_bk7258\bk_avdk_smp\demo\Max98357_SD_MusicPlayer\build\bk7258\Max98357_SD_MusicPlayer\package\Max98357_SD_MusicPlayer.bin
```

Alternatively copy `<project>.bin` to a Windows folder first. USB flashing and CP UART0 serial logs are done on the Windows side; no USB passthrough into WSL is required.

#### 3.3.5 Name the firmware after the project

By default the SDK names the final flash image `all_final_qspi_dl.bin`, which is easy to confuse when building several projects. To make it use the project name:

1. Open `tools/build_tools/build_process/bk_sdk/bk_sdk_project.py`;
2. Find the `do_qspi_dl_flash_package` call in `post_package()`;
3. Replace the fixed output name with `f"{self.project_name}.bin"`:

```python
# Before
do_qspi_dl_flash_package("all-app.bin", 0, 0, "all_final_qspi_dl.bin")

# After: name the final flash image after the project
final_firmware = f"{self.project_name}.bin"
do_qspi_dl_flash_package("all-app.bin", 0, 0, final_firmware)
```

Rebuild and the output becomes:

```text
demo/<project>/build/bk7258/<project>/package/<project>.bin
```

For example, `Servo_dog` outputs `Servo_dog.bin` and `Voice_Recording1` outputs `Voice_Recording1.bin`. To restore the old name temporarily, change `final_firmware` back to `"all_final_qspi_dl.bin"`.

## 4. Creating a new project

A project is created by **copying the official minimal project and trimming it**, not by writing a build system from scratch.

### 4.1 Copy the template

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp
mkdir -p demo/my_app
cp -a projects/app/* demo/my_app/
cd demo/my_app
```

### 4.2 Keep BK7258 only

The template also carries BK7257 configurations and CI entries. Remove them:

```bash
rm -rf ap/config/bk7257_ap
rm -rf cp/config/bk7257
rm -rf partitions/bk7257
rm -rf .ci app.rst build
```

### 4.3 Fix `SDK_DIR` in the Makefile

`demo/<project>/Makefile` must point `SDK_DIR` at the SDK root. Since the project sits in `demo/`, that is `../../`:

```makefile
SDK_DIR ?= $(abspath ../../)

PROJECT_MAKE_FILE := $(SDK_DIR)/tools/build_tools/build_files/project_main.mk
ifeq ($(wildcard $(PROJECT_MAKE_FILE)),)
    $(error "$(PROJECT_MAKE_FILE) not exist, please check sdk directory.")
endif
include $(PROJECT_MAKE_FILE)
```

### 4.4 Let the shared `components/` join the build

`demo/<project>/CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.5)

# Avoid git version lookup failures when the tree is not a git repo
set(PROJECT_VER "1.0.0")

include($ENV{ARMINO_TOOLS_PATH}/build_tools/cmake/project.cmake)

set(EXTRA_COMPONENTS_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components
)

project(app)
```

`components/` may start empty. Board drivers and business modules live there and are referenced by projects through `PRIV_REQUIRES`.
**Never copy SDK internal sources into a project directory.**

## 5. Project layout

```
demo/Ws2812_flash/
├── CMakeLists.txt          Top-level CMake, declares EXTRA_COMPONENTS_DIRS
├── Makefile                Build entry, defines SDK_DIR
├── pj_config.mk            Project-level build variables (empty by default)
├── 说明.md                 Feature, pinout and CLI documentation
├── ap/                     AP core (CM33) code
│   ├── CMakeLists.txt      Source list and dependency declaration
│   ├── ap_main.c           AP entry point
│   ├── *.c / *.h           Business sources
│   └── config/bk7258_ap/   AP configuration
│       ├── config                          Kconfig generated options (CONFIG_*)
│       ├── no_cli.config                   Slim config with CLI disabled
│       ├── lwipopts_custom.h               lwIP stack parameters
│       ├── mbedtls_custom_config_file.h    mbedTLS trimming
│       └── usr_gpio_cfg.h                  Pin mux and power-on levels
├── cp/                     CP core (coprocessor) code
│   ├── cp_main.c           CP entry point
│   └── config/bk7258/
│       ├── config, no_cli.config, usr_gpio_cfg.h   Same as AP side
│       ├── qspi_dl.csv          Download/partition description for the flash tool
│       └── sub.bin              CP sub-firmware, merged into the final image
├── partitions/bk7258/
│   ├── auto_partitions.csv     Partition table (bootloader / app / data)
│   └── ram_regions.csv         RAM region layout
└── build/                  Build output (not tracked)
```

### 5.1 Key files

| File | Purpose | When to edit |
| --- | --- | --- |
| `Makefile` | Forwards `make bk7258` to the SDK top-level build | Change `SDK_DIR` if the project moves |
| `CMakeLists.txt` | Declares extra component directories | Rarely |
| `ap/CMakeLists.txt` | **Source list** and dependencies (`PRIV_REQUIRES`) | Every time a `.c` is added or removed |
| `ap/ap_main.c` | AP application entry | Put initialisation here |
| `ap/config/bk7258_ap/config` | Kconfig options such as `CONFIG_XXX=y` | Enabling features, log level |
| `usr_gpio_cfg.h` | Pin mux table | Changing pins or power-on levels |
| `partitions/*.csv` | Flash partition and RAM layout | Resizing or adding partitions |
| `cp/config/bk7258/sub.bin` | CP sub-firmware | Provided by the SDK, usually untouched |

### 5.2 Viewing the layout

```bash
# Two levels, skipping build/
tree -L 2 -I build demo/Ws2812_flash

# Without tree
find demo/Ws2812_flash -maxdepth 2 -not -path '*/build*' | sort

# Sources actually compiled into a project
cat demo/Ws2812_flash/ap/CMakeLists.txt
```

### 5.3 Adding source files

1. Put the `.c` / `.h` files in `ap/` (or `components/<module>/`);
2. Add the file names to `srcs` in `ap/CMakeLists.txt`:

```cmake
set(incs .)
set(srcs ap_main.c ws2812.c uart.c)      # <- add file names here

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES cm33 driver bk7258_ap bsp_gpio bk_cli
)
```

3. Declare the SDK drivers you use in `PRIV_REQUIRES`, otherwise linking fails with undefined symbols.

## 6. Build

### 6.1 Command

```bash
cd ~/shizhanpai_bk7258/bk_avdk_smp/demo/Ws2812_flash
make bk7258 -j8
```

- `bk7258` is the **SOC target** (`TARGET := $(MAKECMDGOALS)`) and must be passed as the make goal;
- The project name is taken from the directory name (`PROJECT_NAME := $(notdir $(PROJECT_PATH))`);
- The first build configures CMake from scratch and takes longer; later builds are incremental.

Clean:

```bash
make clean          # equals rm -rf ./build
```

### 6.2 Output

```
demo/<project>/build/bk7258/<project>/package/
├── <project>.bin           Full image (recommended for flashing)
├── all-app.bin             Application image
├── app_pack.rbl            Package for OTA / upgrade
└── build_summary.txt       Memory usage and image information
```

### 6.3 Success criteria

No `error` in the terminal and `.bin` files present in the `package/` directory above.
If `config` or the partition tables were modified, run `make clean` first so stale cached configuration is not reused.

## 7. Flash

1. Connect the board over USB Type-C;
2. Open **BKFIL / Beken flash tool** and select
   `demo/<project>/build/bk7258/<project>/package/<project>.bin`;
3. Follow the tool to put the board into download mode and start flashing;
4. Reset the board after flashing completes.

### UART log

| Item | Value |
| --- | --- |
| Port | CP UART0 (the USB Type-C / CH340K port) |
| Format | 115200, 8N1 |
| Purpose | AP/CP logs and CLI commands |

A boot banner such as `READY: ...` confirms the firmware is running.

## 8. FAQ

| Symptom | Cause | Fix |
| --- | --- | --- |
| `project_main.mk not exist` | Wrong `SDK_DIR` in the Makefile | Set it to `$(abspath ../../)` |
| `please input soc target` | No SOC goal passed | Run `make bk7258`, not plain `make` |
| A new `.c` is not compiled | Missing from `srcs` in `ap/CMakeLists.txt` | Add the file name and rebuild |
| Undefined symbol at link time | Dependency not declared | Add the driver component to `PRIV_REQUIRES` |
| Changes to `config` have no effect | Stale build cache | `make clean` then rebuild |
| Flashed but no log | Wrong port, baud rate, or port busy | Use CP UART0 at 115200 and close other serial tools |
| Repository grows too large | `build/` not cleaned | `make clean`; `build/` is not tracked |

## 9. Notes

- `build/` output is **not** tracked; clone and build locally.
- The toolchain archive is **not** included (exceeds GitHub's 100 MB per-file limit).
- AP logs are printed through the CP UART by default; refer to each project's `说明.md` for port and baud rate.
