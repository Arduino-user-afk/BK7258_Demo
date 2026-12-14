# BK7258 示例工程集合

基于 **Beken Armino AVDK SMP** SDK 的 BK7258 示例工程集合，适配立创实战派 BK7258 开发板（AP + CP 双核）。
所有工程均为 GCC + CMake/Make 构建，编译产物可直接烧录。

## 分支说明

| 分支 | 内容 |
| --- | --- |
| `main` | 仅 demo 示例工程，仓库根目录直接是各工程目录 |
| `full-sdk` | **完整 SDK 环境 + demo 工程**，`demo/` 位于子目录，可直接编译 |

两个分支独立提交历史，互不影响。

## 目录结构（full-sdk）

```
ap/           AP 侧组件（外设驱动适配、系统服务等）
cp/           CP 侧组件
components/   自定义组件
              U8g2/      U8g2 图形库 C 核心
              bsp_gpio/  GPIO 板级支持
demo/         本仓库的示例工程（见下表）
projects/     官方示例工程
tools/        构建脚本与工具
```

## 示例工程

| 工程 | 说明 | 主要引脚 |
| --- | --- | --- |
| `hello` | 最小双核启动与串口日志示例，用于确认构建、启动、AP 入口正常 | — |
| `Button` | 轮询三个按键，通过 PWM 驱动 12 颗 WS2812B 显示对应纯色 | GPIO17/16/14，P18 |
| `EXTI` | 三个按键的 GPIO 外部中断（内部上拉、下降沿触发） | GPIO17/16/14 |
| `Timer` | 硬件定时器每 500ms 翻转状态，控制 WS2812 绿色亮/灭 | P18 |
| `uart1_test` | AP UART1 发送与硬件环回测试，CP UART0 查看日志 | UART1: GPIO0/1 |
| `wifi` | 2.4GHz Wi-Fi AT 测试 | — |
| `ws2812_flash` | 12 颗 WS2812 灯带驱动，串口命令控制灯效 | P18 / PWM0 |
| `I2C_0.96_OLED` | 0.96 寸 I2C OLED 显示（移植 STM32 显示库） | I2C1: SCL=P0, SDA=P1 |
| `U8g2_menu` | U8g2 驱动 128×64 SSD1306，多级菜单 + 按键操作 | I2C1，GPIO17/16 |

每个工程的实现细节、串口命令和注意事项见 `demo/<工程名>/说明.md`。

## 编译

**环境要求**

- `arm-none-eabi-gcc` 10.3 系列（如 `gcc-arm-none-eabi-10.3-2021.10`）
- Python 3（构建脚本依赖）
- `make`

工具链需自行安装并把 `bin` 目录加入 `PATH`（该压缩包超过 GitHub 单文件 100MB 上限，未纳入仓库）。

**编译步骤**

```bash
cd demo/ws2812_flash
make bk7258 SOC=ap_cp -j8
```

**编译产物**

```
demo/<工程名>/build/bk7258/<工程名>/package/all_final_qspi_dl.bin
```

将 `all_final_qspi_dl.bin` 通过 Beken 烧录工具写入开发板即可。

> 使用 `full-sdk` 分支时，`SDK_DIR` 由 `demo/<工程>/Makefile` 自动指向仓库根目录，直接在上述目录执行 `make` 即可。

## 说明

- 仓库**不包含** `build/` 编译产物，克隆后需自行编译。
- 仓库**不包含**工具链压缩包（超过 GitHub 单文件 100MB 限制）。
- AP 侧日志默认通过 CP 串口（USB Type-C / CH340K）输出，具体端口与波特率以各工程 `说明.md` 为准。
