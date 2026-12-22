/*
 * TF 卡 SPI 模式驱动与文件读写示例
 *
 * 数据通路：
 *   TF 卡(SPI 模式) -> SPI1 主机驱动 -> FatFs -> VFS -> open/read/write
 *
 * 引脚连接（见工程根目录接线图）：
 *   TF1 pin5  CLK        -> GPIO2  (SPI1_SCK)
 *   TF1 pin2  CD/DAT3    -> GPIO3  (SPI1_CSN，驱动中作为软件片选 CS)
 *   TF1 pin3  CMD        -> GPIO4  (SPI1_MOSI)
 *   TF1 pin7  DATA0      -> GPIO5  (SPI1_MISO)
 *   TF1 pin9  CD#        -> GPIO15 (卡检测，R17 10K 上拉到 3V3，插卡为低电平)
 *   TF1 pin4  VDD        -> 3V3
 *   TF1 pin6/10~13 GND   -> GND
 *   TF1 pin1/8 DAT2/DAT1 悬空
 *
 * 说明：
 *   1. SPI 模式只需要 CLK、CS、MOSI、MISO 四根信号线，DAT1/DAT2 不接。
 *   2. CS 使用 GPIO3 普通 GPIO 输出，由软件在整条命令/数据期间保持低电平，
 *      比硬件自动片选更适合 SD 卡 SPI 协议。
 *   3. GPIO2/3/4/5 的 SPI1 复用和 GPIO15 的上拉输入在 usr_gpio_cfg.h 中配置。
 *   4. 本文件同时提供低层块设备接口给 FatFs 使用，以及高层 VFS 文件操作示例。
 */

#include <components/system.h>
#include <os/os.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <driver/spi.h>
#include <driver/gpio.h>
#include "gpio_driver.h"

#include "bk_posix.h"
#include "sd_card_spi.h"

// 日志标签，串口输出会显示为 SDCard_SPI:，用于和 SDK 其他模块区分
#define TAG "SDCard_SPI"

/*
 * SPI1 引脚定义，必须与 TF1 卡座原理图一致。
 * BK7258 的 SPI1 复用功能固定在 GPIO2~GPIO5，不能像软件 SPI 那样任意改脚，
 * 所以这里按实际硬件连线直接固定：
 *   P2/GPIO2  -> TF1 pin5 CLK，SCK 上升沿采样
 *   P3/GPIO3  -> TF1 pin2 CD/DAT3，驱动中改为普通 GPIO 软件片选，低电平选中
 *   P4/GPIO4  -> TF1 pin3 CMD，主机输出 MOSI
 *   P5/GPIO5  -> TF1 pin7 DATA0，主机输入 MISO
 *   P15/GPIO15 -> TF1 pin9 CD#，外部 R17 10K 上拉到 3V3，插卡拉低
 */
#define SD_SPI              SPI_ID_1    // 使用 SPI1 外设，对应 GPIO2~GPIO5 复用组
#define PIN_CLK             GPIO_2     // SPI1_SCK 输出，连接 TF1 pin5 CLK
#define PIN_CS              GPIO_3     // 软件片选输出，低电平选中 TF 卡
#define PIN_MOSI            GPIO_4     // SPI1_MOSI 主机输出，连接 TF1 pin3 CMD
#define PIN_MISO            GPIO_5     // SPI1_MISO 主机输入，连接 TF1 pin7 DATA0
#define PIN_CD              GPIO_15    // 卡检测输入，插卡时 CD# 被拉低

/*
 * SPI 时序、块大小和轮询超时参数。
 * SD 规范要求上电识别阶段时钟不超过 400kHz，否则卡可能无法进入 SPI 模式；
 * 识别完成后切到 10MHz，在读写速度和飞线/PCB 信号完整性之间取平衡。
 * 超时参数单位均为“轮询字节数”，每轮发送 1 字节 0xFF：
 *   CMD_TIMEOUT   2000：正常 R1 响应在 1~8 字节内返回，留余量兼容上电抖动，
 *                      同时保证无卡时不会长时间阻塞；
 *   TOKEN_TIMEOUT 20000：读块前等待 0xFE 数据令牌，按 10MHz 粗估约 16ms；
 *   BUSY_TIMEOUT  100000：写块后卡拉低 MISO 表示内部编程忙，按 10MHz 粗估约 80ms；
 *   INIT_RETRY    1000：ACMD41 轮询次数，配合每次 2ms 延时至多等待约 2s。
 */
#define INIT_HZ             400000U      // 初始化阶段 400kHz，满足 SD 规范上电时钟上限
// 10MHz 在飞线环境下曾出现 CMD17 响应异常，取 6MHz 兼顾稳定性与读取吞吐，
// 配合 read_block 批量轮询后，SD 读取速度远高于音频实时码率
#define RUN_HZ              6000000U
#define BLK_SIZE            512U         // SD SPI 模式固定 512 字节块，对应 FAT 扇区
#define CMD_TIMEOUT         2000U        // 等待 R1 响应，单位：轮询字节数
#define TOKEN_TIMEOUT       100000U      // 等待 0xFE 数据令牌，4MHz 下约 200ms，单位：轮询字节数
#define BUSY_TIMEOUT        100000U      // 等待写操作 busy 结束，单位：轮询字节数
#define INIT_RETRY          1000U        // ACMD41 轮询次数，配合 2ms 间隔约 2s

/*
 * SD 卡 SPI 命令号。
 * 命令帧第一个字节为 0x40 | 命令号，后跟 32 位参数和 CRC7；
 * 这里只定义本驱动实际用到的命令，数字对应 SD 官方规范的命令索引。
 */
#define CMD0                0   // 复位进入空闲状态并切换到 SPI 模式，上电后首先发送
#define CMD8                8   // 检查 SD v2 卡的电压范围，参数 0x1AA，失败则按 v1 卡处理
#define CMD9                9   // 读取 16 字节 CSD 寄存器，用于计算卡容量
#define CMD17               17  // 读取单个 512 字节块，随后等待 0xFE 数据令牌
#define CMD24               24  // 写入单个 512 字节块，发送 0xFE 起始令牌并等待响应
#define CMD55               55  // 声明下一条命令是 ACMD，发送 ACMD41 前必须先发
#define ACMD41              41  // 循环查询卡初始化状态，参数 bit30 表示支持 SDHC/SDXC
#define CMD58               58  // 读取 OCR 寄存器，bit30 判断卡是否使用块地址

// VFS 挂载点：VFS_SD_0_PATITION_0 展开后为 "/sd0"
#define MOUNT_PATH          VFS_SD_0_PATITION_0
// 正式演示文件，放在卡根目录，测试结束后保留
#define DEMO_PATH           PATH_SD_FILE("bk7258_spi_demo.txt")
// 临时文件，只用于演示删除接口，测试完成后会被删除
#define TMP_PATH            PATH_SD_FILE("bk7258_spi_delete_test.txt")
// 演示程序读写缓冲区大小，单位字节，需容纳两段测试文本及结束符
#define BUF_SIZE            256

