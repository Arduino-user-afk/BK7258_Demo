// SPDX-License-Identifier: MIT
// Original pixel landscape. The terrain is deterministic and the palette
// interpolates between keyframes. No filesystem, sprite sheets or network.
#include "internal.h"
#include <stdlib.h>
#include <math.h>
typedef uint32_t rgb;
typedef struct {
    uint16_t *px;
    int w, h;
} surface;
typedef struct {
    int time;
    rgb zenith, sky, haze, light, far, near, sea, deep, foam, grass, edge, rock, shade;
} key;
static const key keys[] = {{0, 0x0c1237, 0x233575, 0x708ada, 0xe4fbff, 0x3e508f, 0x252f62, 0x3166a0,
                            0x0a1d3a, 0x76deee, 0x245577, 0x5883ac, 0x242947, 0x101830},
                           {270, 0x111538, 0x324982, 0xab89bd, 0xffe8d2, 0x695c95, 0x373566,
                            0x3a6295, 0x12243d, 0xc7d9ff, 0x315371, 0x775d77, 0x313256, 0x0b142b},
                           {365, 0x553f82, 0xe38591, 0xffcc86, 0xfff3bd, 0xbc6f81, 0x674d76,
                            0xc88187, 0x1b3c60, 0xffdea2, 0x49776a, 0xd68a69, 0x59415b, 0x232840},
                           {490, 0x215da3, 0x50b6d6, 0xffe4bf, 0xfff6cf, 0x86b3ba, 0x3c7086,
                            0x3cbdcb, 0x0a435e, 0xa8f4ec, 0x579a62, 0xe3b072, 0x665976, 0x20364b},
                           {740, 0x17458c, 0x409fde, 0xaaf6f9, 0xfff1ae, 0x70bbcf, 0x3282a2,
                            0x24b7d2, 0x09426b, 0xc3fff1, 0x55ab65, 0xd3b17c, 0x5d6180, 0x13375b},
                           {940, 0x325599, 0x79ade3, 0xffdfa4, 0xfff6ba, 0x9f97ba, 0x416d92,
                            0x43b4c3, 0x133d61, 0xfff0be, 0x689753, 0xf3b36c, 0x7b5770, 0x253049},
                           {1060, 0x37336f, 0xef7786, 0xffc078, 0xffefab, 0xbe6775, 0x754666,
                            0xe58670, 0x1b3156, 0xffdc86, 0x676d49, 0xf69959, 0x774259, 0x291e3c},
                           {1125, 0x171943, 0x994584, 0xff7962, 0xffc082, 0x984163, 0x492f5b,
                            0xa65077, 0x161f49, 0xffb393, 0x3a5364, 0xbc6967, 0x493153, 0x171731},
                           {1205, 0x101638, 0x373777, 0x977cbb, 0xffeddf, 0x665994, 0x39305e,
                            0x595490, 0x0e203c, 0xc1a6e9, 0x244463, 0x676990, 0x292949, 0x11162e},
                           {1440, 0x0c1237, 0x233575, 0x708ada, 0xe4fbff, 0x3e508f, 0x252f62,
                            0x3166a0, 0x0a1d3a, 0x76deee, 0x245577, 0x5883ac, 0x242947, 0x101830}};
