// NTP 时钟显示模块：联网后同步网络时间，在 OLED 上滚动显示时分秒和日期
#ifndef NTP_CLOCK_H
#define NTP_CLOCK_H

/* 启动时钟渲染、NTP 同步和整点报时检查任务 */
void ntp_clock_init(void);

/* 绘制一帧时钟，Face_Mode=6 时由 Face_Config 或渲染任务调用 */
void ntp_clock_draw(void);

/* 离开时钟模式时复位渲染状态，下次进入时钟会重新清屏并立即对齐时间 */
void ntp_clock_stop(void);

#endif