static bool s_ready;            // 卡初始化完成标志，未就绪时禁止块读写
static bool s_sdhc;             // true：SDHC/SDXC 用扇区号寻址；false：SDSC 用字节地址
static uint32_t s_sectors;      // 卡总容量，单位：512 字节扇区

/*
 * 块读写复用缓冲区，放在静态区避免在任务栈上分配大数组造成栈溢出。
 * 长度比一个扇区多 2 字节：读块时用来接收 CRC，写块时用来填充伪 CRC。
 */
static uint8_t s_tx[BLK_SIZE + 2];
static uint8_t s_rx[BLK_SIZE + 2];

/* ==================== 低层 SPI 和 SD 卡协议 ==================== */

/*
 * 初始化软件片选引脚 GPIO3。
 * 必须先解除 SPI1 默认的 CSN 复用，再改成普通推挽输出并拉高，
 * 让卡在上电和空闲时保持未选中状态；之后由 cs_low()/cs_high() 控制。
 */
static void cs_init(void)
{
    // 片选使用普通 GPIO 输出，禁止第二功能；上拉确保初始化瞬间不误选中
    const gpio_config_t cfg = {
        .io_mode = GPIO_OUTPUT_ENABLE,
        .pull_mode = GPIO_PULL_UP_EN,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };

    // bk_spi_init() 会把 GPIO3 复用为 SPI1_CSN，这里改回普通 GPIO，
    // 这样命令、等待响应和读写数据期间可以一直保持 CS 为低电平。
    gpio_dev_unmap(PIN_CS);
    bk_gpio_set_config(PIN_CS, &cfg);
    // 先写高电平再使能输出，避免引脚切换成输出时出现低电平毛刺
    bk_gpio_set_output_high(PIN_CS);
    bk_gpio_enable_output(PIN_CS);
}

// 片选有效：拉低 GPIO3，通知 TF 卡开始接收命令
static inline void cs_low(void)
{
    bk_gpio_set_output_low(PIN_CS);
}

// 片选无效：拉高 GPIO3，释放 SPI 总线，允许卡忽略后续时钟
static inline void cs_high(void)
{
    bk_gpio_set_output_high(PIN_CS);
}

/*
 * SPI 全双工传输 len 个字节。
 * SD 卡协议要求主机在接收数据时持续发送 0xFF 产生时钟，
 * 所以 tx 和 rx 长度相同；这里用 DMA duplex 方式减少 CPU 搬运开销。
 * 每次传输前初始化 DMA，结束后立即释放，支持不同长度的命令帧和扇区数据。
 */
static bk_err_t spi_xfer(const uint8_t *tx, uint8_t *rx, uint32_t len)
{
    bk_err_t ret;   // 保存 SPI 驱动返回码

    // 长度为 0 时不需要启动 DMA，直接视为成功
    if (len == 0) {
        return BK_OK;
    }

    ret = bk_spi_dma_duplex_init(SD_SPI);
    if (ret != BK_OK) {
        return ret;
    }

    ret = bk_spi_dma_duplex_xfer(SD_SPI, tx, len, rx, len);
    // 无论传输成功与否都要释放 DMA 通道，避免影响下一次块读写
    bk_spi_dma_duplex_deinit(SD_SPI);

    return ret;
}

/*
 * 交换一个字节：发送 tx，同时返回从 MISO 收到的字节。
 * 发送 0xFF 时 MOSI 保持高电平，不会打断卡的状态，用于产生时钟和读取数据；
 * 若底层 DMA 传输失败，返回 0xFF 等效于总线空闲，上层轮询最终会按超时处理。
 */
static uint8_t spi_byte(uint8_t tx)
{
    uint8_t rx = 0xFF;   // 默认按总线空闲高电平返回

    if (spi_xfer(&tx, &rx, 1) != BK_OK) {
        return 0xFF;
    }
    return rx;
}

/*
 * 计算 SD 命令帧前 5 字节的 CRC7 校验值。
 * SD 规范规定命令使用生成多项式 x^7 + x^3 + 1（0x09），
 * 返回值为 7 位 CRC 左移 1 位后拼上结束位 1；CMD0/CMD8 在 SPI 模式下
 * 也会检查 CRC，因此统一计算可保证命令帧格式正确。
 */
static uint8_t crc7(const uint8_t *data, uint32_t len)
{
    uint8_t crc = 0;   // 7 位 CRC 累加器，保存在 bit0~bit6

    for (uint32_t i = 0; i < len; i++) {
        // 从最高位开始逐位处理，符合 SD 命令帧 MSB first 的发送顺序
        for (int8_t bit = 7; bit >= 0; bit--) {
            uint8_t db = (data[i] >> bit) & 0x01U;      // 当前输入位
            uint8_t msb = (crc >> 6) & 0x01U;           // CRC 当前最高位

            // 左移一位相当于除以生成多项式，最高位与输入位异或结果为 1 时再异或 0x09
            crc = (uint8_t)((crc << 1) & 0x7FU);
            if (db != msb) {
                crc ^= 0x09U;
            }
        }
    }

    // 左移 1 位空出最低位，并填入固定结束位 1
    return (uint8_t)((crc << 1) | 0x01U);
}

/*
 * 通过 SPI 发送一帧 6 字节 SD 命令。
 * 帧格式：第 1 字节为 0x40 | 命令号（最高两位固定 01 表示主机命令），
 * 接着是 32 位大端参数，最后 1 字节为 CRC7；调用前必须已拉低 CS。
 */
static void send_frame(uint8_t cmd, uint32_t arg)
{
    uint8_t frame[6];   // 要发送的命令帧：1 字节命令 + 4 字节参数 + 1 字节 CRC
    uint8_t dummy[6];   // 全双工接收占位，发送命令期间 MISO 数据无意义

    // 命令字节：0x40 是 SD 命令起始标志，命令号只占低 6 位
    frame[0] = (uint8_t)(0x40U | (cmd & 0x3FU));
    // 32 位参数按大端顺序发送，SD 卡先接收高位字节
    frame[1] = (uint8_t)(arg >> 24);
    frame[2] = (uint8_t)(arg >> 16);
    frame[3] = (uint8_t)(arg >> 8);
    frame[4] = (uint8_t)arg;
    frame[5] = crc7(frame, 5);

    // 发送 6 字节命令的同时产生 48 个时钟，接收缓冲区内容直接丢弃
    (void)spi_xfer(frame, dummy, sizeof(frame));
}

/*
 * 结束一条命令或数据事务。
 * 拉高 CS 释放 TF 卡，再额外发送 0xFF 产生 8 个时钟，
 * 让卡把 MISO 释放为高阻并完成内部状态机收尾。
 */
static void cmd_end(void)
{
    cs_high();
    // 拉高 CS 后补 16 个时钟，让卡可靠释放 MISO 并收尾当前事务
    (void)spi_byte(0xFF);
    (void)spi_byte(0xFF);
}

/*
 * 发送一条 SD 命令并等待 R1 响应。
 * 成功返回 0 时 CS 仍保持低电平，由调用者继续读取 R7/OCR/数据，
 * 最后必须由调用者执行 cmd_end()；超时返回 -1 且函数内部已释放 CS。
 */