static rgb mix(rgb a, rgb b, int m)
{
    unsigned t = bound(m, 0, 256), u = 256 - t;
    return ((((a & 0xff00ff) * u + (b & 0xff00ff) * t) >> 8) & 0xff00ff) |
           ((((a & 0x00ff00) * u + (b & 0x00ff00) * t) >> 8) & 0x00ff00);
}
static key palette(int minute)
{
    int i = 1;
    while (minute > keys[i].time)
        i++;
    key a = keys[i - 1], b = keys[i];
    int k = (minute - a.time) * 256 / (b.time - a.time);
#define LERP(c) a.c = mix(a.c, b.c, k)
    LERP(zenith);
    LERP(sky);
    LERP(haze);
    LERP(light);
    LERP(far);
    LERP(near);
    LERP(sea);
    LERP(deep);
    LERP(foam);
    LERP(grass);
    LERP(edge);
    LERP(rock);
    LERP(shade);
#undef LERP
    return a;
}
static uint16_t pack(rgb c)
{
    return (uint16_t)(((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31));
}
// Work in the packed texture for the final glow and the contrast mask.
static void tint(surface s, int x, int y, rgb color, int amount)
{
    if (x < 0 || x >= s.w || y < 0 || y >= s.h || amount <= 0)
        return;
    uint16_t *p = &s.px[y * s.w + x];
    rgb raw = ((*p & 0xf800u) << 8) | ((*p & 0x07e0u) << 5) | ((*p & 0x001fu) << 3);
    *p = pack(mix(raw | 0x040204u, color, amount));
}
static unsigned hash(unsigned seed)
{
    seed ^= seed >> 16;
    seed *= 0x7feb352du;
    seed ^= seed >> 15;
    seed *= 0x846ca68bu;
    return seed ^ (seed >> 16);
}
static void fill(surface s, int x, int y, int w, int h, rgb c)
{
    int x1 = smax(0, x), x2 = smin(s.w, x + w), y2 = smin(s.h, y + h);
    if (x1 >= x2)
        return;
    uint16_t v = pack(c);
    for (int j = smax(0, y); j < y2; j++) {
        uint16_t *p = s.px + j * s.w;
        for (int i = x1; i < x2; i++)
            p[i] = v;
    }
}
static void dot(surface s, int x, int y, rgb c)
{
    fill(s, x, y, 1, 1, c);
}
static void orb(surface s, int x, int y, int r, rgb c)
{
    for (int i = -r; i <= r; i++) {
        int dx = (int)sqrtf((float)(r * r - i * i));
        fill(s, x - dx, y + i, dx * 2 + 1, 1, c);
    }
}
static void pine(surface s, int x, int y, int h, key k)
{
    fill(s, x, y - h, 1, h, k.shade);
    for (int i = 1; i < h - 1; i++) {
        int d = (i + (i % 4) * 2) / 5;
        fill(s, x - d, y - h + i, d + 1, 1, mix(k.shade, k.grass, 90));
        fill(s, x, y - h + i, d + 1, 1, k.shade);
        if (i % 3 == 0)
            dot(s, x - d, y - h + i, k.grass);
    }
}
static void house(surface s, int x, int y, int u, key k, bool lit)
{
    fill(s, x - 7 * u, y - 7 * u, 14 * u, 7 * u, k.shade);
    fill(s, x - 6 * u, y - 5 * u, 11 * u, 5 * u, mix(k.haze, k.rock, 120));
    fill(s, x + u, y - 5 * u, 5 * u, 5 * u, k.rock);
    fill(s, x - 4 * u, y - 4 * u, 2 * u, 3 * u, lit ? 0xffcf6c : k.shade);
    fill(s, x + 2 * u, y - 4 * u, 2 * u, 4 * u, k.shade);
    fill(s, x - 5 * u, y - 10 * u, 2 * u, 5 * u, k.shade);
    for (int i = 0; i < 4 * u; i++) {
        fill(s, x - 4 * u - i, y - 9 * u + i, 8 * u + i * 2, 1, k.shade);
        fill(s, x - 4 * u - i, y - 9 * u + i, 7 * u, 1, 0xc54938);
    }
    fill(s, x - 4 * u, y - 9 * u, 7 * u, 1, k.edge);
}
static void tower(surface s, int x, int y, int h, key k, bool lit, unsigned phase)
{
    int u = smax(1, h / 32);
    int top = y - h * 3 / 4;
    rgb red = lit ? 0xb84248 : 0xe34835;
    for (int i = 0; i <= y - top; i++) {
        int d = smax(3, (h * 10 + 12 * i) / 100);
        bool band = (i * 5 / (y - top + 1)) % 2;
        rgb wall = band ? red : (lit ? 0xa99ab3 : 0xffe4c4);
        fill(s, x - d - 1, top + i, 2 * d + 3, 1, k.shade);
        fill(s, x - d, top + i, 2 * d, 1, wall);
        fill(s, x + d / 3, top + i, d - d / 3, 1, mix(wall, k.shade, 130));
        if (!band)
            dot(s, x - d, top + i, k.light);
    }
    fill(s, x - u, y - 5 * u, u * 2 + 1, 5 * u, k.shade);
    fill(s, x - u, top + 2 * u, u + 1, 2 * u, k.shade);
    fill(s, x - u, top + 9 * u, u + 1, 2 * u, k.shade);
    int a = smax(3, h / 9);
    fill(s, x - a, top - a - 2, 2 * a + 1, a + 3, k.shade);
    fill(s, x - a + 1, top - a - 1, a * 2 - 1, a, lit ? 0xffbf42 : k.haze);
    fill(s, x + 1, top - a - 1, u, a, k.shade);
    fill(s, x - a - 2, top, 2 * a + 5, 2, k.shade);
    fill(s, x - a - 2, top - 3 * u, 2 * a + 5, 1, k.shade);
    for (int i = -a - 2; i <= a + 2; i += u * 2)
        fill(s, x + i, top - 3 * u, 1, 3 * u, k.shade);
    for (int i = 0; i <= a + 1; i++) {
        fill(s, x - i, top - 2 * a - 3 + i, 2 * i + 1, 1, k.shade);
        if (i > 1)
            fill(s, x - i + 1, top - 2 * a - 3 + i, i + 1, 1, red);
    }
    fill(s, x, top - 2 * a - 6, 1, 5, k.shade);
    dot(s, x, top - 2 * a - 6, lit ? 0xff844f : k.edge);
    if (lit && phase % 24 < 15) {
        orb(s, x - 1, top - 1 - a / 2, u + 1, 0xffc450);
        orb(s, x - 1, top - 1 - a / 2, u, 0xfff9c1);
    }
}
/* The three bays have recognizable silhouettes even on 128 px displays. */
static void mill(surface s, int x, int y, int h, key k, bool lit, unsigned phase)
{
    int r = smax(6, h * 39 / 100), cy = y - h * 57 / 100, u = smax(1, h / 24);
    rgb stone = lit ? 0xc7a9a1 : 0xffe6be;
    for (int j = 0; j <= y - cy; j++) {
        int d = (h + j) / 7;
        fill(s, x - d - 1, cy + j, d * 2 + 3, 1, k.shade);
        fill(s, x - d, cy + j, d * 2, 1, stone);
        fill(s, x + 1, cy + j, d, 1, mix(stone, k.rock, 155));
    }
    for (int i = 0; i <= h / 5; i++) {
        fill(s, x - i, cy - h / 5 + i, 2 * i + 1, 1, k.shade);
        if (i > 1)
            fill(s, x - i + 1, cy - h / 5 + i, i + 1, 1, 0xb54a35);
    }
    fill(s, x - u, y - h / 5, 2 * u + 1, h / 5, k.shade);
    fill(s, x - 2 * u, cy + h / 4, 2 * u, smax(1, h / 13), lit ? 0xffd375 : k.rock);
    // Integer step along each spar, with a tapered sail on one side.
    float angle = (phase % 96) * 0.06544984695f + 0.60f;
    int dx = (int)(cosf(angle) * 256), dy = (int)(sinf(angle) * 256);
    for (int blade = 0; blade < 4; blade++) {
        for (int i = 1; i <= r; i++) {
            int width = i < r / 3 ? 0 : 2 + i / 6;
            for (int j = -1; j <= width; j++) {
                int px = x + (dx * i - dy * j) / 256, py = cy + (dy * i + dx * j) / 256;
                fill(s, px, py, 2, 2, j < 0 || j == width || i == r ? k.shade : k.light);
            }
        }
        int tmp = dx;
        dx = -dy;
        dy = tmp;
    }
    orb(s, x, cy, u + 1, k.shade);
    orb(s, x, cy, u, k.edge);
}
static void pavilion(surface s, int x, int y, int h, key k, bool lit)
{
    int u = smax(1, h / 32);
    rgb wood = lit ? 0xbe5140 : 0xc3472e;
    int base = y;
    for (int storey = 0; storey < 3; storey++) {
        int half = h * (28 - storey * 5) / 100 + 1;
        int rise = h * (23 - storey * 4) / 100;
        int roof = base - rise, span = half * 3 / 4;
        fill(s, x - span, roof, span * 2 + 1, rise, wood);
        fill(s, x - span + u, roof, span * 2 - 2 * u + 1, rise - u, lit ? 0xffbc5e : k.haze);
        for (int post = -1; post <= 1; post++)
            fill(s, x + post * span / 2, roof, u, rise, k.shade);
        fill(s, x - half + u, base - u, 2 * half - 2 * u + 1, u, k.shade);
        for (int j = -half; j <= half; j++) {
            int a = abs(j), curve = roof - (half - a) * (half - a) / (2 * half);
            if (a > half * 3 / 4)
                curve -= (a - half * 3 / 4) / 2;
            fill(s, x + j, curve, 1, roof - curve + u * 2, k.shade);
            dot(s, x + j, curve, mix(k.edge, k.near, 96));
        }
        if (lit) {
            orb(s, x - half + u, roof + 2 * u, u, 0xff904a);
            orb(s, x + half - u, roof + 2 * u, u, 0xff904a);
        }
        // A timber core joins the receding storeys below the next set of eaves.
        if (storey < 2) {
            int inset = half / 3;
            fill(s, x - inset, roof - half / 2, 2 * inset + 1, half / 2 + 1, k.shade);
            fill(s, x - inset, roof - half / 2, 1, half / 2, wood);
        }
        base = roof - half / 2;
    }
    fill(s, x, base - h / 9, 1, h / 8 + 1, k.shade);
    dot(s, x, base - h / 9, lit ? k.light : k.edge);
}
static int drift(unsigned phase, int amplitude)
{
    int u = phase % (2 * amplitude);
    return amplitude - abs(amplitude - u);
}
static int ridge(int x, int scale, unsigned seed)
{
    int i = x / scale, f = x % scale;
    int a = hash(seed + i) % 256, b = hash(seed + i + 1) % 256;
    return (a * (scale - f) + b * f) / scale;
}
void shore_art(uint16_t *buf, int w, int h, int t, int level, int bay, unsigned phase, bool round,
               shore_motion_t *motion)
{
    surface s = {buf, w, h};
    if (motion)
        for (int i = 0; i < MOTION_COUNT; ++i)
            motion->box[i] = (lv_area_t){0, 0, -1, -1};
    t = bound(t, 0, 1439);
    key k = palette(t);
    if (w < 32 || h < 24) {
        fill(s, 0, 0, w, h, k.zenith);
        return;
    }
    int seed = bay * 361, unit = smax(1, smin(w / 205, h / 90));
    bool night = t < 330 || t > 1140, lit = t < 390 || t >= 1030;
    int sea = h * (round ? 72 : 65) / 100 - level * h / 12000;
    int tx = w * (round ? 77 : 73) / 100, ty = h * 70 / 100;
    int ht = smin(h * (round ? 31 : 43) / 100, w / 4);
    if (!round && w < 230 && h < 110)
        ht = smin(ht, smax(20, ty - 27));
    if (!round && w < 180 && h < 100)
        tx = w * 68 / 100;
    // One continuous track for the day and one across midnight. Terrain
    // has a fixed valley, independent from the moving disk and reflection.
    int progress = night ? (t < 330 ? t + 300 : t - 1140) : t - 330;
    int period = night ? 630 : 810;
    int center = w * (round ? 21 : 55) / 100;
    int sx = center + (progress * 2 - period) * w / (period * (round ? 70 : 30));
    int radius = smax(3, smin(w / (round ? 20 : 16), h / 7));
    int altitude = 4 * progress * (period - progress) * 1000 / (period * period);
    int sy = sea - radius / 3 - altitude * h / (round ? 5600 : 2080);
    // On a narrow panel the playback pill reaches into the sky at noon.
    // Lower the arc as a whole so the disk keeps moving through the apex.
    if (!round && w < 210) {
        int floor_y = sea - radius / 3;
        int apex = smin(floor_y - 3, h / 6 + radius + 12);
        sy = floor_y - altitude * (floor_y - apex) / 1000;
    }
    sy = smax(sy, radius + 3);
    // Sky, atmospheric scatter and a soft shadow under the clock.
    for (int y = 0; y < sea; y++) {
        int f = y * 256 / sea;
        rgb sky = f < 158 ? mix(k.zenith, k.sky, f * 256 / 158)
                          : mix(k.sky, k.haze, (f - 158) * 256 / 98);
        int dy = abs(y - sy);
        int row_shade = 158 - y * 146 / sea;
        int step = (410 * 65536) / w;
        int gradient = (w / 2) * step;
        for (int x = 0; x < w; x++, gradient -= step) {
            int distance = abs(x - sx) + dy;
            rgb c = sky;
            if (distance < radius * 4)
                c = mix(sky, k.light, 110 - distance * 28 / radius);
            int shade = round ? row_shade : gradient / 65536;
            if (shade > -3) {
                shade += (int)(hash(y * w + x) % 7) - 3;
                if (shade > 0)
                    c = mix(c, 0x121f43, shade);
            }
            s.px[y * w + x] = pack(c);
        }
    }
    if (night || t > 1080 || t < 360)
        for (int i = 0; i < w / 3; i++) {
            int x = hash(102 + i) % w, y = hash(1700 + i) % (sea * 4 / 5);
            dot(s, x, y, mix(k.sky, k.light, 90 + hash(i + phase / 6) % 160));
            if (i % 17 == 0) {
                fill(s, x - 1, y, 3, 1, k.haze);
                fill(s, x, y - 1, 1, 3, k.light);
            }
        }
    // One brief meteor per quiet night cycle. Draw behind the moon.
    unsigned age = (phase + 11 * bay) % 83;
    if (night && age >= 12 && age < 23) {
        int n = (int)age - 12;
        int x = w * (round ? 80 : 68) / 100 - n * w / 44;
        int y = sea * (18 + 3 * n) / 100;
        int tail = smax(6, w / 9), power = smin(5, smin(n + 1, 11 - n)) * 49;
        if (motion)
            motion->box[METEOR] = (lv_area_t){x, y - tail / 2, x + tail - 1, y + 1};
        for (int j = 0; j < tail; j++) {
            int a = power * (tail - j) / tail;
            tint(s, x + j, y - j / 2, 0xfffada, a);
            tint(s, x + j, y - j / 2 + 1, 0x88d9ff, a / 2);
        }
        tint(s, x, y + 1, 0xfffada, power);
    }
    orb(s, sx, sy, radius, k.light);
    if (night)
        orb(s, sx + radius / 2, sy - radius / 3, radius - 1, mix(k.zenith, k.sky, 174));
    // Hand-stepped wind streaks.
    for (int i = 0; i < 16; i++) {
        int x = (hash(242 + i + seed) + phase / 6) % (w + w / 3) - w / 5;
        int y = (30 + hash(i + seed + 73) % 63) * sea / 100;
        if ((x < w * 32 / 100 && !round) || (round && y < sea / 2))
            continue;
        int n = w / 20 + hash(i + 17) % smax(1, w / 7);
        rgb edge = mix(k.sky, k.haze, 155);
        fill(s, x, y, n, 1, edge);
        fill(s, x + n / 4, y - 1, n / 3, 1, edge);
        if (i % 2)
            fill(s, x - n / 3, y + 2, n * 2 / 3, 1, mix(k.haze, k.light, 66));
    }
    for (int x = 0; x < w; x++) {
        int valley = bound(abs(x - center) * 340 / w, 12, 180);
        int b = seed + 11;
        int z = (ridge(x, w / 8, b) + ridge(x, w / 22, b + 33) / 2 + ridge(x, 3, b + 2) / 5);
        int dh = z * h * valley / 230000;
        fill(s, x, sea - dh, 1, dh, k.far);
        int near = bound((abs(x - center) * 360 / w - 76), 0, 128);
        dh = (ridge(x, w / 9, b + 51) + ridge(x, 4, b + 67) / 4) * h * near / 196000;
        fill(s, x, sea - dh, 1, dh, k.near);
    }
    // Bands of specular reflections move independently of the terrain.
    if (motion)
        motion->box[WATER] = (lv_area_t){0, sea, w - 1, h - 1};
    for (int y = sea; y < h; y++) {
        int f = (y - sea) * 256 / (h - sea);
        rgb water = mix(k.sea, k.deep, smin(256, f * 5 / 4));
        fill(s, 0, y, w, 1, water);
        for (int i = 0; i < 13; i++) {
            unsigned z = hash(y * 21 + i + seed);
            int x = (z + phase / (1 + i % 4)) % w;
            fill(s, x, y, 1 + (z >> 8) % (w / 14), 1,
                 mix(water, (i % 4) ? k.near : k.foam, (z >> 16) % 95));
        }
        int a = radius + f / 16;
        for (int j = 0; j < (f < 155 ? 4 : 2); j++) {
            unsigned z = hash(y * 15 + j + phase / 2);
            int x = sx - a + (z % (a * 2)), len = 1 + (z >> 12) % a;
            fill(s, x - len / 2, y, len, 1, mix(water, k.light, 242 - f * 4 / 5 - j * 21));
        }
    }
    // Distant sailboat and gulls.
    int bx = w * (round ? 46 : 37) / 100 + drift(phase / 5, w / 11);
    int by = sea + h / 9 + (int)(phase / 3 % 2);
    if (motion)
        motion->box[BOAT] =
            (lv_area_t){bx - 5 * unit, by - 11 * unit, bx + 5 * unit, by + 2 * unit};
    fill(s, bx - 5 * unit, by, 10 * unit, unit, k.shade);
    fill(s, bx - 4 * unit, by + unit, 7 * unit, unit, k.shade);
    fill(s, bx, by - 11 * unit, 1, 11 * unit, k.shade);
    for (int i = 0; i < 9 * unit; i++) {
        fill(s, bx - i / 2, by - 10 * unit + i, i / 2, 1, night ? k.haze : 0xffedcb);
        fill(s, bx + 1, by - 10 * unit + i, i / 3, 1, k.edge);
    }
    for (int i = 0; i < 3; i++) {
        int x = w * (46 - i * 2) / 100 + drift(phase / 4, 10) - 5;
        int y = sea * (i == 0 ? 42 : i == 1 ? 33 : 55) / 100;
        int up = (phase / 3 + i) % 3;
        if (motion) {
            lv_area_t *b = &motion->box[GULLS];
            if (!i)
                *b = (lv_area_t){x - 3, y - 3, x + 3, y};
            else {
                b->x1 = smin(b->x1, x - 3);
                b->y1 = smin(b->y1, y - 3);
                b->x2 = smax(b->x2, x + 3);
                b->y2 = smax(b->y2, y);
            }
        }
        for (int n = -3; n <= 3; n++)
            dot(s, x + n, y - abs(n) * up / 3 - (abs(n) == 2), k.shade);
    }
    // A sandbar links the foreground and the headland below 1.48 m.
    if (level < 475) {
        int depth = (475 - level) * h / 4000 + 1;
        for (int x = 0; x < tx; x++) {
            int y = h - 2 - (h - ty - 6) * x / tx + ridge(x, w / 7, 36) * h / 3900;
            int d = depth * (110 + ridge(x, w / 10, 61 + seed)) / 245;
            fill(s, x, y - d, 1, d * 2 + 1, k.foam);
            fill(s, x, y - d + 1, 1, d * 2, mix(k.edge, k.haze, 92));
            if (hash(x) % 4 == 1)
                fill(s, x, y + 1, 3, 1, k.rock);
        }
    }
    int base = w / 5;
    for (int x = tx - base; x < w; x++) {
        int a = x - tx + base;
        int noise = ridge(a, 5, 90 + seed) / 30 + ridge(a, 13, 31) / 23;
        int lip =
            ty + (x < tx ? (tx - x) * (tx - x) * h / (base * base * 6) : 0) + (noise - 8) * h / 300;
        int foot = ty + h / 9 + noise * h / 300;
        int grass = (x > tx - base / 2) ? h / 22 : 1;
        fill(s, x, lip, 1, foot - lip, k.shade);
        fill(s, x, lip, 1, grass, k.grass);
        fill(s, x, lip, 1, 1, k.edge);
        if (hash(a / 3) % 5 < 3)
            fill(s, x, lip + grass, 1, (foot - lip - grass) * 2 / 3, k.rock);
        if (hash(a) % 3 == 1)
            fill(s, x, foot, 3, 1, k.foam);
    }
    for (int i = 0; i < 9; i++) {
        int x = tx + ht * 2 / 3 + (hash(i + seed + 49) % (w / 4));
        pine(s, x, ty + 2, ht / 4 + hash(i + seed + 4) % smax(1, ht / 2), k);
    }
    if (bay == 1) {
        house(s, tx - ht / 3, ty + 2, unit, k, lit);
        house(s, tx + ht / 3, ty + 1, unit, k, lit);
        mill(s, tx, ty + 1, ht, k, lit, phase);
        if (motion) {
            int r = smax(6, ht * 39 / 100), cy = ty + 1 - ht * 57 / 100;
            int reach = r + r / 6 + 3; // spar + sail width + last 2x2 dot
            motion->box[LANDMARK] = (lv_area_t){tx - reach, cy - reach, tx + reach, cy + reach};
        }
    } else if (bay == 2) {
        pine(s, tx - ht / 3, ty + 2, ht / 2, k);
        pine(s, tx + ht / 3, ty + 1, ht * 3 / 4, k);
        pavilion(s, tx, ty + 2, ht, k, lit);
    } else {
        house(s, tx + ht / 3, ty + 1, unit, k, lit);
        if (night) {
            int sweep = drift(phase, 24);
            int glow = abs(24 - (int)(phase % 48));
            int lamp = ty - ht * 3 / 4 - smax(3, ht / 9) / 2;
            for (int dx = 0; dx < w - tx; dx++) {
                int opening = 1 + dx / 9, cy = lamp + dx * (sweep - 16) / 52;
                for (int j = -opening; j <= opening; j++) {
                    tint(s, tx + dx, cy + j, 0xffde94,
                         (glow * 4 + 24) * (w - tx - dx) / (w - tx) * (2 * opening - abs(j)) /
                             (2 * opening));
                }
            }
        }
        tower(s, tx, ty + 1, ht, k, lit, phase);
        if (motion && lit) {
            int lamp = ty - ht * 3 / 4 - smax(3, ht / 9) / 2;
            int r = smax(1, ht / 32) + 1;
            lv_area_t a = {tx - 1 - r, lamp - r, tx - 1 + r, lamp + r};
            if (night) {
                int dx = w - tx - 1, dy = dx * (drift(phase, 24) - 16) / 52;
                int spread = 1 + dx / 9;
                a.x2 = w - 1;
                a.y1 = smin(a.y1, lamp + smin(0, dy) - spread);
                a.y2 = smax(a.y2, lamp + smax(0, dy) + spread);
            }
            motion->box[LANDMARK] = a;
        }
    }
    // Foreground rocks, rim light and foam.
    for (int i = 0; i < 18; i++) {
        unsigned z = hash(i + 81 + seed);
        int x = i % 3 ? z % (w / 4) : w - z % (w / 7);
        int y = h - 1 - (int)(hash(i + 9) % (h / 9)), d = 1 + (z >> 13) % (w / 15);
        for (int j = -d; j <= d; j++) {
            int a = (d - abs(j)) * 2 / 5 + hash(j / 3 + i) % 3;
            fill(s, x + j, y - a, 1, a + 1, k.shade);
            if (j > 0)
                fill(s, x + j, y - a, 1, a / 2, k.rock);
            if (j > 0 && j < d / 2)
                dot(s, x + j, y - a, k.edge);
        }
        fill(s, x - d - 2, y + 1, d + 2, 1, k.foam);
    }
    // Protect the time readout when the mountains or midday haze are bright.
    if (!night)
        for (int y = h / 7; y < h * 2 / 3; y++) {
            int dy = abs(y - h * 42 / 100);
            if (dy > h / 4)
                continue;
            int fade = bound(106 - dy * 455 / h, 0, 80);
            int start = round ? w / 6 : 0, end = round ? w * 5 / 6 : w * 44 / 100;
            for (int x = start; x < end; x++) {
                int weight = round ? bound(258 - abs(x - w / 2) * 900 / w, 0, 100)
                                   : bound((end - x) * 850 / w, 0, 100);
                tint(s, x, y, 0x071636, fade * weight / 100);
            }
        }
}
