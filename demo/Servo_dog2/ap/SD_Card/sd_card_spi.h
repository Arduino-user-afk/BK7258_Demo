#ifndef __SD_CARD_SPI_H__
#define __SD_CARD_SPI_H__

#include <stdint.h>
#include <stdbool.h>
#include <common/bk_include.h>

/*
 * TF 卡 SPI 模式驱动和 FATFS/VFS 文件读写示例接口
 *
 * 数据通路：
 *   TF 卡(SPI 模式) -> BK7258 SPI1 -> FatFs -> VFS -> open/read/write
 *
 * 接线（对应 TF1 卡座和原理图）：
 *   TF1 pin5  CLK     -> GPIO2（SPI1_SCK）
 *   TF1 pin2  CD/DAT3 -> GPIO3（SPI1_CSN，驱动中用普通 GPIO 软件控制片选）
 *   TF1 pin3  CMD     -> GPIO4（SPI1_MOSI）
 *   TF1 pin7  DATA0   -> GPIO5（SPI1_MISO）
 *   TF1 pin9  CD#     -> GPIO15（卡检测，R17 10K 上拉到 3V3，插卡为低电平）
 *   TF1 pin4  VDD     -> 3.3V
 *   TF1 pin6/10~13 GND -> GND
 *   TF1 pin1/8 DAT2/DAT1 悬空
 */

// 是否启用 GPIO15 卡检测：1 开启，0 关闭（没有 CD 开关或极性相反时改 0）
#define SD_CD_EN    1

/* ---------- 低层块设备接口（供 FatFs disk_io.c 调用） ---------- */

// 初始化 SPI1 和 TF 卡，成功返回 BK_OK
bk_err_t sd_init(void);

// 释放 SPI1 和 TF 卡状态，成功返回 BK_OK
bk_err_t sd_deinit(void);

// 从 addr 开始读取 cnt 个 512 字节块
bk_err_t sd_read_blocks(uint8_t *buf, uint32_t addr, uint32_t cnt);

// 从 addr 开始写入 cnt 个 512 字节块
bk_err_t sd_write_blocks(const uint8_t *buf, uint32_t addr, uint32_t cnt);

// 同步等待卡内部操作完成
bk_err_t sd_sync(void);

// 返回卡容量，单位：512 字节扇区
uint32_t sd_get_size(void);

// 读取 GPIO15 卡检测电平：true 表示卡在位（低电平）
bool sd_inserted(void);

/* ---------- FATFS 挂载接口 ---------- */

// 初始化 SD 卡总线互斥锁，可重复调用
void sd_bus_lock_init(void);

// 获取/释放 SD 卡总线锁，避免播放、扫描和字库读取同时访问 SPI
void sd_bus_lock(void);
void sd_bus_unlock(void);

// 挂载 TF 卡 FAT 文件系统到 VFS 的 "/sd0"
int sd_mount(void);

#endif