static int send_cmd(uint8_t cmd, uint32_t arg, uint8_t *r1)
{
    uint8_t resp;   // 轮询 MISO 收到的字节

    cs_low();
    send_frame(cmd, arg);

    // SD 卡响应前可能返回若干 0xFF 空字节，R1 的最高位固定为 0，据此识别有效响应
    for (uint32_t i = 0; i < CMD_TIMEOUT; i++) {
        resp = spi_byte(0xFF);
        if ((resp & 0x80U) == 0) {
            *r1 = resp;
            return 0;
        }
    }

    // 超时也要释放 CS，避免卡一直处于选中状态
    cmd_end();
    return -1;
}

/*
 * 等待 TF 卡返回指定的数据令牌，例如读 CSD/数据块前的 0xFE。
 * timeout 为最大轮询字节数；等待期间持续发送 0xFF 提供 SPI 时钟。
 * 收到令牌返回 0，超时返回 -1；不改变 CS 状态，由调用者负责 cmd_end()。
 */
static int wait_token(uint8_t token, uint32_t timeout)
{
    // 每轮发送一个 0xFF 并检查 MISO，超过 timeout 次仍未收到令牌则失败
    for (uint32_t i = 0; i < timeout; i++) {
        uint8_t resp = spi_byte(0xFF);   // 当前从卡读到的字节

        if (resp == token) {
            return 0;
        }
    }
    return -1;
}

/*
 * 解析 16 字节 CSD 寄存器，返回卡容量。
 * CSD v2.0 用于 SDHC/SDXC，c_size 单位为 512KB；
 * CSD v1.0 用于 SDSC，需要结合 read_bl_len 和 c_size_mult 换算成字节数。
 * 返回值单位统一为 512 字节扇区，供上层按扇区寻址使用。
 */
static uint32_t parse_csd(const uint8_t *csd)
{
    uint8_t ver = csd[0] >> 6;   // CSD_STRUCTURE：1 表示 v2.0，0 表示 v1.0
    uint32_t c_size;             // 卡容量字段，含义随 CSD 版本变化
    uint32_t sectors;            // 换算后的总扇区数，单位 512 字节

    if (ver == 1) {
        // CSD v2.0：SDHC/SDXC，容量单位 512KB，(c_size + 1) * 1024 个 512B 扇区
        c_size = ((uint32_t)(csd[7] & 0x3FU) << 16) |
                 ((uint32_t)csd[8] << 8) |
                 (uint32_t)csd[9];
        sectors = (c_size + 1U) * 1024U;
    } else {
        // CSD v1.0：SDSC，按 (c_size + 1) * 2^(mult + 2) * 2^bl_len 计算字节容量
        uint8_t bl_len = csd[5] & 0x0FU;   // READ_BL_LEN，读取块长度以 2 为底的指数
        uint8_t mult = (uint8_t)(((csd[9] & 0x03U) << 1) |
                                        ((csd[10] & 0x80U) >> 7));  // C_SIZE_MULT
        uint64_t cnt;    // 容量块数，可能超过 32 位，使用 64 位避免溢出
        uint64_t bytes;  // 总字节数，除以 512 后得到扇区数

        c_size = ((uint32_t)(csd[6] & 0x03U) << 10) |
                 ((uint32_t)csd[7] << 2) |
                 ((uint32_t)(csd[8] & 0xC0U) >> 6);
        cnt = ((uint64_t)(c_size + 1U)) << (mult + 2U);
        bytes = cnt * (1ULL << bl_len);
        sectors = (uint32_t)(bytes / BLK_SIZE);
    }

    return sectors;
}

/*
 * 初始化 SPI1 主机和软件片选，并给 TF 卡上电时钟。
 * 使用 SPI 模式 0（CPOL=0, CPHA=0）、8 位 MSB first、DMA 传输；
 * 初始化阶段时钟固定为 400kHz，识别完成后由 sd_init() 切到 RUN_HZ。
 */
static bk_err_t hw_init(void)
{
    bk_err_t ret;               // 驱动接口返回码
    spi_config_t cfg = {0};     // 先清零，未显式配置的字段保持默认安全值

    ret = bk_spi_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "bk_spi_driver_init failed: %d\r\n", ret);
        return ret;
    }

    cfg.role = SPI_ROLE_MASTER;                 // BK7258 作为 SPI 主机驱动 TF 卡
    cfg.bit_width = SPI_BIT_WIDTH_8BITS;        // SD SPI 模式按字节传输
    cfg.polarity = SPI_POLARITY_LOW;            // 空闲时 SCK 为低电平
    cfg.phase = SPI_PHASE_1ST_EDGE;             // 第 1 个边沿（上升沿）采样，即 SPI Mode 0
    cfg.wire_mode = SPI_4WIRE_MODE;             // 使用 SCK/MOSI/MISO/CS 四线
    cfg.baud_rate = INIT_HZ;                    // 上电识别阶段限制在 400kHz
    cfg.bit_order = SPI_MSB_FIRST;              // SD 命令和寄存器均高位先发
    cfg.dma_mode = SPI_DMA_MODE_ENABLE;         // 块数据量大，使用 DMA 减少 CPU 占用
    cfg.spi_tx_dma_width = DMA_DATA_WIDTH_8BITS;    // 发送 DMA 按 8 位宽度搬运
    cfg.spi_rx_dma_width = DMA_DATA_WIDTH_8BITS;    // 接收 DMA 按 8 位宽度搬运

    ret = bk_spi_init(SD_SPI, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "bk_spi_init failed: %d\r\n", ret);
        bk_spi_driver_deinit();
        return ret;
    }

    // bk_spi_init() 会把 GPIO3 映射到 SPI1_CSN，这里改回软件 GPIO 片选
    cs_init();

    // 上电阶段：CS 保持高，至少输出 74 个时钟（这里发 10 个 0xFF 字节）
    cs_high();
    for (uint32_t i = 0; i < 10; i++) {
        (void)spi_byte(0xFF);
    }

    return BK_OK;
}

/*
 * 释放 SPI1 硬件资源。
 * 释放前先拉高 CS 并补 8 个时钟，让 TF 卡退出当前事务，
 * 初始化失败或 sd_deinit() 时都会调用，保证下次重新初始化前总线干净。
 */
static void hw_deinit(void)
{
    cs_high();
    (void)spi_byte(0xFF);
    (void)bk_spi_deinit(SD_SPI);
    (void)bk_spi_driver_deinit();
}

/*
 * 读取 CD# 卡检测引脚的当前电平。
 * 原理图中 GPIO15 通过 R17 10K 上拉到 3.3V，TF1 pin9 CD# 在插卡后对地导通，
 * 所以低电平表示卡在位；没有卡检测脚或极性相反时可把 SD_CD_EN 置 0。
 */
bool sd_inserted(void)
{
    // CD# 通过 R17 10K 上拉到 3.3V，插卡时与 GND 导通，所以低电平表示插卡
    return bk_gpio_get_input(PIN_CD) == 0;
}

