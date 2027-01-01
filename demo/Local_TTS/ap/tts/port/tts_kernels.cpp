/*
 * BK7258(ARM Cortex-M33) 移植支撑：
 *   - 提供原工程 main.c 中的全局缓冲区与回调桩函数；
 *   - 提供 RV32 汇编点积内核的空实现。
 *
 * 说明：pair16.inc 中 p16_info() 已改为恒返回 nullptr，所有矩阵乘法都走
 * q8base.h 里的通用 C 实现，下面这些 RV32 内核不会被调用，只为满足链接。
 */
#include "live8.h"
#include "stream8.h"
#include "rt/c3_arena.h"

extern "C" {

uint8_t *ch8_wide_buf = nullptr;   /* 由引擎在 ch8_stream() 中指向 arena 内偏移 */
uint8_t *ch8_voc_buf = nullptr;    /* 由应用在 PSRAM 中分配 */
int ch8_overflow = 0;
int64_t ch8_acoustic_us = 0;

void ch8_service(void) {}
void ch8_preload(const void *data, unsigned bytes)
{
    (void)data;
    (void)bytes;
}
void ch8_flow_stage(int kind, int n)
{
    (void)kind;
    (void)n;
}

/* ---- RV32 汇编内核桩（ARM 上不启用 CH8_C3_DOT/MIXED/TILES，不会调用） ---- */
void ch8_pair8(int32_t *a, int32_t *b, const int8_t *x, const int8_t *y,
               const int8_t *w, int k, int n)
{
    (void)a; (void)b; (void)x; (void)y; (void)w; (void)k; (void)n;
}
void ch8_pair8_add(int32_t *a, int32_t *b, const int8_t *x, const int8_t *y,
                   const int8_t *w, int k, int n)
{
    (void)a; (void)b; (void)x; (void)y; (void)w; (void)k; (void)n;
}
void ch8_single16(int32_t *a, const int8_t *x, const int8_t *w, int k, int n)
{
    (void)a; (void)x; (void)w; (void)k; (void)n;
}
void ch8_dual16_32(int32_t *a, int32_t *b, const uint32_t *p, const int8_t *w,
                   uint32_t m, uint32_t s)
{
    (void)a; (void)b; (void)p; (void)w; (void)m; (void)s;
}
void ch8_dual16_24(int32_t *a, int32_t *b, const uint32_t *p, const int8_t *w,
                   uint32_t m, uint32_t s)
{
    (void)a; (void)b; (void)p; (void)w; (void)m; (void)s;
}
void ch8_dual16_16(int32_t *a, int32_t *b, const uint32_t *p, const int8_t *w,
                   uint32_t m, uint32_t s)
{
    (void)a; (void)b; (void)p; (void)w; (void)m; (void)s;
}
void ch8_raw16_32(int32_t *a, int32_t *b, const uint32_t *p, const int8_t *w,
                  uint32_t m, uint32_t s)
{
    (void)a; (void)b; (void)p; (void)w; (void)m; (void)s;
}
void ch8_raw16_24(int32_t *a, int32_t *b, const uint32_t *p, const int8_t *w,
                  uint32_t m, uint32_t s)
{
    (void)a; (void)b; (void)p; (void)w; (void)m; (void)s;
}
void ch8_raw16_16(int32_t *a, int32_t *b, const uint32_t *p, const int8_t *w,
                  uint32_t m, uint32_t s)
{
    (void)a; (void)b; (void)p; (void)w; (void)m; (void)s;
}
void ch8_quad16_32(int32_t *o, const uint32_t *p, const uint32_t *q,
                   const int8_t *w, uint32_t s)
{
    (void)o; (void)p; (void)q; (void)w; (void)s;
}
void ch8_quad16_24(int32_t *o, const uint32_t *p, const uint32_t *q,
                   const int8_t *w, uint32_t s)
{
    (void)o; (void)p; (void)q; (void)w; (void)s;
}
void ch8_quadflex_32(int32_t *o, const uint32_t *p, const uint32_t *q,
                     const int8_t *w, uint32_t s, int a, int b)
{
    (void)o; (void)p; (void)q; (void)w; (void)s; (void)a; (void)b;
}
void ch8_quadflex_24(int32_t *o, const uint32_t *p, const uint32_t *q,
                     const int8_t *w, uint32_t s, int a, int b)
{
    (void)o; (void)p; (void)q; (void)w; (void)s; (void)a; (void)b;
}
void ch8_quadflex_16(int32_t *o, const uint32_t *p, const uint32_t *q,
                     const int8_t *w, uint32_t s, int a, int b)
{
    (void)o; (void)p; (void)q; (void)w; (void)s; (void)a; (void)b;
}
void ch8_quadhalf_32(int32_t *o, const uint32_t *p, const uint32_t *q,
                     const int8_t *w, uint32_t s, int a, int b)
{
    (void)o; (void)p; (void)q; (void)w; (void)s; (void)a; (void)b;
}
void ch8_quadhalf_24(int32_t *o, const uint32_t *p, const uint32_t *q,
                     const int8_t *w, uint32_t s, int a, int b)
{
    (void)o; (void)p; (void)q; (void)w; (void)s; (void)a; (void)b;
}
void ch8_quadhalf_16(int32_t *o, const uint32_t *p, const uint32_t *q,
                     const int8_t *w, uint32_t s, int a, int b)
{
    (void)o; (void)p; (void)q; (void)w; (void)s; (void)a; (void)b;
}
void ch8_quad_mixed(int32_t *o, const uint32_t *p, const uint32_t *q,
                    const int8_t *w, uint32_t s, uint32_t m, uint32_t u, int f)
{
    (void)o; (void)p; (void)q; (void)w; (void)s; (void)m; (void)u; (void)f;
}
void ch8_oct32(int32_t *o, const void *p, const int8_t *w, int groups,
               const uint32_t *split, uint32_t c0, uint32_t c1, uint32_t c2,
               uint32_t c3)
{
    (void)o; (void)p; (void)w; (void)groups; (void)split;
    (void)c0; (void)c1; (void)c2; (void)c3;
}

} // extern "C"