/*
 * 初始化 TF 卡并进入 SPI 模式，同时读取卡容量。
 * 流程：CMD0 复位进入 SPI 模式 -> CMD8 判断 SD v2.0 -> ACMD41 等待卡退出忙
 *       -> CMD58 读取 OCR 判断地址模式 -> CMD9 读取 CSD 计算容量 -> 切换到高速时钟。
 * 任一步超时或响应错误都会走 fail 分支释放 SPI 并清空状态；
 * 返回 BK_OK 表示初始化成功，BK_FAIL 表示失败，其他返回值为底层驱动错误码。
 */
bk_err_t sd_init(void)
{
    bk_err_t ret;           // 底层驱动或 SPI 配置接口返回码
    uint8_t r1;             // 命令的 R1 响应字节，bit7 为 0 表示有效
    uint8_t r7[4];          // CMD8 的 R7 响应：4 字节，其中后两字节回显 0x01AA
    uint8_t ocr[4];         // CMD58 读到的 OCR 寄存器，按大端字节存入
    uint8_t csd[16];        // CMD9 读到的 16 字节 CSD 寄存器
    uint32_t arg;           // ACMD41 的 32 位参数，bit30 为 HCS 位
    bool v2 = false;        // true：卡支持 SD v2.0 及块地址模式判断
    bool ready = false;     // true：ACMD41 轮询期间卡已退出 init 忙状态

    // 已经初始化成功时直接返回，允许 FatFs 多次调用 disk_initialize()
    if (s_ready) {
        return BK_OK;
    }

    // GPIO15 卡检测和后续 SPI 引脚初始化都依赖 GPIO 驱动，先确保它已初始化
    ret = bk_gpio_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "bk_gpio_driver_init failed: %d\r\n", ret);
        return ret;
    }

#if SD_CD_EN
    // 未插卡时直接返回失败，避免后续 SPI 命令空等超时
    if (!sd_inserted()) {
        BK_LOGW(TAG, "NO SDcard! GPIO15 CD is high\r\n");
        return BK_FAIL;
    }
    BK_LOGI(TAG, "SDcard detected on GPIO15 (CD low)\r\n");
#endif

    // 配置 SPI1、软件片选并输出上电时钟；失败时 hw_init 已回收已申请资源
    ret = hw_init();
    if (ret != BK_OK) {
        return ret;
    }

    // CMD0：复位进入 SPI 模式；发完后必须拉高 CS 结束命令
    if (send_cmd(CMD0, 0, &r1) != 0) {
        BK_LOGE(TAG, "CMD0 timeout, check SPI wiring and card power\r\n");
        goto fail;
    }
    // 0x01 表示卡已进入 idle 状态且处于 SPI 模式，其他值说明状态异常
    if (r1 != 0x01) {
        BK_LOGE(TAG, "CMD0 response error: 0x%02x\r\n", r1);
        cmd_end();
        goto fail;
    }
    cmd_end();

    // CMD8：判断卡是否支持 SD v2.0，参数 0x1AA 表示要求的电压范围 2.7~3.6V
    if (send_cmd(CMD8, 0x000001AAU, &r1) != 0) {
        BK_LOGE(TAG, "CMD8 timeout\r\n");
        goto fail;
    }
    if (r1 == 0x01) {
        // SD v2.0 卡返回 R7：先读 4 字节，再检查电压回显和校验图形
        for (uint32_t i = 0; i < 4; i++) {
            r7[i] = spi_byte(0xFF);
        }
        cmd_end();
        v2 = true;
        // R7 后两字节应原样回显发送参数 0x01AA，否则电压不匹配或通信异常
        if (r7[2] != 0x01 || r7[3] != 0xAA) {
            BK_LOGE(TAG, "CMD8 check pattern error: 0x%02x 0x%02x\r\n", r7[2], r7[3]);
            goto fail;
        }
    } else if (r1 == 0x05) {
        // SD v1.x 卡不支持 CMD8，返回 0x05（非法命令），继续按 SDSC 处理
        cmd_end();
        v2 = false;
    } else {
        BK_LOGE(TAG, "CMD8 response error: 0x%02x\r\n", r1);
        cmd_end();
        goto fail;
    }

    // ACMD41：循环查询初始化状态。SD v2 卡在参数 bit30 置 1 声明支持 SDHC/SDXC
    arg = v2 ? 0x40000000U : 0U;
    for (uint32_t i = 0; i < INIT_RETRY; i++) {
        // ACMD41 必须先发 CMD55 声明下一条是应用命令，且每次都要重新发送
        if (send_cmd(CMD55, 0, &r1) != 0) {
            BK_LOGE(TAG, "CMD55 timeout\r\n");
            goto fail;
        }
        // CMD55 正常只允许返回 0x00 或 0x01，其他位表示错误
        if (r1 & ~0x01U) {
            BK_LOGE(TAG, "CMD55 response error: 0x%02x\r\n", r1);
            cmd_end();
            goto fail;
        }
        cmd_end();

        if (send_cmd(ACMD41, arg, &r1) != 0) {
            BK_LOGE(TAG, "ACMD41 timeout\r\n");
            goto fail;
        }
        // R1=0x00 表示卡已完成内部初始化，可以继续读 OCR 和 CSD
        if (r1 == 0x00) {
            ready = true;
            cmd_end();
            break;
        }
        // R1=0x01 表示仍在忙，继续重试；其他值属于异常响应
        if (r1 != 0x01) {
            BK_LOGE(TAG, "ACMD41 response error: 0x%02x\r\n", r1);
            cmd_end();
            goto fail;
        }
        cmd_end();
        // 给卡留出内部初始化时间，避免连续轮询占满 SPI 总线
        rtos_delay_milliseconds(2);
    }
    if (!ready) {
        BK_LOGE(TAG, "ACMD41 timeout, card init failed\r\n");
        goto fail;
    }

    // CMD58：读取 OCR 寄存器，判断卡容量类型（SDSC/SDHC/SDXC）
    if (send_cmd(CMD58, 0, &r1) != 0) {
        BK_LOGE(TAG, "CMD58 timeout\r\n");
        goto fail;
    }
    if (r1 != 0x00) {
        BK_LOGE(TAG, "CMD58 response error: 0x%02x\r\n", r1);
        cmd_end();
        goto fail;
    }
    // OCR 为 32 位大端数据，先收到的 ocr[0] 是最高字节
    for (uint32_t i = 0; i < 4; i++) {
        ocr[i] = spi_byte(0xFF);
    }
    cmd_end();

    // OCR bit7 为电源就绪位，为 0 说明卡未完成上电，不能继续操作
    if ((ocr[0] & 0x80U) == 0) {
        BK_LOGE(TAG, "SDcard power up not ready, OCR=0x%02x%02x%02x%02x\r\n",
                ocr[0], ocr[1], ocr[2], ocr[3]);
        goto fail;
    }
    // 只有 SD v2 卡且 OCR bit6（CCS）=1 才是 SDHC/SDXC，使用扇区地址寻址
    s_sdhc = (v2 && (ocr[0] & 0x40U)) ? true : false;

    // CMD9：读取 16 字节 CSD 寄存器，用于计算卡总容量
    if (send_cmd(CMD9, 0, &r1) != 0) {
        BK_LOGE(TAG, "CMD9 timeout\r\n");
        goto fail;
    }
    if (r1 != 0x00) {
        BK_LOGE(TAG, "CMD9 response error: 0x%02x\r\n", r1);
        cmd_end();
        goto fail;
    }
    // CSD 数据前卡会先返回 0xFE 起始令牌
    if (wait_token(0xFE, TOKEN_TIMEOUT) != 0) {
        BK_LOGE(TAG, "CSD data token timeout\r\n");
        cmd_end();
        goto fail;
    }
    // 逐字节读 16 字节 CSD，随后还有 2 字节 CRC；SPI 模式不校验数据 CRC
    for (uint32_t i = 0; i < 16; i++) {
        csd[i] = spi_byte(0xFF);
    }
    (void)spi_byte(0xFF);  // CRC 高字节，忽略
    (void)spi_byte(0xFF);  // CRC 低字节，忽略
    cmd_end();

    // 根据 CSD 版本计算总扇区数，容量为 0 说明解析异常
    s_sectors = parse_csd(csd);
    if (s_sectors == 0) {
        BK_LOGE(TAG, "parse CSD failed, capacity is 0\r\n");
        goto fail;
    }

    // 识别完成后切换到高速时钟读写数据；若切换失败则回退到 fail 释放资源
    ret = bk_spi_set_baud_rate(SD_SPI, RUN_HZ);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "set SPI fast baud rate failed: %d\r\n", ret);
        goto fail;
    }

    s_ready = true;
    // s_sectors 单位为 512B 扇区，除以 2048 得到以 MB 为单位的容量
    BK_LOGI(TAG, "SDcard init success, type=%s, sectors=%u, capacity=%uMB\r\n",
            s_sdhc ? "SDHC/SDXC" : "SDSC",
            (unsigned int)s_sectors,
            (unsigned int)((s_sectors / 2048U)));

    return BK_OK;

fail:
    // 任意一步失败都统一释放 SPI、拉高片选并清空状态，允许上层稍后重试
    hw_deinit();
    s_ready = false;
    s_sdhc = false;
    s_sectors = 0;
    return BK_FAIL;
}

/*
 * 释放 TF 卡驱动资源。
 * 先拉高片选并发送一个空闲字节，让卡退出当前事务，
 * 再关闭 SPI1 和 SPI 驱动并清空软件状态；重复调用直接返回 BK_OK。
 */
bk_err_t sd_deinit(void)
{
    if (!s_ready) {
        return BK_OK;
    }

    // 释放前保证 CS 为高，并补 8 个时钟让卡释放 MISO
    cs_high();
    (void)spi_byte(0xFF);
    (void)bk_spi_deinit(SD_SPI);
    (void)bk_spi_driver_deinit();

    // 清空状态，确保下次 sd_init() 会重新走完整初始化流程
    s_ready = false;
    s_sdhc = false;
    s_sectors = 0;
    return BK_OK;
}

/*
 * 读取单个 512 字节扇区到 buf。
 * 流程：按卡类型换算地址 -> 发送 CMD17 -> 用 512 字节大块 0xFF 轮询 R1/0xFE 并带出数据前缀
 *       -> 剩余数据用一次 DMA 收完 -> 结束命令。
 * sector 为扇区号；返回 BK_OK 成功，其他值为错误码。
 * 注意：轮询每次收发 512 字节，减少 DMA 初始化次数；
 *       卡内部读访问期间需要持续给时钟，若按小字节批轮询，DMA 固定开销会成倍拉长等待时间，
 *       导致每块读取变慢、低于音频实时码率，进而出现 I2S 欠载 2 秒停顿。
 */
static bk_err_t read_block(uint8_t *buf, uint32_t sector)
{
    uint8_t r1;                 // CMD17 的 R1 响应
    uint32_t arg;               // 命令地址参数：SDSC 为字节地址，SDHC/SDXC 为扇区号
    uint32_t poll;              // 已轮询字节数，单位：字节
    uint32_t have;              // 令牌后已收到的数据字节数，含 CRC，最多 514
    uint32_t k;                 // 当前轮询缓冲区内的字节下标
    uint32_t rem;               // 剩余需要 DMA 接收的字节数
    uint32_t copy;              // 从 s_rx 拷贝到 buf 的字节数
    bk_err_t ret = BK_FAIL;     // SPI DMA 传输返回码
    bool got_r1;                // 是否已收到有效 R1
    bool got_token;             // 是否已收到 0xFE 数据令牌
    bool r1_err;                // R1 非 0 说明卡返回错误，需要重试
    int attempt;                // 单块读重试计数

    // SDSC 使用字节地址，SDHC/SDXC 使用块地址
    arg = s_sdhc ? sector : (sector * BLK_SIZE);

    // 飞线或卡内部状态抖动时偶发响应异常，整块重试，最多 3 次
    for (attempt = 0; attempt < 3; attempt++) {
        got_r1 = false;
        got_token = false;
        r1_err = false;
        r1 = 0;
        have = 0;
        ret = BK_FAIL;

        cs_low();
        send_frame(CMD17, arg);

        // 复用 s_tx/s_rx 做大块轮询，避免在任务栈上放数组，也减少 DMA 次数
        memset(s_tx, 0xFF, BLK_SIZE);
        for (poll = 0; poll < CMD_TIMEOUT + TOKEN_TIMEOUT; poll += BLK_SIZE) {
            ret = spi_xfer(s_tx, s_rx, BLK_SIZE);
            if (ret != BK_OK)
                break;

            for (k = 0; k < BLK_SIZE; k++) {
                uint8_t b = s_rx[k];

                if (!got_r1) {
                    // R1 最高位为 0 才算有效响应
                    if ((b & 0x80U) != 0)
                        continue;
                    if (b != 0x00) {
                        r1 = b;
                        r1_err = true;
                        break;
                    }
                    got_r1 = true;
                } else if (!got_token) {
                    if (b == 0xFE)
                        got_token = true;
                } else {
                    // 令牌之后同一批次里的字节是数据前缀，先存入 buf 减少一次搬运
                    if (have < BLK_SIZE)
                        buf[have] = b;
                    have++;
                    if (have >= BLK_SIZE + 2)
                        break;
                }
            }

            // 收到令牌后立刻停止轮询，批次里已带出的数据前缀保留在 buf，
            // 其余数据用一次 DMA 收完
            if (r1_err || got_token)
                break;
        }

        if (r1_err) {
            BK_LOGW(TAG, "CMD17 response error: 0x%02x, sector=%u, try=%d\r\n",
                    r1, (unsigned int)sector, attempt + 1);
            cmd_end();
            ret = BK_FAIL;
        } else if (!got_r1 || !got_token) {
            BK_LOGE(TAG, "CMD17 timeout/token timeout, sector=%u, try=%d\r\n",
                    (unsigned int)sector, attempt + 1);
            cmd_end();
            ret = BK_FAIL;
        } else {
            // 轮询批次里可能带了部分数据，剩余部分一次 DMA 收完
            rem = BLK_SIZE + 2 - have;
            if (rem > 0) {
                memset(s_tx, 0xFF, rem);
                ret = spi_xfer(s_tx, s_rx, rem);
            } else {
                ret = BK_OK;
            }
            cmd_end();

            if (ret == BK_OK) {
                // 只拷贝有效数据，末尾 2 字节 CRC 不参与上层文件数据
                copy = (have < BLK_SIZE) ? (BLK_SIZE - have) : 0;
                if (copy > rem)
                    copy = rem;
                if (copy > 0)
                    memcpy(buf + have, s_rx, copy);
                return BK_OK;
            }
            BK_LOGE(TAG, "SPI read data failed: %d, sector=%u, try=%d\r\n",
                    ret, (unsigned int)sector, attempt + 1);
        }

        // 失败后补空闲时钟并等待 1ms，让卡重新同步后重试
        for (k = 0; k < 4; k++)
            (void)spi_byte(0xFF);
        rtos_delay_milliseconds(1);
    }

    return ret;
}

/*
 * 将 buf 中的 512 字节写入单个扇区。
 * 流程：发送 CMD24 -> 发 0xFE 起始令牌 -> 发送数据 + 2 字节伪 CRC
 *       -> 检查数据响应 -> 轮询 busy 直到卡完成内部编程 -> 结束命令。
 * sector 为扇区号；返回 BK_OK 成功，其他值为错误码。
 */
static bk_err_t write_block(const uint8_t *buf, uint32_t sector)
{
    uint8_t r1;             // CMD24 的 R1 响应
    uint8_t resp;           // SD 卡返回的数据响应字节
    uint32_t arg;           // 命令地址参数：SDSC 字节地址，SDHC/SDXC 扇区号
    uint32_t busy;          // busy 轮询计数，单位：轮询字节数
    bk_err_t ret;           // SPI DMA 传输返回码

    // 与读块一致，按卡的寻址类型选择字节地址或扇区地址
    arg = s_sdhc ? sector : (sector * BLK_SIZE);

    if (send_cmd(CMD24, arg, &r1) != 0) {
        BK_LOGE(TAG, "CMD24 timeout, sector=%u\r\n", (unsigned int)sector);
        return BK_FAIL;
    }
    if (r1 != 0x00) {
        BK_LOGE(TAG, "CMD24 response error: 0x%02x, sector=%u\r\n",
                r1, (unsigned int)sector);
        cmd_end();
        return BK_FAIL;
    }

    // 发送写数据起始令牌，通知卡后面紧跟 512 字节数据
    (void)spi_byte(0xFE);

    // 发送 512 字节数据和 2 字节伪 CRC；SPI 模式默认不校验数据 CRC，填 0xFF 即可
    memcpy(s_tx, buf, BLK_SIZE);
    s_tx[BLK_SIZE] = 0xFF;
    s_tx[BLK_SIZE + 1] = 0xFF;
    ret = spi_xfer(s_tx, s_rx, BLK_SIZE + 2);
    if (ret != BK_OK) {
        cmd_end();
        BK_LOGE(TAG, "SPI write data failed: %d, sector=%u\r\n",
                ret, (unsigned int)sector);
        return ret;
    }

    // 读取数据响应：格式为 xxx0_0101，低 5 位为 0x05 表示卡已接收数据
    resp = spi_byte(0xFF);
    if ((resp & 0x1FU) != 0x05U) {
        BK_LOGE(TAG, "write data response error: 0x%02x, sector=%u\r\n",
                resp, (unsigned int)sector);
        cmd_end();
        return BK_FAIL;
    }

    // 等待卡内部编程结束：MISO 被拉低表示忙，变为非 0 表示完成
    for (busy = 0; busy < BUSY_TIMEOUT; busy++) {
        if (spi_byte(0xFF) != 0x00) {
            break;
        }
    }
    if (busy >= BUSY_TIMEOUT) {
        BK_LOGE(TAG, "write busy timeout, sector=%u\r\n", (unsigned int)sector);
        cmd_end();
        return BK_FAIL;
    }

    cmd_end();
    return BK_OK;
}

/*
 * 从扇区号 addr 开始连续读取 cnt 个扇区到 buf。
 * FatFs 一次可能请求多个扇区；本驱动用 CMD17 单块命令逐块读取，
 * 避免维护多块读计数和预擦除状态，逻辑简单且便于定位失败扇区。
 * 任一扇区失败立即返回错误码，已读数据保留在 buf 中。
 */
bk_err_t sd_read_blocks(uint8_t *buf, uint32_t addr, uint32_t cnt)
{
    // 卡未初始化或缓冲区为空时直接拒绝，避免空指针写入
    if (!s_ready || buf == NULL) {
        return BK_FAIL;
    }

    // 每个扇区 512 字节，按 i 偏移缓冲区并递增扇区号
    for (uint32_t i = 0; i < cnt; i++) {
        bk_err_t ret = read_block(buf + i * BLK_SIZE, addr + i);   // 当前扇区读取结果

        if (ret != BK_OK) {
            return ret;
        }
    }
    return BK_OK;
}

/*
 * 从缓冲区 buf 连续写入 cnt 个扇区到地址 addr 开始的区域。
 * 与读块一致，使用 CMD24 单块写命令逐块写入，每块内部都会等待编程完成。
 * 写失败时返回底层错误码，调用者需自行决定是否重试或重新挂载。
 */
bk_err_t sd_write_blocks(const uint8_t *buf, uint32_t addr, uint32_t cnt)
{
    // 卡未初始化或源缓冲区为空时不能写卡
    if (!s_ready || buf == NULL) {
        return BK_FAIL;
    }

    for (uint32_t i = 0; i < cnt; i++) {
        bk_err_t ret = write_block(buf + i * BLK_SIZE, addr + i);   // 当前扇区写入结果

        if (ret != BK_OK) {
            return ret;
        }
    }
    return BK_OK;
}

/*
 * 同步块设备状态。
 * 本驱动的写块函数在返回前已经轮询 busy 等待卡内部编程结束，
 * 这里再拉高 CS 并发送一个空字节释放总线即可满足 FatFs 的 disk_ioctl(CTRL_SYNC)。
 */
bk_err_t sd_sync(void)
{
    if (!s_ready) {
        return BK_FAIL;
    }

    // 单块写操作内部已经等待 busy 结束，这里补 8 个时钟释放总线
    cs_high();
    (void)spi_byte(0xFF);
    return BK_OK;
}

/*
 * 返回 TF 卡总容量。
 * 返回值单位为 512 字节扇区；未初始化成功时 s_sectors 为 0。
 */
uint32_t sd_get_size(void)
{
    return s_sectors;
}

/* ==================== 高层 VFS 文件操作示例 ==================== */

/*
 * 循环写入直到 len 个字节全部写完。
 * VFS/FatFs 的 write() 可能因缓冲区或簇边界返回部分写入字节数，
 * 所以必须累计已写长度并继续写剩余部分；返回 0 成功，-1 失败。
 */
static int write_all(int fd, const char *data, uint32_t len)
{
    uint32_t n = 0;     // 已经成功写入的字节数

    while (n < len) {
        // 每次从 data+n 开始写剩余 len-n 字节，由底层决定实际写入长度
        ssize_t ret = write(fd, data + n, len - n);

        // ret<0 表示错误，ret==0 表示无法继续写，都视为失败
        if (ret <= 0) {
            BK_LOGE(TAG, "write failed, fd=%d, ret=%d\r\n", fd, (int)ret);
            return -1;
        }
        n += (uint32_t)ret;
    }

    return 0;
}

/*
 * 用 stat() 查询并打印文件信息。
 * path 可以是文件或目录；程序只关心文件大小，查询失败仅告警不影响后续流程。
 */
static void show_stat(const char *path)
{
    struct stat st;     // 保存 stat 返回的文件属性，st_size 为字节大小

    // 先清零，避免不同 VFS 实现未填满结构体时读到栈上残留值
    memset(&st, 0, sizeof(st));
    if (stat(path, &st) != 0) {
        BK_LOGW(TAG, "stat %s failed\r\n", path);
        return;
    }

    BK_LOGI(TAG, "stat %s: size=%u bytes\r\n", path, (unsigned int)st.st_size);
}

/*
 * 将 TF 卡上的 FAT 文件系统挂载到 VFS 的 /sd0。
 * FATFS_DEV_SDCARD 由 disk_io.c 转发到本驱动的 sd_init/sd_read_blocks 等接口，
 * mount 时会自动执行磁盘初始化并读取 FAT 表。
 * 返回 0 成功，-1 失败（例如未插卡、SPI 识别失败或分区不是 FAT）。
 */
int sd_mount(void)
{
    // 描述挂载设备、设备类型和挂载路径，{0} 清零避免未赋值字段随机
    struct bk_fatfs_partition partition = {0};
    int ret;    // mount 返回值，0 表示成功

    // FATFS_DEV_SDCARD 会调用 disk_initialize() -> sd_init()
    partition.part_type = FATFS_DEVICE;                    // 分区类型为块设备
    partition.part_dev.device_name = FATFS_DEV_SDCARD;     // 设备名对应 disk_io.c 的 SD 设备
    partition.mount_path = MOUNT_PATH;                     // VFS 挂载点：/sd0

    // SOURCE_NONE 表示没有额外物理介质路径，FS_TYPE_FATFS 选择 FatFs 解析
    ret = mount("SOURCE_NONE", MOUNT_PATH, FS_TYPE_FATFS, 0, &partition);
    if (ret != 0) {
        BK_LOGE(TAG, "mount %s failed, ret=%d\r\n", MOUNT_PATH, ret);
        return -1;
    }

    BK_LOGI(TAG, "mount %s success\r\n", MOUNT_PATH);
    return 0;
}

/*
 * 卸载 VFS 上的 /sd0 文件系统。
 * 只解除挂载关系，不删除卡内文件；卸载后 /sd0 路径失效，
 * 重新调用 sd_mount() 后文件仍然存在。返回 0 成功，-1 失败。
 */
int sd_unmount(void)
{
    int ret = umount(MOUNT_PATH);

    if (ret != 0) {
        BK_LOGW(TAG, "umount %s failed, ret=%d\r\n", MOUNT_PATH, ret);
        return -1;
    }

    BK_LOGI(TAG, "umount %s success\r\n", MOUNT_PATH);
    return 0;
}

/*
 * 创建或覆盖写入一个文本文件。
 * open 使用 O_CREAT|O_TRUNC：文件不存在则创建，存在则清空原内容再写；
 * 写完后调用 fsync() 强制 FatFs 把缓存刷到卡上，再关闭文件描述符。
 * 返回 0 成功，-1 失败；text 必须是以 '\0' 结尾的字符串。
 */
int write_file(const char *path, const char *text)
{
    uint32_t len;   // 要写入的文本长度，单位字节，不含结束符
    int fd;         // VFS 打开文件得到的文件描述符
    int ret;        // fsync/close 返回码

    if (path == NULL || text == NULL) {
        return -1;
    }

    // O_RDWR|O_CREAT|O_TRUNC 表示读写打开、不存在创建、存在则截断为 0
    fd = open(path, O_RDWR | O_CREAT | O_TRUNC);
    if (fd < 0) {
        BK_LOGE(TAG, "open %s for write failed, fd=%d\r\n", path, fd);
        return -1;
    }

    len = (uint32_t)strlen(text);
    if (write_all(fd, text, len) != 0) {
        // 写入失败也要关闭文件，避免文件描述符泄漏
        close(fd);
        return -1;
    }

    // 强制落盘，避免仅停留在 FatFs 缓存中
    ret = fsync(fd);
    if (ret != 0) {
        BK_LOGE(TAG, "fsync %s failed, ret=%d\r\n", path, ret);
        close(fd);
        return -1;
    }

    ret = close(fd);
    if (ret != 0) {
        BK_LOGE(TAG, "close %s failed, ret=%d\r\n", path, ret);
        return -1;
    }

    BK_LOGI(TAG, "write %u bytes to %s success\r\n", (unsigned int)len, path);
    return 0;
}

/*
 * 在文件末尾追加文本内容。
 * open 使用 O_CREAT|O_APPEND：文件不存在时创建，存在时每次写入自动定位到末尾；
 * 写完后同样 fsync() 落盘并关闭文件。返回 0 成功，-1 失败。
 */
int append_file(const char *path, const char *text)
{
    uint32_t len;   // 追加文本长度，单位字节
    int fd;         // VFS 文件描述符
    int ret;        // fsync/close 返回码

    if (path == NULL || text == NULL) {
        return -1;
    }

    // O_WRONLY|O_CREAT|O_APPEND 只写打开，不存在创建，存在则追加到文件末尾
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND);
    if (fd < 0) {
        BK_LOGE(TAG, "open %s for append failed, fd=%d\r\n", path, fd);
        return -1;
    }

    len = (uint32_t)strlen(text);
    if (write_all(fd, text, len) != 0) {
        close(fd);
        return -1;
    }

    // 追加内容也立即同步到 TF 卡，保证后续读回或断电后数据完整
    ret = fsync(fd);
    if (ret != 0) {
        BK_LOGE(TAG, "fsync %s failed, ret=%d\r\n", path, ret);
        close(fd);
        return -1;
    }

    ret = close(fd);
    if (ret != 0) {
        BK_LOGE(TAG, "close %s failed, ret=%d\r\n", path, ret);
        return -1;
    }

    BK_LOGI(TAG, "append %u bytes to %s success\r\n", (unsigned int)len, path);
    return 0;
}

/*
 * 读取整个文本文件到 buf，并自动补 '\0' 结束符。
 * 最多读取 size-1 个字节，为结束符预留 1 字节，避免缓冲区溢出；
 * rlen 非空时返回实际读到的字节数（不含结束符）。
 * 返回 0 成功，-1 失败；path/buf 为空或 size 为 0 时直接返回失败。
 */
int read_file(const char *path, char *buf, uint32_t size, uint32_t *rlen)
{
    uint32_t n = 0;     // 已读取的字节数
    int fd;             // VFS 文件描述符
    int ret;            // close 返回码

    if (path == NULL || buf == NULL || size == 0) {
        return -1;
    }

    // 只读方式打开，文件不存在时 open 返回负值
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        BK_LOGE(TAG, "open %s for read failed, fd=%d\r\n", path, fd);
        return -1;
    }

    // 循环读满 size-1 字节或读到文件末尾；read 可能分多次返回部分数据
    while (n < size - 1) {
        ssize_t len = read(fd, buf + n, size - 1 - n);  // 本次实际读到的字节数

        if (len < 0) {
            BK_LOGE(TAG, "read %s failed, len=%d\r\n", path, (int)len);
            close(fd);
            return -1;
        }
        // len==0 表示已到文件末尾，没有更多数据可读
        if (len == 0) {
            break;
        }
        n += (uint32_t)len;
    }
    // 无论文件是否读满，都补字符串结束符，方便直接打印和比较
    buf[n] = '\0';

    // 调用者不需要长度时可以传 NULL
    if (rlen != NULL) {
        *rlen = n;
    }

    ret = close(fd);
    if (ret != 0) {
        BK_LOGE(TAG, "close %s failed, ret=%d\r\n", path, ret);
        return -1;
    }

    BK_LOGI(TAG, "read %u bytes from %s success\r\n", (unsigned int)n, path);
    return 0;
}

/*
 * 列出指定目录下的文件和子目录。
 * path 通常是 MOUNT_PATH（/sd0）；目录项类型为 DT_DIR 时在名字后追加 '/'，
 * 便于和普通文件区分。返回 0 成功，-1 表示参数为空或打开目录失败。
 */
int list_dir(const char *path)
{
    DIR *dir;               // opendir 返回的目录流句柄
    struct dirent *entry;   // readdir 每次返回一个目录项

    if (path == NULL) {
        return -1;
    }

    dir = opendir(path);
    if (dir == NULL) {
        BK_LOGE(TAG, "opendir %s failed\r\n", path);
        return -1;
    }

    BK_LOGI(TAG, "list %s:\r\n", path);
    // readdir 返回 NULL 表示遍历结束；目录项名称按 VFS 原样打印
    while ((entry = readdir(dir)) != NULL) {
        BK_LOGI(TAG, "  %s%s\r\n", entry->d_name, entry->d_type == DT_DIR ? "/" : "");
    }
    // 遍历结束释放目录流，避免占用的 FatFs 目录对象泄漏
    closedir(dir);
    return 0;
}

/*
 * 删除指定文件。
 * 底层调用 unlink()，只删除目录项并释放簇链，不会影响其他文件；
 * 返回 0 成功，-1 表示参数为空或删除失败（例如文件不存在、写保护）。
 */
int delete_file(const char *path)
{
    int ret;    // unlink 返回值，0 表示删除成功

    if (path == NULL) {
        return -1;
    }

    ret = unlink(path);
    if (ret != 0) {
        BK_LOGE(TAG, "delete %s failed, ret=%d\r\n", path, ret);
        return -1;
    }

    BK_LOGI(TAG, "delete %s success\r\n", path);
    return 0;
}

/*
 * 执行一次完整的 SD 卡 SPI + FatFs + VFS 读写演示。
 * 步骤：
 *   1. 创建并覆盖写 DEMO_PATH
 *   2. 追加第二段文本
 *   3. 读回并逐字节比较，验证写入和追加结果
 *   4. 用 stat() 查看 DEMO_PATH 大小
 *   5. 创建临时文件 TMP_PATH 并查看大小
 *   6. 删除 TMP_PATH，再用 stat() 确认确实不存在
 *   7. 列出 /sd0 目录，确认正式演示文件存在且临时文件已消失
 * 返回 0 全部成功，-1 任一步失败；正式演示文件会保留在卡根目录。
 */
int run_demo(void)
{
    // 第一段写入内容；使用 CRLF 换行，便于 Windows 记事本直接查看
    static const char t1[] =
        "BK7258 SPI + FatFs + VFS demo\r\n"
        "first write: hello spi sd card\r\n";
    // 第二段追加内容，用于验证 O_APPEND 写入位置正确
    static const char t2[] =
        "append: second line\r\n";
    // 临时文件内容，仅用于验证创建和删除流程
    static const char t3[] =
        "this file is used to test delete operation\r\n";

    // 读回缓冲区和期望内容缓冲区放在静态区，避免占用任务栈
    static char rbuf[BUF_SIZE];
    static char ebuf[BUF_SIZE];
    struct stat st;         // 用于验证删除结果的 stat 结构体
    uint32_t rlen = 0;      // read_file 返回的实际读取字节数

    BK_LOGI(TAG, "start SD card SPI demo, file=%s\r\n", DEMO_PATH);

    // 第 1 步：创建文件并写入第一段内容（每次运行会截断重写）
    BK_LOGI(TAG, "[1/7] create and write %s\r\n", DEMO_PATH);
    if (write_file(DEMO_PATH, t1) != 0) {
        return -1;
    }

    // 第 2 步：在文件末尾追加第二段内容
    BK_LOGI(TAG, "[2/7] append content to %s\r\n", DEMO_PATH);
    if (append_file(DEMO_PATH, t2) != 0) {
        return -1;
    }

    // 第 3 步：读回文件，确认写入和追加的内容都与预期一致
    BK_LOGI(TAG, "[3/7] read back and verify content\r\n");
    if (read_file(DEMO_PATH, rbuf,
                              sizeof(rbuf), &rlen) != 0) {
        return -1;
    }

    // 先打印读到的原始内容，便于串口直接确认文本是否正确
    BK_LOGI(TAG, "file content (%u bytes):\r\n%s\r\n",
            (unsigned int)rlen, rbuf);

    // 构造期望内容 t1+t2，与读回结果 strcmp 比较，长度不一致也会判定失败
    snprintf(ebuf, sizeof(ebuf), "%s%s", t1, t2);
    if (strcmp(rbuf, ebuf) != 0) {
        BK_LOGE(TAG, "content verify failed\r\n");
        return -1;
    }
    BK_LOGI(TAG, "content verify success\r\n");

    // 第 4 步：用 stat() 查看文件大小
    BK_LOGI(TAG, "[4/7] show file info with stat\r\n");
    show_stat(DEMO_PATH);

    // 第 5 步：创建临时文件，演示独立的新文件创建
    BK_LOGI(TAG, "[5/7] create temporary file %s\r\n", TMP_PATH);
    if (write_file(TMP_PATH, t3) != 0) {
        return -1;
    }
    show_stat(TMP_PATH);

    // 第 6 步：删除临时文件，并用 stat() 确认文件已经不存在
    BK_LOGI(TAG, "[6/7] delete temporary file and verify removal\r\n");
    if (delete_file(TMP_PATH) != 0) {
        return -1;
    }
    // 先清零结构体，stat 返回 0 说明文件仍存在，即删除验证失败
    memset(&st, 0, sizeof(st));
    if (stat(TMP_PATH, &st) == 0) {
        BK_LOGE(TAG, "delete verify failed, file still exists\r\n");
        return -1;
    }
    BK_LOGI(TAG, "delete verify success\r\n");

    // 第 7 步：列出目录，确认只剩下正式演示文件（以及卡上原有文件）
    BK_LOGI(TAG, "[7/7] list directory %s\r\n", MOUNT_PATH);
    if (list_dir(MOUNT_PATH) != 0) {
        return -1;
    }

    return 0;
}
