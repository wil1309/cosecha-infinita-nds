#include "render_nds.h"
#include "audio_nds.h"
#include <nds.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define DS_W 256
#define DS_H 192
/* Punto fijo: SX_FP = 256*256/480, SY_FP = 192*256/270 */
#define SX_FP 137
#define SY_FP 182
#define TO_SX(v) (((int)(v) * SX_FP) >> 8)
#define TO_SY(v) (((int)(v) * SY_FP) >> 8)

#define FAR_H 86
#define MID_H 68
#define TREE_W 40
#define TREE_H 52
#define MAX_TREE_SLOTS 4

static u16 *g_skyVram  = NULL; /* VRAM A — BG3 (prioridad 3, 0 CPU/frame!) */
static u16 *g_mainVram = NULL; /* VRAM B — BG2 (prioridad 2, transparente=0) */
static u16 *g_subFb    = NULL; /* VRAM C — Sub pantalla tactil */

/* Backbuffer y capas pre-renderizadas */
static u16 g_mainFb[DS_W * DS_H];
static u16 g_farBuf[DS_W * FAR_H];
static u16 g_midBuf[DS_W * MID_H];
static int g_farMinY = 0, g_farSolidY = FAR_H;
static int g_midMinY = 0, g_midSolidY = MID_H;
static u16 g_trees[MAX_TREE_SLOTS][TREE_W * TREE_H];

/* Sprites pre-horneados (0 switch/char por pixel en cada frame!) */
static u16 g_sprPlayerIdle[22 * 28];
static u16 g_sprPlayerWalk[22 * 28];
static u16 g_sprPlayerJump[22 * 28];
static u16 g_sprSnake0[22 * 12];
static u16 g_sprSnake1[22 * 12];
static u16 g_sprSnakeCoil[22 * 12];
static u16 g_sprWorm0[22 * 10];
static u16 g_sprWorm1[22 * 10];
static u16 g_sprBird0[18 * 11];
static u16 g_sprBird1[18 * 11];
static u16 g_sprSack[14 * 16];
static u16 g_sprSackOpen[14 * 16];
static u16 g_sprCherry[8 * 9];
static int g_spritesBaked = 0;

static int g_cachedWorld = -1;
static int g_cachedStage = -1;
static u32 g_lastHudHash = 0xFFFFFFFFu;
static int g_hudInit = 0;

/* Tabla seno entera de 64 entradas (-128..128) — cero sinf() por frame */
static const int8_t SINTAB[64] = {
   0,  13,  25,  37,  49,  60,  71,  81,  91,  99, 106, 113, 118, 123, 126, 127,
 127, 127, 126, 123, 118, 113, 106,  99,  91,  81,  71,  60,  49,  37,  25,  13,
   0, -13, -25, -37, -49, -60, -71, -81, -91, -99,-106,-113,-118,-123,-126,-127,
-127,-127,-126,-123,-118,-113,-106, -99, -91, -81, -71, -60, -49, -37, -25, -13
};

/* --- Color RGB15 opaco (BIT 15 = 1; 0x0000 = transparente en hardware DS) --- */
static inline u16 ci_rgb(int r, int g, int b) {
  if (r < 0) r = 0; else if (r > 255) r = 255;
  if (g < 0) g = 0; else if (g > 255) g = 255;
  if (b < 0) b = 0; else if (b > 255) b = 255;
  return (u16)(RGB15(r >> 3, g >> 3, b >> 3) | BIT(15));
}

static inline u16 hex16(u32 c) {
  return ci_rgb((int)((c >> 16) & 0xFF), (int)((c >> 8) & 0xFF), (int)(c & 0xFF));
}

static inline u16 lerp_hex(u32 a, u32 b, float t) {
  if (t <= 0.0f) return hex16(a);
  if (t >= 1.0f) return hex16(b);
  int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
  int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
  return ci_rgb(ar + (int)((br - ar) * t), ag + (int)((bg - ag) * t), ab + (int)((bb - ab) * t));
}

static inline u16 blend16(u16 dst, u16 src, int alpha256) {
  int dr = (dst & 0x1F) << 3, dg = ((dst >> 5) & 0x1F) << 3, db = ((dst >> 10) & 0x1F) << 3;
  int sr = (src & 0x1F) << 3, sg = ((src >> 5) & 0x1F) << 3, sb = ((src >> 10) & 0x1F) << 3;
  int inv = 256 - alpha256;
  return ci_rgb((dr * inv + sr * alpha256) >> 8,
                (dg * inv + sg * alpha256) >> 8,
                (db * inv + sb * alpha256) >> 8);
}

static inline u16 blend_hex(u16 dst, u32 srcHex, int alpha256) {
  return blend16(dst, hex16(srcHex), alpha256);
}

static inline void put_px(u16 *buf, int bw, int bh, int x, int y, u16 col) {
  if ((unsigned)x < (unsigned)bw && (unsigned)y < (unsigned)bh) buf[y * bw + x] = col;
}

/* Relleno rapido de 2 pixeles por escritura (u32) */
static void fill_rect(u16 *buf, int bw, int bh, int x, int y, int w, int h, u16 col) {
  if (w <= 0 || h <= 0) return;
  int x1 = x < 0 ? 0 : x;
  int y1 = y < 0 ? 0 : y;
  int x2 = (x + w) > bw ? bw : (x + w);
  int y2 = (y + h) > bh ? bh : (y + h);
  if (x1 >= x2 || y1 >= y2) return;
  u32 pair = (u32)col | ((u32)col << 16);
  for (int yy = y1; yy < y2; yy++) {
    u16 *p = buf + yy * bw + x1;
    int cnt = x2 - x1;
    if ((uintptr_t)p & 2) {
      *p++ = col;
      cnt--;
    }
    u32 *p32 = (u32 *)p;
    int n32 = cnt >> 1;
    while (n32 >= 4) {
      p32[0] = pair; p32[1] = pair; p32[2] = pair; p32[3] = pair;
      p32 += 4; n32 -= 4;
    }
    while (n32--) *p32++ = pair;
    if (cnt & 1) *((u16 *)p32) = col;
  }
}

/* Translucido ultra-rapido por tramado (cero lecturas ni multiplicaciones!) */
static void fill_rect_dither(u16 *buf, int x, int y, int w, int h, u16 col) {
  if (w <= 0 || h <= 0) return;
  int x1 = x < 0 ? 0 : x;
  int y1 = y < 0 ? 0 : y;
  int x2 = (x + w) > DS_W ? DS_W : (x + w);
  int y2 = (y + h) > DS_H ? DS_H : (y + h);
  for (int yy = y1; yy < y2; yy++) {
    u16 *row = buf + yy * DS_W;
    int startX = x1 + ((x1 ^ yy) & 1);
    for (int xx = startX; xx < x2; xx += 2) {
      row[xx] = col;
    }
  }
}

/* PRNG determinista (solo usado en pre-render de nivel) */
static u32 rng_next(u32 *s) {
  *s = (*s) * 1664525u + 1013904223u;
  return *s;
}
static float rng_f(u32 *s) {
  return (float)(rng_next(s) & 0xFFFFu) / 65536.0f;
}

/* --- Paletas artisticas oficiales de los 10 mundos (espejo de js/scenery.js) --- */
typedef struct {
  u32 sky[4];
  u32 cloud[3];
  u32 orbCol, orbGlow;
  int orbX, orbY, orbR, isMoon, hasBolt;
  int lightDir;
  u32 far[3];
  u32 mid[3];
  u32 nearCol;
  u32 fogCol;
  int fogAlpha;
  u32 grass, grassHi, grassDk, dirt, dirtDk, dirtLit, pebble;
  u8  species[4];
} WorldArt;

static const WorldArt WORLD_ART[10] = {
  {{0x2B7EC9,0x5EAEE0,0xA6D8E8,0xF3F0C8},{0xFFFFFF,0xE1F0F5,0x9DC2D6},0xFFF7C2,0xFFE88C, 62,28,11,0,0,-1,{0x4D857B,0x315C58,0x74AD99},{0x3D7A3F,0x234F29,0x69B04D},0x2F612C,0xEEF6D6,96,0x559C34,0x82D14F,0x2F6921,0x6B4223,0x452812,0x8A5A32,0x997352,{0,3,2,1}},
  {{0x2E6DB5,0x65A4D6,0xB8DCE0,0xFAE0AE},{0xFFFAF0,0xEBDCB9,0xB0A290},0xFFE99E,0xFFD478,194,32,11,0,0, 1,{0x5C7F7C,0x3E595A,0x92AFA1},{0x587D41,0x355227,0x89AD57},0x47632D,0xFCE4B4,86,0x6FA83C,0xA3D95B,0x3E6B24,0x704726,0x4A2C16,0x916136,0xA8845E,{0,1,3,0}},
  {{0x3C6F8C,0x6E9EB5,0xB2CED4,0xEBD7B0},{0xF2F5F7,0xCBD6DC,0x8A9BA6},0xFFF0BF,0xFAE09B,128,26,10,0,0,-1,{0x4E6973,0x32464F,0x7A959E},{0x4A6949,0x2C442F,0x709160},0x384D35,0xE0DECE,82,0x5B7D48,0x83AB65,0x354D2B,0x594032,0x38261D,0x785946,0x8C7B6E,{0,2,1,0}},
  {{0x2C4A6B,0x547C9C,0x95B5C9,0xDDE8ED},{0xF0F4F7,0xC4D4DE,0x7B92A3},0xF7F3DA,0xE0EEFF, 76,30,10,0,0,-1,{0x3F5569,0x243442,0x6C879E},{0x344D47,0x1C2E2A,0x567567},0x263B36,0xD4E4F0,110,0x456E5B,0x6FA185,0x274236,0x4D3C34,0x2F231E,0x6E584D,0x7F8A94,{2,0,3,2}},
  {{0x19667A,0x3A9AA8,0x7BD1CC,0xD8F2DC},{0xF0FFFC,0xBDE3DE,0x72ADAA},0xFFFBD1,0xB4FAEB, 98,25,11,0,0,-1,{0x295C63,0x15363D,0x4F9491},{0x205947,0x10332B,0x45946E},0x194735,0xB8F2EA,100,0x3F9456,0x72CC7E,0x215E34,0x4A3D32,0x2D241C,0x6E5B4A,0x6E8E94,{3,1,0,2}},
  {{0x06091A,0x101836,0x1F2E57,0x3D4E73},{0x425478,0x2B3757,0x161E33},0xF6F2D8,0xC4D6FF,196,30,14,1,0, 1,{0x17223D,0x0B1121,0x31446E},{0x142B2E,0x091517,0x2D5753},0x102124,0x5676A0,70,0x234D41,0x3E7D68,0x122923,0x262030,0x15111C,0x3B3347,0x59526B,{1,2,0,1}},
  {{0x2C5273,0x58829E,0x99BAC4,0xE3EEF0},{0xF5FAFC,0xCBDCE3,0x8EA7B5},0xFFFBE6,0xDCF2FA,172,27,10,0,0, 1,{0x496780,0x2A4154,0x7B9EB8},{0x3D636E,0x223B42,0x6D99A1},0x2F4F4D,0xE0EEF5,128,0x528278,0x82B8A9,0x2E4F49,0x524E48,0x33302C,0x736E66,0x949DA1,{0,2,3,0}},
  {{0x292022,0x5C3E36,0x996045,0xE09F5E},{0x6E5754,0x4A3938,0x2B2021},0xFFD38A,0xFFAA54, 52,41,11,0,0,-1,{0x3D3033,0x21191B,0x6B5255},{0x4A342A,0x291C16,0x7A5642},0x362823,0xE0A26C,74,0x66503D,0x8F7255,0x3B2C20,0x362E2E,0x1F1A1A,0x544745,0x786A62,{0,1,0,1}},
  {{0x0B111C,0x1A283B,0x2F4459,0x5C7182},{0x3D5163,0x263545,0x141E29},0xE0FBFC,0x72EFDD,190,26, 0,0,1, 1,{0x1D2B3A,0x0E161F,0x3E556E},{0x1B3033,0x0C181A,0x36595C},0x142426,0x84A8BC,80,0x2A544B,0x4A8577,0x162E29,0x2A262E,0x17151A,0x423C47,0x5F6D75,{3,0,2,3}},
  {{0x1F183D,0x6E2C4E,0xC9533A,0xFAC45A},{0xFFE0B5,0xD98B6C,0x7D4558},0xFFF0B3,0xFFB45A,130,66,17,0,0, 0,{0x4D2B47,0x2B1629,0x94495A},{0x403B30,0x221F19,0x7A6642},0x2D3B21,0xFFC27A,92,0x659433,0x99CC4D,0x38541A,0x59341A,0x381E0E,0x804D29,0xA1754C,{0,3,1,2}},
};

/* --- Fuentes bitmap --- */
static const u8 FONT5X7[36][7] = {
  {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
  {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},{0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
  {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
  {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},{0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
  {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
  {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
  {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},{0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
  {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
  {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},{0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
  {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},{0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
  {0x11,0x12,0x14,0x18,0x14,0x12,0x11},{0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
  {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},{0x11,0x11,0x19,0x15,0x13,0x11,0x11},
  {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
  {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
  {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},{0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
  {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},{0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
  {0x11,0x11,0x11,0x15,0x15,0x1B,0x11},{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
  {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
};

static const u8 FONT3X5[27][5] = {
  {0x2,0x5,0x7,0x5,0x5},{0x6,0x5,0x6,0x5,0x6},{0x3,0x4,0x4,0x4,0x3},{0x6,0x5,0x5,0x5,0x6},
  {0x7,0x4,0x6,0x4,0x7},{0x7,0x4,0x6,0x4,0x4},{0x3,0x4,0x5,0x5,0x3},{0x5,0x5,0x7,0x5,0x5},
  {0x7,0x2,0x2,0x2,0x7},{0x1,0x1,0x1,0x5,0x2},{0x5,0x5,0x6,0x5,0x5},{0x4,0x4,0x4,0x4,0x7},
  {0x5,0x7,0x7,0x5,0x5},{0x6,0x5,0x5,0x5,0x5},{0x2,0x5,0x5,0x5,0x2},{0x6,0x5,0x6,0x4,0x4},
  {0x2,0x5,0x5,0x7,0x3},{0x6,0x5,0x6,0x5,0x5},{0x3,0x4,0x2,0x1,0x6},{0x7,0x2,0x2,0x2,0x2},
  {0x5,0x5,0x5,0x5,0x7},{0x5,0x5,0x5,0x2,0x2},{0x5,0x5,0x7,0x7,0x5},{0x5,0x5,0x2,0x5,0x5},
  {0x5,0x5,0x2,0x2,0x2},{0x7,0x1,0x2,0x4,0x7},{0x0,0x0,0x0,0x0,0x0},
};

static char map_utf8_ascii(const char **ps) {
  unsigned char c = (unsigned char)**ps;
  (*ps)++;
  if (c == 0xC3 && **ps) {
    unsigned char c2 = (unsigned char)**ps;
    (*ps)++;
    switch (c2) {
      case 0x81: case 0xA1: return 'A';
      case 0x89: case 0xA9: return 'E';
      case 0x8D: case 0xAD: return 'I';
      case 0x93: case 0xB3: return 'O';
      case 0x9A: case 0xBA: return 'U';
      case 0x91: case 0xB1: return 'N';
      default: return ' ';
    }
  }
  return (char)c;
}

static int glyph_idx(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
  if (c >= 'a' && c <= 'z') return 10 + (c - 'a');
  return -1;
}

static void draw_char_buf(u16 *buf, int bw, int bh, int x, int y, char c, u16 col, int scale) {
  if (c == ':') { fill_rect(buf, bw, bh, x + scale, y + scale * 2, scale, scale, col); fill_rect(buf, bw, bh, x + scale, y + scale * 4, scale, scale, col); return; }
  if (c == '-') { fill_rect(buf, bw, bh, x, y + scale * 3, scale * 4, scale, col); return; }
  if (c == '<') { for (int r = 0; r < 7; r++) fill_rect(buf, bw, bh, x + ((r <= 3) ? (3 - r) : (r - 3)) * scale, y + r * scale, scale * 2, scale, col); return; }
  if (c == '>') { for (int r = 0; r < 7; r++) fill_rect(buf, bw, bh, x + ((r <= 3) ? r : (6 - r)) * scale, y + r * scale, scale * 2, scale, col); return; }
  if (c == '.') { fill_rect(buf, bw, bh, x + scale, y + scale * 6, scale, scale, col); return; }
  int idx = glyph_idx(c);
  if (idx < 0) return;
  for (int r = 0; r < 7; r++) {
    u8 bits = FONT5X7[idx][r];
    for (int k = 0; k < 5; k++) {
      if (bits & (1 << (4 - k))) fill_rect(buf, bw, bh, x + k * scale, y + r * scale, scale, scale, col);
    }
  }
}

static void draw_text_buf(u16 *buf, int bw, int bh, int x, int y, const char *s, u16 col, int scale) {
  int cx = x;
  while (*s) { draw_char_buf(buf, bw, bh, cx, y, map_utf8_ascii(&s), col, scale); cx += 6 * scale; }
}

static void draw_mini_text(u16 *buf, int x, int y, const char *s, u16 col) {
  int cx = x;
  while (*s && cx < DS_W - 3) {
    char c = map_utf8_ascii(&s);
    int idx = 26;
    if (c >= 'A' && c <= 'Z') idx = c - 'A';
    else if (c >= 'a' && c <= 'z') idx = c - 'a';
    else if (c == ' ') { cx += 3; continue; }
    else continue;
    for (int r = 0; r < 5; r++) {
      u8 b = FONT3X5[idx][r];
      for (int k = 0; k < 3; k++) {
        if (b & (1 << (2 - k))) put_px(buf, DS_W, DS_H, cx + k, y + r, col);
      }
    }
    cx += 4;
  }
}

/* --- Definicion ASCII de sprites (se hornean 1 sola vez en render_nds_init) --- */
static u16 player_pal(char c) {
  switch (c) {
    case 'H': return hex16(0xF0D386); case 'h': return hex16(0xC79B4B); case 'o': return hex16(0x7D5822);
    case 'R': return hex16(0xD63B2F); case 'r': return hex16(0xE03131); case 'g': return hex16(0x94D446);
    case 'K': return hex16(0x221512); case 'k': return hex16(0x4A2C22); case 'S': return hex16(0xDFA178);
    case 's': return hex16(0xB87A56); case 'W': return hex16(0xF7F1E6); case 'w': return hex16(0xD4C8B6);
    case 'A': return hex16(0xF5EAD6); case 'D': return hex16(0x336699); case 'd': return hex16(0x21456B);
    case 'n': return hex16(0x152B44); case 'B': return hex16(0xD19B58); case 'b': return hex16(0x8C5C2A);
    case 'p': return hex16(0x593718); case 'T': return hex16(0x5E361E); case 't': return hex16(0x2E190D);
    default: return 0;
  }
}
static u16 snake_pal(char c) {
  switch (c) {
    case 'X': return hex16(0x173314); case 'G': return hex16(0x3C9E35); case 'L': return hex16(0x79D448);
    case 'D': return hex16(0x246624); case 'Y': return hex16(0xE8DF7A); case 'E': return hex16(0xFFF3A1);
    case 'K': return hex16(0x121212); case 'R': return hex16(0xE03131);
    default: return 0;
  }
}
static u16 worm_pal(char c) {
  switch (c) {
    case 'O': return hex16(0x3B3532); case 'W': return hex16(0xFAF7F0); case 'C': return hex16(0xFFFFFF);
    case 'S': return hex16(0xD4CBC1); case 'E': return hex16(0x1F1918); case 'P': return hex16(0xD9B1A3);
    default: return 0;
  }
}
static u16 bird_pal(char c) {
  switch (c) {
    case 'O': return hex16(0x1F1512); case 'B': return hex16(0x2D6A9F); case 'L': return hex16(0x63B3ED);
    case 'D': return hex16(0x1A4266); case 'Y': return hex16(0xF5B025); case 'R': return hex16(0xE03124);
    case 'W': return hex16(0xFFF8EB);
    default: return 0;
  }
}
static u16 sack_pal(char c) {
  switch (c) {
    case 'X': return hex16(0x4E3219); case 'B': return hex16(0xE6C792); case 'b': return hex16(0xCC9F62);
    case 's': return hex16(0xA67B43); case 'T': return hex16(0x8C5E2A); case 'G': return hex16(0x52B038);
    case 'g': return hex16(0x2F7021); case 'R': return hex16(0xE03124); case 'W': return hex16(0xFFF0EB);
    default: return 0;
  }
}
static u16 cherry_pal(char c) {
  switch (c) {
    case 'G': return hex16(0x6DB33F); case 'g': return hex16(0x3D7522); case 's': return hex16(0x593718);
    case 'R': return hex16(0xE03124); case 'r': return hex16(0x991A12); case 'W': return hex16(0xFFC9C4);
    default: return 0;
  }
}

static void bake_sprite(u16 *dst, const char *const *rows, int sw, int sh, u16 (*pal)(char)) {
  for (int r = 0; r < sh; r++) {
    const char *row = rows[r];
    u16 *out = dst + r * sw;
    for (int c = 0; c < sw; c++) {
      char ch = row[c];
      out[c] = (ch == '.' || ch == ' ') ? 0 : pal(ch);
    }
  }
}

static void bake_all_sprites(void) {
  if (g_spritesBaked) return;
  g_spritesBaked = 1;

  static const char *const P_IDLE[28] = {
    "......................",".......oooooo.........","......oHHHHHHo........",".....oHHHHHHHHo.......",
    ".....oRRRRRRRRo.......","...ooHHHHHHHHHHoo.....","..ohhhhhhhhhhhhhho....","...oooKKKKKKSSKoo.....",
    ".....KKKKKSSSSSSK.....",".....KKkKKSSSSKSS.....","....KKkKKsSSSSSS......","....KKk...sSSSs.......",
    "...KKk..wWWWWWWw......","...kK..AWWWWWWWw......","..pbb..AWWWWWWWw......",".prgrbpAWWWWwWWw......",
    ".pBBBBbpwWWWWww.......",".pbBbBbpDDDDDDDD......",".pBBBBbpDDDDdDDD......",".pbBbBbpDDDddDDD......",
    "..pppp.nDDddDDDDn.....",".......nDDdDDDDdn.....","........nDDDDddn......",".........T...T........",
    ".........T...T........",".........TT..TT.......","........tTT.tTT.......","......................",
  };
  static const char *const P_WALK[28] = {
    "......................",".......oooooo.........","......oHHHHHHo........",".....oHHHHHHHHo.......",
    ".....oRRRRRRRRo.......","...ooHHHHHHHHHHoo.....","..ohhhhhhhhhhhhhho....","...oooKKKKKKSSKoo.....",
    ".....KKKKKSSSSSSK.....",".....KKkKKSSSSKSS.....","....KKkKKsSSSSSS......","...KKk....sSSSs.......",
    "..KKk...wWWWWWWw......","..kK...AWWWWWWWw......","..pbb..AWWWWWWWw......",".prgrbpAWWWWwWWw......",
    ".pBBBBbpwWWWWww.......",".pbBbBbpDDDDDDDD......",".pBBBBbpDDDDdDDDn.....",".pbBbBbnDDDddDDDn.....",
    "..pppp.nDDddDDDDn.....",".......nDDdDDDDn......","......nDDd..dDDn......","......TT......TT......",
    ".....TT........TT.....",".....tTT......tTT.....","......................","......................",
  };
  static const char *const P_JUMP[28] = {
    ".......oooooo.........","......oHHHHHHo........",".....oHHHHHHHHo.......",".....oRRRRRRRRo.......",
    "...ooHHHHHHHHHHoo.....","..ohhhhhhhhhhhhhho....","...oooKKKKKKSSKoo.....",".....KKKKKSSSSSSK.....",
    ".....KKkKKSSSSKSS.....","...KKkKKsSSSSSSS......","..KKk.....sSSSs.......",".KKk...wWWWWWWwW......",
    "..kK..AWWWWWWWw.......","..pbb.AWWWWWWWw.......",".prgrbpAWWWwWWw.......",".pBBBBbpwWWWWww.......",
    ".pbBbBbpDDDDDDDD......",".pBBBBbpDDDDdDDDn.....",".pbBbBbnDDDddDDDn.....","..pppp.nDDddDDDDn.....",
    "......nDDd..dDDDn.....","......nDd....nDDn.....","......TT......TT......",".....tTT......tT......",
    "......................","......................","......................","......................",
  };
  static const char *const SN0[12] = {
    "..............XXXXX...",".............XLGGGLX..","............XGGKEKGGX.","............XGGGGGGGRR",
    "....XXXXX...XGGYGGXX..","..XXLGGGLXXXXGGDGGX...",".XGGDGGGDGGGLGGGGGX...","XGLGGDDGGGLGGGDDGGX...",
    "XXYYXXYYYYXXYYYYXX....","..XX..XXXX..XXXX......","......................","......................",
  };
  static const char *const SN1[12] = {
    "..............XXXXX...",".............XLGGGLX..","............XGGKEKGGX.","............XGGGGGGGR.",
    "...XXXXX....XGGYGGXX..",".XXLGGGLXXXXXGGDGGX...","XGGDGGGGDGGGLGGGGGX...","XGLGGGDDGGGLGGDDGGX...",
    ".XYYYYXXYYYYXXYYYXX...","..XXXX..XXXX..XXX.....","......................","......................",
  };
  static const char *const SNC[12] = {
    "......................","......................","......XXXXXXXXXX......","....XXLGGDGGGLGGXX....",
    "...XGGDGGGGGDGGKGGX...","..XGLGGXXXXXXGGDKGGX..",".XGGDGGXYYYYXGGDGGX...",".XGLGGGLGGGGGLGGDGGX..",
    "..XXGGGDDGGGGGDDGXX...","...XXXXXXXXXXXXXXX....","......................","......................",
  };
  static const char *const WM0[10] = {
    "...O..O..O..O..O......","..OCOOWOOWOOWOOWOO....",".OWCWWWWCWWWWCWWCWO...",".OWWWWWWWWWWWWWEWWO...",
    "OOWWSWWWSWWWSWWWPWO...","OWWWSSWWSSWWSSWWSSO...",".OPO.OPO.OPO.OPO.OO...","..O...O...O...O.......",
    "......................","......................",
  };
  static const char *const WM1[10] = {
    "......O..O..O.........","....OWCWOOWCWOO.......","..OOWWWWWWWWWWWOO.....",".OCWWWWWCWWWWCWCWO....",
    ".OWWWWWWWWWWWWWEWWO...","OWWSSWWSSWWSSWWWPWO...",".OOWSOOWSOOWSOOWSSO...","..OPO.OO..OO..OPO.....",
    "......................","......................",
  };
  static const char *const BD0[11] = {
    "....OOOO..........","...OLLLLOO........","..OLBBBBBLOO......","...ODDBBBBBBOOO...",
    "....OBBBBRRBWOOY..","..OOBBBBBBBBBOYYY.",".OLDBBBBBBBBROOY..","OOBBBBBBBBBBOO....",
    "..OOOOOOOOOOO.....","....O...O.........","..................",
  };
  static const char *const BD1[11] = {
    "..................","..................",".......OOOOO......",".....OOBBBBBBOO...",
    "..OOOBBBBRRBWOOY..",".OLDBBBBBBBBBOYYY.","OOBBBBBBBBBBROOY..","..OOOBBBBBBBBOO...",
    "...OLLLLBBOOO.....","..OLLDDLOO........","...OOOOO..........",
  };
  static const char *const SK[16] = {
    "...XX.XX.XX...","..XBBXBBXBBX..","...XTTTTTTX...","..XBBBBBBBBX..",
    ".XBBBBBBbBBbX.","XBBBgGGBbGGbBX","XBBbGgGRWGGbsX","XBBbbGGRRggbsX",
    "XBBbBBBrrbbbsX","XBBbsBBBBbbbsX","XBBbXXsXXsXXsX","XBBbsbXbsbXbsX",
    "XBBbXXsXXsXXsX",".XbbssbbbbssX.","..XssssssssX..","...XXXXXXXX...",
  };
  /* Saco roto/abierto mostrando el interior oscuro y solapas de yute */
  static const char *const SKO[16] = {
    "XX..........XX","XBX........XBX","XBbX.XXXX.XbBX","XbbX.XssX.XbbX",
    ".X..XssssX..X.","...XssXXssX...","..XssX..XssX..",".XbbX....XbbX.",
    ".XbsX....XsbX.","XBBs......sBBX","XbbX.XssX.XbbX","XbsX......XsbX",
    ".XX...XX...XX.","..............","..............","..............",
  };
  static const char *const CH[9] = {
    "....ggG.","...gGGG.","...s....","..sRR...",".RWRrR..",".RRRRrR.","..rRRRr.","...rrr..","........",
  };

  bake_sprite(g_sprPlayerIdle, P_IDLE, 22, 28, player_pal);
  bake_sprite(g_sprPlayerWalk, P_WALK, 22, 28, player_pal);
  bake_sprite(g_sprPlayerJump, P_JUMP, 22, 28, player_pal);
  bake_sprite(g_sprSnake0, SN0, 22, 12, snake_pal);
  bake_sprite(g_sprSnake1, SN1, 22, 12, snake_pal);
  bake_sprite(g_sprSnakeCoil, SNC, 22, 12, snake_pal);
  bake_sprite(g_sprWorm0, WM0, 22, 10, worm_pal);
  bake_sprite(g_sprWorm1, WM1, 22, 10, worm_pal);
  bake_sprite(g_sprBird0, BD0, 18, 11, bird_pal);
  bake_sprite(g_sprBird1, BD1, 18, 11, bird_pal);
  bake_sprite(g_sprSack, SK, 14, 16, sack_pal);
  bake_sprite(g_sprSackOpen, SKO, 14, 16, sack_pal);
  bake_sprite(g_sprCherry, CH, 8, 9, cherry_pal);
}

/* Blit rapido de sprite pre-horneado (sin switch ni bounds check si cabe entero) */
static void blit_spr(u16 *dst, const u16 *src, int sw, int sh, int dx, int dy, int flipX) {
  if (dx >= DS_W || dy >= DS_H || dx + sw <= 0 || dy + sh <= 0) return;
  if (!flipX && dx >= 0 && dy >= 0 && dx + sw <= DS_W && dy + sh <= DS_H) {
    for (int y = 0; y < sh; y++) {
      const u16 *sr = src + y * sw;
      u16 *dr = dst + (dy + y) * DS_W + dx;
      for (int x = 0; x < sw; x++) {
        u16 p = sr[x];
        if (p) dr[x] = p;
      }
    }
    return;
  }
  int yStart = dy < 0 ? -dy : 0;
  int yEnd   = (dy + sh > DS_H) ? (DS_H - dy) : sh;
  int xStart = dx < 0 ? -dx : 0;
  int xEnd   = (dx + sw > DS_W) ? (DS_W - dx) : sw;
  for (int y = yStart; y < yEnd; y++) {
    const u16 *sr = src + y * sw;
    u16 *dr = dst + (dy + y) * DS_W + dx;
    if (!flipX) {
      for (int x = xStart; x < xEnd; x++) {
        u16 p = sr[x];
        if (p) dr[x] = p;
      }
    } else {
      for (int x = xStart; x < xEnd; x++) {
        u16 p = sr[sw - 1 - x];
        if (p) dr[x] = p;
      }
    }
  }
}

static void blit_spr_giant(u16 *dst, const u16 *src, int sw, int sh, int dx, int dy, int dw, int dh, int flipX) {
  for (int yy = 0; yy < dh; yy++) {
    int ty = dy + yy;
    if ((unsigned)ty >= DS_H) continue;
    const u16 *sr = src + ((yy * sh) / dh) * sw;
    u16 *dr = dst + ty * DS_W;
    for (int xx = 0; xx < dw; xx++) {
      int tx = dx + xx;
      if ((unsigned)tx >= DS_W) continue;
      int sc = (xx * sw) / dw;
      if (flipX) sc = sw - 1 - sc;
      u16 p = sr[sc];
      if (p) dr[tx] = p;
    }
  }
}

static void blit_heart(u16 *buf, int x, int y, int full) {
  static const char *const H[10] = {
    "..XX...XX..",".XRRX.XRRX.","XWRRRRRRRRX","XWRRRRRRRrX","XRRRRRRRRrX",
    ".XRRRRRRrX.","..XRRRRrX..","...XRrrX...","....XrX....",".....X.....",
  };
  u16 cOut = full ? hex16(0x590D16) : hex16(0x21150F);
  u16 cMid = full ? hex16(0xE63946) : hex16(0x4F392E);
  u16 cDrk = full ? hex16(0xA4161A) : hex16(0x382720);
  u16 cHi  = full ? hex16(0xFFB3BA) : hex16(0x6B5044);
  for (int r = 0; r < 10; r++) {
    for (int k = 0; k < 11; k++) {
      char ch = H[r][k];
      if (ch == '.') continue;
      put_px(buf, DS_W, DS_H, x + k, y + r,
             (ch == 'X') ? cOut : (ch == 'W') ? cHi : (ch == 'r') ? cDrk : cMid);
    }
  }
}

/* --- Pre-render de flora venezolana organica (1 sola vez por nivel) --- */
static void leaf_cluster(u16 *buf, int bw, int bh, int cx, int cy, int rx, int ry,
                         u32 dk, u32 md, u32 lt, u32 hi) {
  u16 cDk = hex16(dk), cMd = hex16(md), cLt = hex16(lt), cHi = hex16(hi);
  for (int y = cy - ry; y <= cy + ry; y++) {
    float ny = (float)(y - cy) / (float)ry;
    for (int x = cx - rx; x <= cx + rx; x++) {
      float nx = (float)(x - cx) / (float)rx;
      float d2 = nx * nx + ny * ny;
      if (d2 > 1.0f) continue;
      if (d2 > 0.92f + sinf(x * 0.7f + y * 0.9f) * 0.14f) continue;
      u16 col = cMd;
      if (ny < -0.35f && nx < 0.35f && d2 < 0.72f) col = cHi;
      else if (ny < 0.05f && nx < 0.2f) col = cLt;
      else if (ny > 0.32f || nx > 0.48f || d2 > 0.76f) col = cDk;
      put_px(buf, bw, bh, x, y, col);
    }
  }
}

static void build_tree_sprite(u16 *buf, int species, u32 seed) {
  memset(buf, 0, TREE_W * TREE_H * sizeof(u16));
  int cx = TREE_W / 2;
  u32 s = seed;
  if (species == 0) {
    fill_rect(buf, TREE_W, TREE_H, cx - 2, TREE_H - 18, 4, 18, hex16(0x452916));
    fill_rect(buf, TREE_W, TREE_H, cx - 1, TREE_H - 18, 2, 18, hex16(0x75482A));
    leaf_cluster(buf, TREE_W, TREE_H, cx, TREE_H - 22, 13, 10, 0x184217, 0x2E7328, 0x5EA83B, 0x92D156);
    leaf_cluster(buf, TREE_W, TREE_H, cx - 8, TREE_H - 19, 8, 7, 0x184217, 0x2E7328, 0x5EA83B, 0x86C74C);
    leaf_cluster(buf, TREE_W, TREE_H, cx + 8, TREE_H - 19, 8, 7, 0x184217, 0x286622, 0x509432, 0x78B842);
    leaf_cluster(buf, TREE_W, TREE_H, cx, TREE_H - 30, 10, 7, 0x1E521B, 0x398A30, 0x6CBA45, 0xA3E067);
    for (int i = 0; i < 16; i++) {
      float ang = rng_f(&s) * 6.283f;
      float dist = rng_f(&s) * 11.0f;
      int rx = cx + (int)(cosf(ang) * dist);
      int ry = TREE_H - 24 + (int)(sinf(ang) * dist * 0.7f);
      int red = rng_f(&s) > 0.25f;
      fill_rect(buf, TREE_W, TREE_H, rx, ry, 2, 2, hex16(red ? 0xE63946 : 0xA3D94C));
      if (red) put_px(buf, TREE_W, TREE_H, rx, ry, hex16(0xFFA8A3));
    }
  } else if (species == 1) {
    fill_rect(buf, TREE_W, TREE_H, cx - 3, TREE_H - 26, 6, 26, hex16(0x4A2E1B));
    fill_rect(buf, TREE_W, TREE_H, cx - 1, TREE_H - 26, 2, 26, hex16(0x784E32));
    leaf_cluster(buf, TREE_W, TREE_H, cx - 7, TREE_H - 31, 11, 9, 0x1B4A23, 0x307834, 0x59AD44, 0x8CD45E);
    leaf_cluster(buf, TREE_W, TREE_H, cx + 7, TREE_H - 30, 10, 8, 0x1B4A23, 0x2B6B2E, 0x4E993C, 0x7EC251);
    leaf_cluster(buf, TREE_W, TREE_H, cx, TREE_H - 38, 10, 7, 0x215928, 0x3B8A3A, 0x67BA4A, 0x9AE06E);
    fill_rect(buf, TREE_W, TREE_H, cx - 5, TREE_H - 17, 3, 5, hex16(0xE89B2D));
    put_px(buf, TREE_W, TREE_H, cx - 4, TREE_H - 16, hex16(0xFFE066));
    fill_rect(buf, TREE_W, TREE_H, cx + 2, TREE_H - 13, 3, 5, hex16(0xC95B24));
    put_px(buf, TREE_W, TREE_H, cx + 3, TREE_H - 12, hex16(0xF59F47));
  } else if (species == 2) {
    fill_rect(buf, TREE_W, TREE_H, cx - 3, TREE_H - 28, 6, 28, hex16(0x52341F));
    fill_rect(buf, TREE_W, TREE_H, cx - 1, TREE_H - 28, 2, 28, hex16(0x825737));
    leaf_cluster(buf, TREE_W, TREE_H, cx, TREE_H - 34, 15, 11, 0x163820, 0x265E33, 0x4B8F4C, 0x79BD6B);
    leaf_cluster(buf, TREE_W, TREE_H, cx - 9, TREE_H - 29, 9, 8, 0x163820, 0x245930, 0x458546, 0x70B362);
    leaf_cluster(buf, TREE_W, TREE_H, cx + 9, TREE_H - 29, 9, 8, 0x14331C, 0x204F2B, 0x3D783F, 0x629E56);
    leaf_cluster(buf, TREE_W, TREE_H, cx, TREE_H - 42, 10, 6, 0x1D4728, 0x2F703D, 0x56A354, 0x89CC76);
    for (int i = 0; i < 6; i++) {
      int ax = cx - 9 + (i * 4) + (i & 1);
      int ay = TREE_H - 28 - (i % 3) * 5;
      fill_rect(buf, TREE_W, TREE_H, ax, ay, 2, 3, hex16(0x2F4F24));
      put_px(buf, TREE_W, TREE_H, ax, ay + 1, hex16(0x70993D));
    }
  } else {
    fill_rect(buf, TREE_W, TREE_H, cx - 3, TREE_H - 24, 6, 24, hex16(0x3D6E2E));
    fill_rect(buf, TREE_W, TREE_H, cx - 1, TREE_H - 24, 2, 24, hex16(0x6BA346));
    for (int i = 0; i < 18; i++) {
      int dy = -(i >> 1) + (i * i) / 48;
      fill_rect(buf, TREE_W, TREE_H, cx - 2 - i, TREE_H - 24 + dy, 2, 4, hex16(i < 9 ? 0x5CA832 : 0x3B7A21));
      fill_rect(buf, TREE_W, TREE_H, cx + i, TREE_H - 24 + dy, 2, 4, hex16(i < 9 ? 0x76C944 : 0x4C942B));
      if (i < 12) {
        fill_rect(buf, TREE_W, TREE_H, cx - 1 - i, TREE_H - 29 - i / 3 + (i * i) / 55, 2, 3, hex16(0x8BE055));
        fill_rect(buf, TREE_W, TREE_H, cx + i, TREE_H - 29 - i / 3 + (i * i) / 55, 2, 3, hex16(0x68BA3A));
      }
    }
    fill_rect(buf, TREE_W, TREE_H, cx + 3, TREE_H - 20, 4, 8, hex16(0xF5CF3B));
    fill_rect(buf, TREE_W, TREE_H, cx + 4, TREE_H - 19, 2, 6, hex16(0xFFF099));
    fill_rect(buf, TREE_W, TREE_H, cx + 4, TREE_H - 12, 2, 3, hex16(0x7A2E4D));
  }
}

static void draw_cloud(u16 *buf, int cx, int cy, int w, int h, const u32 c[3]) {
  u16 cHi = hex16(c[0]), cMid = hex16(c[1]), cDk = hex16(c[2]);
  for (int i = 0; i < 4; i++) {
    int lx = cx - w / 3 + (i * w) / 5 + (i & 1) * 3;
    int ly = cy - ((i == 1 || i == 2) ? h / 3 : 0);
    int rx = w / 4 + ((i == 1) ? 4 : 0);
    int ry = h / 2 + ((i == 1) ? 2 : 0);
    for (int y = ly - ry; y <= cy + h / 2; y++) {
      for (int x = lx - rx; x <= lx + rx; x++) {
        float nx = (float)(x - lx) / (float)rx;
        float ny = (float)(y - ly) / (float)ry;
        if (nx * nx + ny * ny <= 1.0f) {
          put_px(buf, DS_W, DS_H, x, y, (y < ly - ry / 4) ? cHi : (y > cy + h / 6) ? cDk : cMid);
        }
      }
    }
  }
}

static void build_mtn_layer(u16 *buf, int h, float baseH, float amp1, float amp2, float amp3,
                            const u32 pal[3], u32 fogCol, int fogAlpha, int lightDir, u32 seed,
                            int *outMinY, int *outSolidY) {
  memset(buf, 0, DS_W * h * sizeof(u16));
  u16 cMid = hex16(pal[0]), cDk = hex16(pal[1]), cLt = hex16(pal[2]);
  u16 cFog = hex16(fogCol);
  float ph1 = (float)(seed & 0xFF) * 0.05f;
  float ph2 = (float)((seed >> 8) & 0xFF) * 0.09f;
  float heights[DS_W];
  int minY = h, maxTopY = 0;
  for (int x = 0; x < DS_W; x++) {
    float a = (float)x * (6.28318f / (float)DS_W);
    heights[x] = baseH + sinf(a * 2.0f + ph1) * amp1
                       + sinf(a * 5.0f + ph2) * amp2
                       + cosf(a * 9.0f + ph1) * amp3;
  }
  for (int x = 0; x < DS_W; x++) {
    int topY = h - (int)heights[x];
    if (topY < 2) topY = 2;
    if (topY < minY) minY = topY;
    if (topY > maxTopY) maxTopY = topY;
    float slope = heights[(x + 1) & 255] - heights[(x - 1) & 255];
    int lit = (lightDir < 0) ? (slope > 0.35f) : (lightDir > 0) ? (slope < -0.35f) : (fabsf(slope) < 0.8f);
    int shd = (lightDir < 0) ? (slope < -0.35f) : (lightDir > 0) ? (slope > 0.35f) : (fabsf(slope) > 1.8f);
    u16 baseCol = lit ? cLt : (shd ? cDk : cMid);
    for (int y = topY; y < h; y++) {
      int depth = y - topY;
      u16 col = baseCol;
      if (depth < 2 && lit) col = blend16(col, 0xFFFF, 60);
      if (depth > 14 && depth < 32 && ((x + y) & 3) == 0 && !lit) col = cDk;
      int fAmt = (fogAlpha * depth) / h;
      if (fAmt > fogAlpha) fAmt = fogAlpha;
      buf[y * DS_W + x] = blend16(col, cFog, fAmt);
    }
  }
  *outMinY = minY;
  *outSolidY = maxTopY + 1;
}

static void build_level_art(const LevelDef *lvl) {
  int w = (lvl->world >= 1 && lvl->world <= 10) ? lvl->world : 1;
  int st = 1;
  if (lvl->id && lvl->id[0]) {
    const char *dash = strchr(lvl->id, '-');
    if (dash && dash[1] >= '1' && dash[1] <= '4') st = dash[1] - '0';
  }
  if (w == g_cachedWorld && st == g_cachedStage) return;
  g_cachedWorld = w;
  g_cachedStage = st;

  const WorldArt *art = &WORLD_ART[w - 1];
  u32 seed = (u32)(w * 733 + st * 137);

  /* 1. Cielo directo en VRAM A (BG3) — 0 CPU y 0 DMA por frame! */
  static u16 skyTmp[DS_W * DS_H];
  for (int y = 0; y < DS_H; y++) {
    float p = (float)y / (float)(DS_H - 28);
    if (p > 1.0f) p = 1.0f;
    u16 col = (p < 0.33f) ? lerp_hex(art->sky[0], art->sky[1], p / 0.33f)
            : (p < 0.66f) ? lerp_hex(art->sky[1], art->sky[2], (p - 0.33f) / 0.33f)
            : lerp_hex(art->sky[2], art->sky[3], (p - 0.66f) / 0.34f);
    fill_rect(skyTmp, DS_W, DS_H, 0, y, DS_W, 1, col);
  }
  if (art->isMoon) {
    for (int i = 0; i < 42; i++) {
      put_px(skyTmp, DS_W, DS_H, (int)(rng_f(&seed) * DS_W), (int)(rng_f(&seed) * 95),
             (i & 3) == 0 ? hex16(0xFFF6C2) : hex16(0xC8DCFF));
    }
  }
  if (art->orbR > 0) {
    int gr = art->orbR + 14;
    for (int y = art->orbY - gr; y <= art->orbY + gr; y++) {
      for (int x = art->orbX - gr; x <= art->orbX + gr; x++) {
        if ((unsigned)x >= DS_W || (unsigned)y >= DS_H) continue;
        int dx = x - art->orbX, dy = y - art->orbY;
        int d2 = dx * dx + dy * dy;
        if (d2 <= art->orbR * art->orbR) skyTmp[y * DS_W + x] = hex16(art->orbCol);
        else if (d2 <= gr * gr) {
          float fall = 1.0f - sqrtf((float)(d2 - art->orbR * art->orbR)) / 15.0f;
          if (fall > 0.0f) skyTmp[y * DS_W + x] = blend_hex(skyTmp[y * DS_W + x], art->orbGlow, (int)(fall * 85));
        }
      }
    }
    if (art->isMoon) {
      fill_rect(skyTmp, DS_W, DS_H, art->orbX - 4, art->orbY - 2, 3, 3, hex16(0xCFC9A8));
      fill_rect(skyTmp, DS_W, DS_H, art->orbX + 2, art->orbY + 3, 4, 3, hex16(0xCFC9A8));
    }
  }
  if (art->hasBolt) {
    int bx = 178, by = 8;
    for (int i = 0; i < 12; i++) {
      int nx = bx + ((i & 1) == 0 ? -4 : 6), ny = by + 7;
      for (int t = 0; t <= 8; t++) {
        int px = bx + ((nx - bx) * t) / 8, py = by + ((ny - by) * t) / 8;
        put_px(skyTmp, DS_W, DS_H, px, py, hex16(0xE0FBFC));
        put_px(skyTmp, DS_W, DS_H, px + 1, py, hex16(0x72EFDD));
      }
      bx = nx; by = ny;
    }
  }
  draw_cloud(skyTmp, 44 + st * 9, 44, 46, 12, art->cloud);
  draw_cloud(skyTmp, 146 - st * 6, 32, 54, 14, art->cloud);
  draw_cloud(skyTmp, 218 - st * 5, 52, 42, 11, art->cloud);

  DC_FlushRange(skyTmp, DS_W * DS_H * sizeof(u16));
  dmaCopyWords(3, skyTmp, g_skyVram, DS_W * DS_H * sizeof(u16));

  /* 2. Montanas lejanas y lomas medias (con rango solido opaco para memcpy rapido!) */
  build_mtn_layer(g_farBuf, FAR_H, 48.0f + st * 2, 15.0f, 8.0f, 4.0f, art->far, art->fogCol, art->fogAlpha, art->lightDir, seed + 11, &g_farMinY, &g_farSolidY);
  build_mtn_layer(g_midBuf, MID_H, 32.0f, 11.0f, 6.0f, 3.0f, art->mid, art->fogCol, (art->fogAlpha * 2) / 3, art->lightDir, seed + 47, &g_midMinY, &g_midSolidY);

  /* 3. Flora venezolana organica */
  for (int i = 0; i < MAX_TREE_SLOTS; i++) {
    build_tree_sprite(g_trees[i], art->species[i], seed + i * 97);
  }
}

/* Blit de capa de montana con fast-path memcpy en filas 100% opacas */
static void blit_mtn_fast(u16 *dst, const u16 *src, int lh, int minY, int solidY,
                          int scrollX, int dstY, int maxDstY) {
  int ox = scrollX & 255;
  int tail = DS_W - ox;
  int yEnd = lh;
  if (dstY + yEnd > maxDstY) yEnd = maxDstY - dstY;
  for (int y = minY; y < yEnd; y++) {
    int sy = dstY + y;
    if (sy < 0) continue;
    const u16 *sr = src + y * DS_W;
    u16 *dr = dst + sy * DS_W;
    if (y >= solidY) {
      /* Fila 100% opaca: solo 2 memcpy sin ifs! */
      memcpy(dr, sr + ox, (size_t)tail * 2);
      if (ox > 0) memcpy(dr + tail, sr, (size_t)ox * 2);
    } else {
      for (int x = 0; x < tail; x++) {
        u16 p = sr[ox + x];
        if (p) dr[x] = p;
      }
      for (int x = 0; x < ox; x++) {
        u16 p = sr[x];
        if (p) dr[tail + x] = p;
      }
    }
  }
}

/* --- API publica --- */
void render_nds_init(void) {
  bake_all_sprites();

  videoSetMode(MODE_5_2D);
  vramSetBankA(VRAM_A_MAIN_BG_0x06000000);
  vramSetBankB(VRAM_B_MAIN_BG_0x06020000);

  /* BG3 (prioridad 3): Cielo estatico pre-renderizado en VRAM A */
  int bgSky  = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
  /* BG2 (prioridad 2): Escena dinamica transparente en VRAM B */
  int bgMain = bgInit(2, BgType_Bmp16, BgSize_B16_256x256, 8, 0);
  bgSetPriority(bgSky, 3);
  bgSetPriority(bgMain, 2);
  g_skyVram  = bgGetGfxPtr(bgSky);
  g_mainVram = bgGetGfxPtr(bgMain);

  videoSetModeSub(MODE_5_2D);
  vramSetBankC(VRAM_C_SUB_BG);
  int bgSub = bgInitSub(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
  g_subFb = bgGetGfxPtr(bgSub);

  g_cachedWorld = -1;
  g_cachedStage = -1;
  g_hudInit = 0;
  lcdMainOnTop();
}

void render_nds_top(const GameState *gs) {
  const LevelDef *lvl = gs->lvl;
  int wIdx = (lvl->world >= 1 && lvl->world <= 10) ? (lvl->world - 1) : 0;
  const WorldArt *art = &WORLD_ART[wIdx];
  build_level_art(lvl);

  int tTick = (int)(gs->time * 60.0f);
  int shake = (gs->shakeTimer > 0.0f) ? ((SINTAB[(tTick * 9) & 63] * (int)gs->shakeMag) >> 7) : 0;
  int camX = (int)gs->camX + shake;
  int camY = -(int)gs->camY;
  int gy = TO_SY((int)lvl->groundY + camY);
  if (gy > DS_H - 12) gy = DS_H - 12;
  if (gy < 16) gy = 16;

  /* 1. Limpia SOLO la zona de cielo sobre el suelo a 0 (transparente => muestra BG3!) */
  memset(g_mainFb, 0, (size_t)gy * DS_W * 2);

  /* 2. Montanas lejanas y lomas medias (fast-path opaco memcpy) */
  blit_mtn_fast(g_mainFb, g_farBuf, FAR_H, g_farMinY, g_farSolidY, (camX * 36) >> 8, gy - FAR_H + 6, gy);
  blit_mtn_fast(g_mainFb, g_midBuf, MID_H, g_midMinY, g_midSolidY, (camX * 77) >> 8, gy - MID_H + 8, gy);

  /* 3. Arboles venezolanos (cafe, cacao, aguacate, cambur) */
  int treeScroll = (camX * 115) >> 8;
  int startTile = (treeScroll / 74) - 1;
  for (int i = startTile; i < startTile + 6; i++) {
    int bx = i * 74 - treeScroll + ((i * 19) & 15);
    if (bx <= -TREE_W || bx >= DS_W) continue;
    blit_spr(g_mainFb, g_trees[i & 3], TREE_W, TREE_H, bx, gy - TREE_H + 6, 0);
  }

  /* 4. Suelo texturizado (cero divisiones %13/%19!) */
  u16 cDirt = hex16(art->dirt), cDirtDk = hex16(art->dirtDk), cDirtLt = hex16(art->dirtLit);
  u16 cPeb = hex16(art->pebble), cGrass = hex16(art->grass), cGrassHi = hex16(art->grassHi), cGrassDk = hex16(art->grassDk);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy, DS_W, 3, cGrassHi);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy + 3, DS_W, 3, cGrass);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy + 6, DS_W, 2, cGrassDk);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy + 8, DS_W, 8, cDirt);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy + 16, DS_W, DS_H - (gy + 16), cDirtDk);

  int scrollG = TO_SX(camX);
  for (int x = 0; x < DS_W; x++) {
    int wx = x + scrollG;
    if ((wx & 7) == 0 || (wx & 7) == 3) put_px(g_mainFb, DS_W, DS_H, x, gy + 8, cGrassDk);
    if ((wx & 15) == 5) fill_rect(g_mainFb, DS_W, DS_H, x, gy + 10 + (wx & 3), 2, 2, cDirtLt);
    if ((wx & 31) == 11) fill_rect(g_mainFb, DS_W, DS_H, x, gy + 18 + (wx & 7), 3, 2, cPeb);
  }

  /* --- Barrancos y rios redisenados con profundidad, capas, raices, rocas y bioma por mundo --- */
  int wNum = lvl->world;
  u16 cAbyssTop, cAbyssMid, cAbyssBot, cWall, cWallDk, cRock, cRoot;
  if (wNum == 8) {
    /* Planta procesadora: foso industrial con acero, ladrillo y resplandor calido */
    cAbyssTop = hex16(0x2B211E); cAbyssMid = hex16(0x1A1312); cAbyssBot = hex16(0x0E0A09);
    cWall = hex16(0x5A6875); cWallDk = hex16(0x2F3840); cRock = hex16(0x8C9BA6); cRoot = hex16(0xE6A700);
  } else if (wNum == 5) {
    /* Quebrada: paredes de roca humeda, musgo y lianas colgantes */
    cAbyssTop = hex16(0x0D465E); cAbyssMid = hex16(0x082A3A); cAbyssBot = hex16(0x041620);
    cWall = hex16(0x4A6369); cWallDk = hex16(0x24363B); cRock = hex16(0x739199); cRoot = hex16(0x3D8A4E);
  } else if (wNum == 6) {
    /* Cafetal nocturno: abismo indigo profundo con raices y musgo luminoso */
    cAbyssTop = hex16(0x121933); cAbyssMid = hex16(0x0A0E1F); cAbyssBot = hex16(0x050712);
    cWall = hex16(0x38324A); cWallDk = hex16(0x1D192B); cRock = hex16(0x5A5273); cRoot = hex16(0x6DB89E);
  } else if (wNum == 4 || wNum == 7) {
    /* Montanas y niebla: acantilados de roca gris con profundidad neblinosa */
    cAbyssTop = hex16(0x4B6170); cAbyssMid = hex16(0x263540); cAbyssBot = hex16(0x10181F);
    cWall = hex16(0x5F6E78); cWallDk = hex16(0x313B42); cRock = hex16(0x90A0AB); cRoot = hex16(0x4E6E58);
  } else if (wNum == 9) {
    /* Tormenta: tierra erosionada y agua embravecida */
    cAbyssTop = hex16(0x16384A); cAbyssMid = hex16(0x0C222E); cAbyssBot = hex16(0x050E14);
    cWall = hex16(0x4A3A33); cWallDk = hex16(0x241B18); cRock = hex16(0x6E6463); cRoot = hex16(0x3B5E48);
  } else {
    /* Hacienda (M1-M3 y M10): tierra estratificada, piedras y raices */
    cAbyssTop = hex16(0x2E1D13); cAbyssMid = hex16(0x1C100A); cAbyssBot = hex16(0x0E0805);
    cWall = hex16(art->dirtLit); cWallDk = hex16(art->dirtDk); cRock = hex16(art->pebble); cRoot = hex16(0x5C3A1E);
  }
  u16 cWave = hex16(wNum == 9 ? 0x90E0EF : 0x48CAE4);
  u16 cFoam = hex16(0xE0FBFC);
  int pitH = DS_H - gy;

  for (int i = 0; i < lvl->gapCount; i++) {
    const LevelGap *g = &lvl->gaps[i];
    int gx = TO_SX((int)g->x1 - camX);
    int gw = TO_SX((int)(g->x2 - g->x1));
    if (gx + gw < -4 || gx >= DS_W + 4) continue;

    /* Fondo en 3 bandas de profundidad (nunca un rectangulo negro plano) */
    int h1 = pitH / 3;
    int h2 = (pitH * 2) / 3;
    fill_rect(g_mainFb, DS_W, DS_H, gx, gy, gw, h1, cAbyssTop);
    fill_rect(g_mainFb, DS_W, DS_H, gx, gy + h1, gw, h2 - h1, cAbyssMid);
    fill_rect(g_mainFb, DS_W, DS_H, gx, gy + h2, gw, pitH - h2, cAbyssBot);

    /* Paredes laterales con capas de tierra/roca expuesta y sombra interior */
    fill_rect(g_mainFb, DS_W, DS_H, gx - 3, gy, 3, pitH, cWall);
    fill_rect(g_mainFb, DS_W, DS_H, gx - 1, gy, 2, pitH, cWallDk);
    fill_rect(g_mainFb, DS_W, DS_H, gx + gw, gy, 3, pitH, cWall);
    fill_rect(g_mainFb, DS_W, DS_H, gx + gw - 1, gy, 2, pitH, cWallDk);
    fill_rect_dither(g_mainFb, gx + 1, gy, 3, pitH, cAbyssBot);
    fill_rect_dither(g_mainFb, gx + gw - 4, gy, 3, pitH, cAbyssBot);

    /* Borde superior sobresaliente + piedras/remaches laterales */
    if (wNum == 8) {
      for (int sx = gx - 4; sx < gx + gw + 4; sx += 6) {
        fill_rect(g_mainFb, DS_W, DS_H, sx, gy, 3, 2, hex16(0xE6A700));
        fill_rect(g_mainFb, DS_W, DS_H, sx + 3, gy, 3, 2, hex16(0x181414));
      }
      for (int ry = gy + 6; ry < DS_H - 2; ry += 8) {
        put_px(g_mainFb, DS_W, DS_H, gx - 2, ry, cRock);
        put_px(g_mainFb, DS_W, DS_H, gx + gw + 1, ry, cRock);
      }
    } else {
      fill_rect(g_mainFb, DS_W, DS_H, gx - 4, gy, 5, 3, cGrassHi);
      fill_rect(g_mainFb, DS_W, DS_H, gx + gw - 1, gy, 5, 3, cGrassHi);
      /* Rocas incrustadas y raices/lianas colgantes */
      for (int ry = gy + 5; ry < DS_H - 3; ry += 7) {
        fill_rect(g_mainFb, DS_W, DS_H, gx - 3, ry, 3, 2, cRock);
        fill_rect(g_mainFb, DS_W, DS_H, gx + gw, ry + 2, 3, 2, cRock);
      }
      fill_rect(g_mainFb, DS_W, DS_H, gx + 1, gy + 3, 1, 8, cRoot);
      fill_rect(g_mainFb, DS_W, DS_H, gx + gw - 2, gy + 3, 1, 10, cRoot);
      if (gw > 20) {
        fill_rect(g_mainFb, DS_W, DS_H, gx + 5, gy + 2, 1, 6, cRoot);
        fill_rect(g_mainFb, DS_W, DS_H, gx + gw - 6, gy + 2, 1, 5, cRoot);
      }
      if (wNum == 6) {
        /* Puntos de musgo luminoso en las paredes nocturnas */
        put_px(g_mainFb, DS_W, DS_H, gx, gy + 9, hex16(0x9EF0D8));
        put_px(g_mainFb, DS_W, DS_H, gx + gw - 1, gy + 12, hex16(0x9EF0D8));
      }
    }

    if (g->isRiver) {
      fill_rect(g_mainFb, DS_W, DS_H, gx, gy + 3, gw, 3, cWave);
      fill_rect_dither(g_mainFb, gx, gy + 6, gw, 5, cWave);
      int waveOff = (tTick >> 1) & 15;
      for (int wx = gx + waveOff; wx < gx + gw - 3; wx += 14) {
        fill_rect(g_mainFb, DS_W, DS_H, wx, gy + 3, 5, 1, cFoam);
        put_px(g_mainFb, DS_W, DS_H, wx + 2, gy + 2, cFoam);
      }
    } else if (wNum == 4 || wNum == 7) {
      /* Neblina en el fondo del acantilado */
      fill_rect_dither(g_mainFb, gx + 1, DS_H - 9, gw - 2, 9, hex16(0xD4E4F0));
    } else if (wNum == 8) {
      /* Resplandor calido en el fondo del foso industrial */
      fill_rect_dither(g_mainFb, gx + 1, DS_H - 6, gw - 2, 6, hex16(0x8C3B1A));
    }
  }

  /* 5. Cartel de madera con nombre de la Hacienda */
  int signX = TO_SX(10 - camX);
  if (signX > -80 && signX < DS_W) {
    fill_rect(g_mainFb, DS_W, DS_H, signX + 8, gy - 44, 4, 44, hex16(0x3D220F));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 9, gy - 44, 2, 44, hex16(0x693E1E));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 62, gy - 44, 4, 44, hex16(0x3D220F));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 63, gy - 44, 2, 44, hex16(0x693E1E));
    fill_rect(g_mainFb, DS_W, DS_H, signX, gy - 58, 74, 22, hex16(0x4A2912));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 1, gy - 57, 72, 20, hex16(0x8C582B));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 3, gy - 55, 68, 16, hex16(0xF5E3BD));
    draw_mini_text(g_mainFb, signX + 6, gy - 53, lvl->signTop, hex16(0x45240E));
    draw_mini_text(g_mainFb, signX + 6, gy - 46, lvl->signBottom, hex16(0x9C2F1E));
  }

  /* 6. Plataformas texturizadas */
  for (int i = 0; i < lvl->platformCount && i < MAX_PLATS_RT; i++) {
    const LevelPlatform *lp = &lvl->platforms[i];
    const PlatRT *rt = &gs->plats[i];
    if (rt->fallen) continue;
    int px = TO_SX((int)rt->x - camX);
    int py = TO_SY((int)rt->y + camY);
    int pw = TO_SX((int)rt->w);
    int ph = TO_SY((int)rt->h);
    if (ph < 6) ph = 6;
    if (px + pw < 0 || px >= DS_W) continue;

    if ((lp->flags & 16) && !rt->ghostSolid) {
      fill_rect_dither(g_mainFb, px, py, pw, ph, hex16(0x9D4EDD));
      continue;
    }
    if (lp->switchIdx >= 0 && !rt->ghostSolid) {
      fill_rect_dither(g_mainFb, px, py, pw, ph, hex16(0xFFD166));
      continue;
    }

    u32 base = 0x8E5B2E, hi = 0xB88248, dk = 0x4A2B12;
    if (lp->type == PLAT_DIRT) { base = art->dirt; hi = art->grass; dk = art->dirtDk; }
    else if (lp->type == PLAT_STONE) {
      base = (lp->flags & 64) ? 0x4D7882 : 0x627378;
      hi = (lp->flags & 64) ? 0x90E0EF : 0x95A8AD;
      dk = 0x333D40;
    } else if (lp->type == PLAT_METAL || lp->type == PLAT_GEAR) { base = 0x5A6875; hi = 0x91A3B0; dk = 0x2F3840; }
    else if (lp->type == PLAT_CONVEYOR) { base = 0x38414A; hi = 0xE6A700; dk = 0x1D2329; }
    else if (lp->type == PLAT_SACKSTACK) { base = 0xCC9F62; hi = 0xE6C792; dk = 0x7A5428; }
    else if (lp->flags & 16) { base = rt->ghostWarn ? 0xFFD166 : 0x9D4EDD; hi = 0xFFF3B0; dk = 0x4A1D70; }

    u16 cDk = hex16(dk), cBase = hex16(base), cHi = hex16(hi);
    fill_rect(g_mainFb, DS_W, DS_H, px, py, pw, ph, cDk);
    fill_rect(g_mainFb, DS_W, DS_H, px + 1, py + 1, pw - 2, ph - 2, cBase);
    fill_rect(g_mainFb, DS_W, DS_H, px + 1, py + 1, pw - 2, 2, cHi);
    for (int xx = px + 8; xx < px + pw - 3; xx += 10) {
      fill_rect(g_mainFb, DS_W, DS_H, xx, py + 2, 1, ph - 3, cDk);
    }
    if (lp->type == PLAT_CONVEYOR) {
      int ao = (tTick >> 1) & 7;
      u16 cArr = hex16(0xFFD166);
      for (int xx = px + ao; xx < px + pw - 4; xx += 8) {
        fill_rect(g_mainFb, DS_W, DS_H, xx, py + 3, 3, 2, cArr);
      }
    }
  }

  /* 7. Hazards (dither rapido, cero blending!) */
  for (int i = 0; i < lvl->hazardCount && i < MAX_HAZARD_RT; i++) {
    const LevelHazard *hz = &lvl->hazards[i];
    int hx = TO_SX((int)hz->x - camX);
    int hw = TO_SX((int)hz->w);
    if (hx + hw < -4 || hx >= DS_W + 4) continue;
    if (hz->kind == 0) {
      fill_rect_dither(g_mainFb, hx, TO_SY((int)hz->y + camY), hw, TO_SY((int)hz->h), hex16(0x48CAE4));
    } else if (gs->hazardPhase[i] >= 1) {
      int hy = ((hz->kind == 1 || hz->kind == 2) ? (int)(hz->y - hz->h) : (int)hz->y) + camY;
      u16 hc = hex16((hz->kind == 4) ? 0xFFFFA0 : (hz->kind == 3 ? 0xD90429 : 0x72EFDD));
      fill_rect_dither(g_mainFb, hx, TO_SY(hy), hw, TO_SY((int)(hz->h * gs->hazardVal[i])), hc);
    }
  }

  /* 8. Sacos de cafe de yute (intacto o animacion de apertura/ruptura) */
  for (int i = 0; i < lvl->sackCount && i < MAX_SACKS_RT; i++) {
    const LevelSack *sk = &lvl->sacks[i];
    int sx = TO_SX((int)sk->x - camX);
    int sy = TO_SY((int)sk->y + camY);
    if (sx < -16 || sx >= DS_W + 16) continue;
    if (gs->sacks[i].broken) {
      if (gs->sacks[i].openTimer > 0.0f) {
        int dropY = sy + (int)((0.85f - gs->sacks[i].openTimer) * 14.0f);
        if (gs->sacks[i].openTimer > 0.65f) {
          /* Destello breve de ruptura */
          fill_rect_dither(g_mainFb, sx - 2, sy - 2, 18, 20, hex16(sk->powerUp ? 0xFFF3A1 : 0xFFFFFF));
        }
        blit_spr(g_mainFb, g_sprSackOpen, 14, 16, sx, dropY, 0);
      }
      continue;
    }
    if (sk->powerUp && ((tTick >> 2) & 1)) {
      fill_rect_dither(g_mainFb, sx - 2, sy - 2, 18, 20, hex16(sk->powerUp == PU_SPEED ? 0x6DD5FA : 0xFFE46B));
    }
    blit_spr(g_mainFb, g_sprSack, 14, 16, sx, sy, 0);
  }

  /* 9. Cerezas brillantes animadas (seno entero!) */
  for (int i = 0; i < lvl->cherryCount && i < MAX_CHERRY_RT; i++) {
    if (gs->cherries[i].collected) continue;
    int cx = TO_SX((int)lvl->cherries[i].x - camX);
    if (cx < -10 || cx >= DS_W + 10) continue;
    int bob = SINTAB[(tTick + i * 7) & 63] >> 6;
    int cy = TO_SY((int)lvl->cherries[i].y + camY) + bob;
    blit_spr(g_mainFb, g_sprCherry, 8, 9, cx, cy, 0);
  }

  /* 10. Checkpoint */
  int cpx = TO_SX((int)lvl->checkpointX - camX);
  int cpy = TO_SY((int)lvl->checkpointY + camY);
  if (cpx > -16 && cpx < DS_W + 16) {
    fill_rect(g_mainFb, DS_W, DS_H, cpx, cpy - 28, 3, 28, hex16(0x5D391C));
    fill_rect(g_mainFb, DS_W, DS_H, cpx + 3, cpy - 26, 12, 8, hex16(gs->checkpointActive ? 0xE03124 : 0x8A7968));
    if (gs->checkpointActive) fill_rect(g_mainFb, DS_W, DS_H, cpx + 5, cpy - 24, 3, 3, hex16(0xFFD166));
  }

  /* 11. Meta / Mata de cambur */
  int gx = TO_SX((int)lvl->goal.x - camX);
  int goalY = TO_SY((int)lvl->goal.y + camY);
  if (lvl->goal.goalType == GOAL_SIMPLE && gx > -40 && gx < DS_W + 10) {
    fill_rect(g_mainFb, DS_W, DS_H, gx, goalY - 40, 4, 40, hex16(0x5D391C));
    fill_rect(g_mainFb, DS_W, DS_H, gx + 24, goalY - 40, 4, 40, hex16(0x5D391C));
    fill_rect(g_mainFb, DS_W, DS_H, gx - 3, goalY - 46, 34, 8, hex16(0xB84A2D));
    fill_rect(g_mainFb, DS_W, DS_H, gx - 2, goalY - 45, 32, 2, hex16(0xFFE46B));
  } else if (lvl->goal.goalType == GOAL_BANANA && gx > -30 && gx < DS_W + 30) {
    int ty = TO_SY((int)lvl->goal.topY + camY);
    fill_rect(g_mainFb, DS_W, DS_H, gx, ty, 7, goalY - ty, hex16(0x4D8A2D));
    fill_rect(g_mainFb, DS_W, DS_H, gx + 2, ty, 2, goalY - ty, hex16(0x76C944));
    fill_rect(g_mainFb, DS_W, DS_H, gx - 14, ty - 3, 34, 6, hex16(0x55A32E));
    fill_rect(g_mainFb, DS_W, DS_H, gx - 10, ty - 6, 26, 4, hex16(0x76C944));
    fill_rect(g_mainFb, DS_W, DS_H, gx - 5, ty + 6, 5, 9, hex16(0xFFE46B));
  }

  /* 12. Enemigos pre-horneados */
  for (int i = 0; i < lvl->enemyCount && i < MAX_ENEMIES_RT; i++) {
    const EnemyRT *e = &gs->enemies[i];
    if (e->state == 2) continue;
    const LevelEnemy *le = &lvl->enemies[i];
    int ex = TO_SX((int)e->x - camX) - 3;
    if (ex < -24 || ex >= DS_W + 24) continue;
    int ey = TO_SY((int)e->y + camY) - 3;
    int flip = (e->facing < 0);
    int frame = ((tTick >> 3) + i) & 1;
    if (le->kind == ENEMY_SNAKE) {
      const u16 *spr = (e->state == 1) ? g_sprSnakeCoil : (frame ? g_sprSnake1 : g_sprSnake0);
      blit_spr(g_mainFb, spr, 22, 12, ex, ey, flip);
    } else if (le->kind == ENEMY_WORM) {
      blit_spr(g_mainFb, frame ? g_sprWorm1 : g_sprWorm0, 22, 10, ex, ey + 1, flip);
    } else {
      blit_spr(g_mainFb, frame ? g_sprBird1 : g_sprBird0, 18, 11, ex, ey, flip);
    }
  }

  /* 13. Jefe */
  if (gs->boss.active && !gs->boss.defeated && gs->boss.state != 0) {
    int bx = TO_SX((int)gs->boss.x - camX);
    int by = TO_SY((int)gs->boss.y + camY);
    int bw = TO_SX((int)gs->boss.w);
    int bh = TO_SY((int)gs->boss.h);
    u32 bc = (gs->boss.state == 3) ? 0xFF6B35 :
             (gs->boss.kind == BOSS_LUCIFERO ? 0x9D4EDD :
              gs->boss.kind == BOSS_QUEBRADA ? 0x2EC4B6 : 0xD90429);
    fill_rect(g_mainFb, DS_W, DS_H, bx - 1, by - 1, bw + 2, bh + 2, hex16(0x180E0A));
    fill_rect(g_mainFb, DS_W, DS_H, bx, by, bw, bh, hex16(bc));
    fill_rect(g_mainFb, DS_W, DS_H, bx + 4, by + 5, 7, 5, hex16(0xFFF3A1));
    fill_rect(g_mainFb, DS_W, DS_H, bx + 6, by + 6, 3, 3, hex16(0x121212));
    int hpW = (gs->boss.maxHp > 0) ? (136 * gs->boss.hp) / gs->boss.maxHp : 0;
    if (hpW < 0) hpW = 0;
    fill_rect(g_mainFb, DS_W, DS_H, 58, 174, 140, 8, hex16(0x180E0A));
    fill_rect(g_mainFb, DS_W, DS_H, 60, 176, hpW, 4, hex16(0xE03124));
  }

  /* 14. Proyectiles y particulas */
  u16 cProj = hex16(0xFFD166);
  for (int i = 0; i < MAX_PROJ_RT; i++) {
    const ProjectileRT *pr = &gs->projectiles[i];
    if (!pr->active) continue;
    fill_rect(g_mainFb, DS_W, DS_H, TO_SX((int)pr->x - camX), TO_SY((int)pr->y + camY),
              TO_SX((int)pr->w) + 1, TO_SY((int)pr->h) + 1, cProj);
  }
  /* Particulas diferenciadas por material (granos de cafe, cerezas, yute, polvo, roca, agua, hojas) */
  u16 cBeanDk = hex16(0x2B1609);
  u16 cBeanHi = hex16(0x9E6838);
  u16 cCherryHi = hex16(0xFFC9C4);
  for (int i = 0; i < MAX_PART_RT; i++) {
    const ParticleRT *pt = &gs->particles[i];
    if (!pt->active) continue;
    int px = TO_SX((int)pt->x - camX);
    int py = TO_SY((int)pt->y + camY);
    if ((unsigned)px >= DS_W || (unsigned)py >= DS_H) continue;
    int sz = (int)pt->size;
    u16 col = hex16(pt->color);
    switch (pt->kind) {
      case PART_BEAN:
        /* Grano de cafe ovalado con surco central reconocible */
        fill_rect(g_mainFb, DS_W, DS_H, px, py, sz, (sz > 3 ? 3 : 2), col);
        put_px(g_mainFb, DS_W, DS_H, px, py, cBeanHi);
        put_px(g_mainFb, DS_W, DS_H, px + (sz >> 1), py + (pt->rot & 1), cBeanDk);
        break;
      case PART_CHERRY:
        fill_rect(g_mainFb, DS_W, DS_H, px, py, 3, 3, col);
        put_px(g_mainFb, DS_W, DS_H, px, py, cCherryHi);
        break;
      case PART_SCRAP:
        fill_rect(g_mainFb, DS_W, DS_H, px, py, 4, 2, col);
        put_px(g_mainFb, DS_W, DS_H, px + 3, py + ((pt->rot & 1) ? 1 : -1), col);
        break;
      case PART_DUST:
        fill_rect_dither(g_mainFb, px, py, sz + 1, sz, col);
        break;
      case PART_ROCK:
        fill_rect(g_mainFb, DS_W, DS_H, px, py, sz, sz, col);
        put_px(g_mainFb, DS_W, DS_H, px + sz - 1, py + sz - 1, cBeanDk);
        break;
      case PART_WATER:
        fill_rect(g_mainFb, DS_W, DS_H, px, py, 2, 3, col);
        break;
      case PART_LEAF:
        fill_rect(g_mainFb, DS_W, DS_H, px, py, 3, 2, col);
        put_px(g_mainFb, DS_W, DS_H, px + 2, py + 1, hex16(0x2F7021));
        break;
      default:
        fill_rect(g_mainFb, DS_W, DS_H, px, py, sz, sz, col);
        break;
    }
  }

  /* 15. Cosechadora pre-horneada */
  if (!(gs->player.invulnTimer > 0.0f && (((int)(gs->player.invulnTimer * 14.0f)) & 1) == 0)) {
    const u16 *pspr = (!gs->player.onGround) ? g_sprPlayerJump
                    : ((gs->player.vx > 10.0f || gs->player.vx < -10.0f) && ((tTick >> 2) & 1)) ? g_sprPlayerWalk
                    : g_sprPlayerIdle;
    int flip = (gs->player.facing < 0);
    if (gs->player.giantTimer > 0.0f) {
      int dw = 30, dh = 38;
      int ppx = TO_SX((int)(gs->player.x + gs->player.w * 0.5f) - camX) - (dw >> 1);
      int ppy = TO_SY((int)(gs->player.y + gs->player.h) + camY) - dh;
      blit_spr_giant(g_mainFb, pspr, 22, 28, ppx, ppy, dw, dh, flip);
    } else {
      int ppx = TO_SX((int)(gs->player.x + gs->player.w * 0.5f) - camX) - 11;
      int ppy = TO_SY((int)(gs->player.y + gs->player.h) + camY) - 27;
      blit_spr(g_mainFb, pspr, 22, 28, ppx, ppy, flip);
    }
  }

  /* 16. Lluvia (Mundo 9 y 10-3) */
  if (lvl->rainIntensity > 0.0f) {
    u16 cRain = hex16(0xB8F0FF);
    int drops = (int)(22.0f * lvl->rainIntensity);
    for (int i = 0; i < drops; i++) {
      int rx = (i * 31 - (tTick << 1)) & 255;
      int ry = ((i * 23 + (tTick * 3)) % DS_H);
      for (int k = 0; k < 5; k++) put_px(g_mainFb, DS_W, DS_H, rx - (k >> 1), ry + k, cRain);
    }
  }

  /* 17. Luciernagas en Mundo 6 */
  if (lvl->world == 6) {
    u16 cFf = hex16(0xFFFAD1);
    for (int i = 0; i < 8; i++) {
      int fx = (i * 37 + (SINTAB[(tTick + i * 9) & 63] >> 3) - ((camX * 150) >> 8)) & 255;
      int fy = 60 + ((i * 17) & 63) + (SINTAB[(tTick + i * 13) & 63] >> 4);
      put_px(g_mainFb, DS_W, DS_H, fx, fy, cFf);
      put_px(g_mainFb, DS_W, DS_H, fx + 1, fy, cFf);
    }
  }

  /* 18. Overlay de Pausa */
  if (gs->paused) {
    fill_rect_dither(g_mainFb, 78, 76, 100, 32, hex16(0x1A100B));
    fill_rect(g_mainFb, DS_W, DS_H, 78, 76, 100, 2, hex16(0xFFE46B));
    fill_rect(g_mainFb, DS_W, DS_H, 78, 106, 100, 2, hex16(0xFFE46B));
    draw_text_buf(g_mainFb, DS_W, DS_H, 100, 86, "PAUSA", hex16(0xFFF4DF), 2);
  }

  /* 19. Escena especial GAME OVER con animacion de perdida del cafe */
  if (gs->gameOver) {
    float t = gs->gameOverTimer;
    int groundY = 152;
    fill_rect(g_mainFb, DS_W, DS_H, 0, 0, DS_W, DS_H, hex16(0x1A100B));
    /* Halo calido sutil detras de la protagonista */
    fill_rect(g_mainFb, DS_W, DS_H, 74, 72, 108, 80, hex16(0x362013));
    fill_rect_dither(g_mainFb, 64, 62, 128, 90, hex16(0x472A18));
    /* Suelo pixel art */
    fill_rect(g_mainFb, DS_W, DS_H, 0, groundY, DS_W, DS_H - groundY, hex16(0x3B2415));
    fill_rect(g_mainFb, DS_W, DS_H, 0, groundY, DS_W, 3, hex16(0x633E24));
    fill_rect(g_mainFb, DS_W, DS_H, 0, groundY + 12, DS_W, DS_H - (groundY + 12), hex16(0x21130A));

    /* Etapas: 1=de pie, 2=inclinada/triste, 3-6=saco se abre/vuelca/queda vacio */
    int droopPx = (t < 0.45f) ? 0 : (t < 1.05f) ? (int)(((t - 0.45f) / 0.60f) * 4.0f) : 4;
    int sackEmpty = (t < 1.15f) ? 0 : (t < 2.75f) ? (int)(((t - 1.15f) / 1.60f) * 100.0f) : 100;
    int tipPx = (t < 1.05f) ? 0 : (t < 1.50f) ? (int)(((t - 1.05f) / 0.45f) * 6.0f) : 6;

    /* Sombra */
    fill_rect(g_mainFb, DS_W, DS_H, 104, groundY - 2, 48, 4, hex16(0x120A07));

    /* Saco en la espalda (lleno -> volcado y vacio) */
    int sx = 104 - tipPx;
    int sy = groundY - 40 + droopPx + (tipPx >> 1);
    int sw = 20 - (sackEmpty * 5) / 100;
    int sh = 24 - (sackEmpty * 5) / 100;
    fill_rect(g_mainFb, DS_W, DS_H, sx - 1, sy, sw + 2, sh + 1, hex16(0x4D3118));
    fill_rect(g_mainFb, DS_W, DS_H, sx, sy + 1, sw, sh - 1, hex16(sackEmpty > 65 ? 0xA8814D : 0xCC9F62));
    fill_rect(g_mainFb, DS_W, DS_H, sx + 1, sy + 1, sw > 6 ? sw - 6 : 2, sh > 6 ? sh - 6 : 2, hex16(0xE6C792));
    if (sackEmpty > 30) {
      fill_rect(g_mainFb, DS_W, DS_H, sx + 2, sy + (sh >> 1), sw - 4, 2, hex16(0x6E4B22));
    } else {
      fill_rect(g_mainFb, DS_W, DS_H, sx + 5, sy + 8, 4, 3, hex16(0x4AA336));
      fill_rect(g_mainFb, DS_W, DS_H, sx + 8, sy + 10, 4, 4, hex16(0xE03124));
    }
    /* Boca abierta oscura cuando se vuelca */
    if (t >= 1.10f) {
      fill_rect(g_mainFb, DS_W, DS_H, sx - 2, sy - 1, 7, 5, hex16(0x241208));
    } else {
      fill_rect(g_mainFb, DS_W, DS_H, sx + 3, sy - 2, sw - 6, 3, hex16(0x8C5E2A));
    }

    /* Protagonista EXACTA escalada 2x (44x56 px) */
    blit_spr_giant(g_mainFb, g_sprPlayerIdle, 22, 28, 108 - (droopPx >> 1), groundY - 54 + (droopPx >> 1), 44, 56, 0);
    /* Pequena lagrima pixel art */
    if (t >= 0.75f) {
      int td = ((int)((t - 0.75f) * 8.0f)) % 8;
      fill_rect(g_mainFb, DS_W, DS_H, 134, groundY - 36 + td, 2, 3, hex16(0x8FD3FF));
    }

    /* Granos de cafe derramados cayendo y rebotando en el suelo */
    for (int i = 0; i < MAX_GO_BEANS; i++) {
      const GoBeanRT *b = &gs->goBeans[i];
      if (!b->active) continue;
      int bx = (int)b->x, by = (int)b->y;
      fill_rect(g_mainFb, DS_W, DS_H, bx, by, b->size, b->size > 3 ? 3 : 2, hex16(b->shade));
      fill_rect(g_mainFb, DS_W, DS_H, bx, by, b->size > 2 ? b->size - 1 : 2, 2, hex16(b->color));
      if (!b->isCherry) put_px(g_mainFb, DS_W, DS_H, bx + 1, by, hex16(0x241307));
      else put_px(g_mainFb, DS_W, DS_H, bx, by, hex16(0xFFB3AD));
    }

    /* Textos principales */
    draw_text_buf(g_mainFb, DS_W, DS_H, 76, 16, "GAME OVER", hex16(0x2B0D0A), 2);
    draw_text_buf(g_mainFb, DS_W, DS_H, 74, 14, "GAME OVER", hex16(0xE63946), 2);
    draw_text_buf(g_mainFb, DS_W, DS_H, 40, 36, "HAS PERDIDO TODA LA COSECHA", hex16(0xFFE46B), 1);
    if (gs->gameOverLostCoffee > 0 && t >= 1.2f) {
      char lostBuf[40];
      snprintf(lostBuf, sizeof(lostBuf), "CAFE PERDIDO: %lu", (unsigned long)gs->gameOverLostCoffee);
      draw_text_buf(g_mainFb, DS_W, DS_H, 76, 50, lostBuf, hex16(0xD9C2A3), 1);
    }
  }

  /* Transferencia rapida DMA3 a VRAM B (BG2) */
  DC_FlushRange(g_mainFb, DS_W * DS_H * sizeof(u16));
  dmaCopyWords(3, g_mainFb, g_mainVram, DS_W * DS_H * sizeof(u16));
}

/* --- Boton biselado de madera para pantalla tactil --- */
static void draw_wood_btn(int x, int y, int w, int h, u32 bg, u32 hi, u32 dk) {
  fill_rect(g_subFb, DS_W, DS_H, x, y, w, h, hex16(dk));
  fill_rect(g_subFb, DS_W, DS_H, x + 1, y + 1, w - 2, h - 2, hex16(bg));
  fill_rect(g_subFb, DS_W, DS_H, x + 1, y + 1, w - 2, 2, hex16(hi));
  fill_rect(g_subFb, DS_W, DS_H, x + 1, y + h - 3, w - 2, 2, hex16(dk));
}

void render_nds_bottom(const GameState *gs, int force) {
  if (!g_subFb) return;
  u32 hash = (u32)gs->levelIndex * 131u
           ^ (gs->coffee * 17u)
           ^ (gs->score * 31u)
           ^ ((u32)gs->player.lives << 20)
           ^ ((u32)gs->save.muted << 25)
           ^ ((u32)gs->save.unlockedLevel << 12)
           ^ ((u32)gs->gameOver << 28)
           ^ ((u32)gs->gameOverReady << 29)
           ^ ((u32)gs->gameOverMenu << 30)
           ^ (gs->paused ? 0x80000000u : 0u);
  if (!force && g_hudInit && hash == g_lastHudHash) return;
  g_lastHudHash = hash;
  g_hudInit = 1;

  fill_rect(g_subFb, DS_W, DS_H, 0, 0, DS_W, DS_H, hex16(0x1E120C));
  fill_rect(g_subFb, DS_W, DS_H, 4, 4, DS_W - 8, DS_H - 8, hex16(0x362218));
  fill_rect(g_subFb, DS_W, DS_H, 4, 4, DS_W - 8, 2, hex16(0x6E472B));

  /* Pantalla tactil especial durante GAME OVER */
  if (gs->gameOver) {
    draw_text_buf(g_subFb, DS_W, DS_H, 72, 18, "GAME OVER", hex16(0xE63946), 2);
    if (!gs->gameOverReady) {
      draw_text_buf(g_subFb, DS_W, DS_H, 44, 92, "PERDIENDO LA COSECHA...", hex16(0xFFE46B), 1);
      return;
    }
    if (!gs->gameOverMenu) {
      draw_wood_btn(24, 62, 208, 42, 0x9E2A2B, 0xFFE46B, 0x4A1010);
      draw_text_buf(g_subFb, DS_W, DS_H, 74, 79, "VOLVER A INTENTAR", hex16(0xFFFBE6), 1);
      draw_wood_btn(24, 118, 208, 42, 0x5C3A23, 0xB8844C, 0x29180E);
      draw_text_buf(g_subFb, DS_W, DS_H, 86, 135, "MENU PRINCIPAL", hex16(0xFFF4DF), 1);
      return;
    }
    /* Menu de mundos desde GAME OVER (no borra records ni progreso) */
    draw_text_buf(g_subFb, DS_W, DS_H, 68, 44, "SELECCIONA MUNDO", hex16(0xFFE46B), 1);
    for (int w = 0; w < 10; w++) {
      int col = w % 5, row = w / 5;
      int bx = 10 + col * 48, by = 60 + row * 30;
      int unlocked = game_can_access_world(gs, w);
      draw_wood_btn(bx, by, 44, 24, unlocked ? 0x5C3A23 : 0x2E1F18,
                    unlocked ? 0x8F5E38 : 0x453024, unlocked ? 0x29180E : 0x1A110D);
      char lbl[8];
      snprintf(lbl, sizeof(lbl), "M%d", w + 1);
      draw_text_buf(g_subFb, DS_W, DS_H, bx + (w == 9 ? 9 : 13), by + 9, lbl,
                    hex16(unlocked ? 0xFFF4DF : 0x7A6557), 1);
    }
    draw_wood_btn(78, 134, 100, 32, 0x693F21, 0x996238, 0x2E1A0D);
    draw_text_buf(g_subFb, DS_W, DS_H, 108, 146, "VOLVER", hex16(0xFFF4DF), 1);
    return;
  }

  /* Corazones reales en pixel art */
  for (int i = 0; i < 3; i++) {
    blit_heart(g_subFb, 10 + i * 14, 10, i < gs->player.lives);
  }
  char line1[48];
  snprintf(line1, sizeof(line1), "M %s  C:%lu  P:%lu",
           gs->lvl->id, (unsigned long)gs->coffee, (unsigned long)gs->score);
  draw_text_buf(g_subFb, DS_W, DS_H, 58, 12, line1, hex16(0xFFE46B), 1);

  char line2[48];
  snprintf(line2, sizeof(line2), "%s  R:%lu", gs->lvl->signBottom, (unsigned long)gs->save.bestCoffee);
  draw_text_buf(g_subFb, DS_W, DS_H, 10, 27, line2, hex16(0xF5E6D0), 1);

  /* Selector M1..M10 con candado dorado en mundos bloqueados */
  for (int w = 0; w < 10; w++) {
    int col = w % 5;
    int row = w / 5;
    int bx = 10 + col * 48;
    int by = 43 + row * 28;
    int unlocked = game_can_access_world(gs, w);
    int active = (gs->lvl->world - 1 == w);
    if (active) draw_wood_btn(bx, by, 44, 24, 0xA86B32, 0xFFE46B, 0x3E2311);
    else if (unlocked) draw_wood_btn(bx, by, 44, 24, 0x5C3A23, 0x8F5E38, 0x29180E);
    else draw_wood_btn(bx, by, 44, 24, 0x2E1F18, 0x453024, 0x1A110D);

    char lbl[8];
    snprintf(lbl, sizeof(lbl), "M%d", w + 1);
    draw_text_buf(g_subFb, DS_W, DS_H, bx + (w == 9 ? 9 : 13), by + 9, lbl,
                  hex16(unlocked ? 0xFFF4DF : 0x7A6557), 1);
    if (!unlocked) {
      fill_rect(g_subFb, DS_W, DS_H, bx + 34, by + 5, 5, 5, hex16(0x9E8259));
      fill_rect(g_subFb, DS_W, DS_H, bx + 35, by + 3, 3, 2, hex16(0xC2A373));
    }
  }

  /* Fila limpia SIN boton TEST: solo REINICIO | AUDIO */
  draw_wood_btn(10, 108, 114, 24, 0x693F21, 0x996238, 0x2E1A0D);
  draw_wood_btn(132, 108, 114, 24, gs->save.muted ? 0x7A3128 : 0x3A6B46, gs->save.muted ? 0xC46B5E : 0x68B077, 0x1D110C);
  draw_text_buf(g_subFb, DS_W, DS_H, 42, 117, "REINICIO", hex16(0xFFF4DF), 1);
  draw_text_buf(g_subFb, DS_W, DS_H, gs->save.muted ? 176 : 162, 117, gs->save.muted ? "MUDO" : "AUDIO ON", hex16(0xFFF4DF), 1);

  /* Controles tactiles de apoyo (<  >  SALTAR) */
  draw_wood_btn(10, 142, 62, 40, 0x5C3A23, 0x96653C, 0x29180E);
  draw_text_buf(g_subFb, DS_W, DS_H, 35, 155, "<", hex16(0xFFF4DF), 2);
  draw_wood_btn(80, 142, 62, 40, 0x5C3A23, 0x96653C, 0x29180E);
  draw_text_buf(g_subFb, DS_W, DS_H, 105, 155, ">", hex16(0xFFF4DF), 2);
  draw_wood_btn(154, 142, 92, 40, 0xC4512D, 0xFFE46B, 0x5C2210);
  draw_text_buf(g_subFb, DS_W, DS_H, 182, 159, "SALTAR", hex16(0xFFF4DF), 1);
}

int render_nds_handle_ui_touch(GameState *gs, int tx, int ty) {
  if (gs->gameOver) {
    if (!gs->gameOverReady) return 0;
    if (!gs->gameOverMenu) {
      if (tx >= 24 && tx <= 232 && ty >= 62 && ty <= 104) {
        audio_nds_sfx(SFX_UI);
        game_retry_from_gameover(gs);
        return 1;
      }
      if (tx >= 24 && tx <= 232 && ty >= 118 && ty <= 160) {
        audio_nds_sfx(SFX_UI);
        gs->gameOverMenu = 1;
        return 1;
      }
      return 0;
    }
    for (int w = 0; w < 10; w++) {
      int col = w % 5, row = w / 5;
      int bx = 10 + col * 48, by = 60 + row * 30;
      if (tx >= bx && tx <= bx + 44 && ty >= by && ty <= by + 24) {
        if (game_can_access_world(gs, w)) {
          audio_nds_sfx(SFX_UI);
          game_load_level(gs, w * 4, 0, 0);
          return 1;
        }
        return 0;
      }
    }
    if (tx >= 78 && tx <= 178 && ty >= 134 && ty <= 166) {
      audio_nds_sfx(SFX_UI);
      gs->gameOverMenu = 0;
      return 1;
    }
    return 0;
  }

  for (int w = 0; w < 10; w++) {
    int col = w % 5;
    int row = w / 5;
    int bx = 10 + col * 48;
    int by = 43 + row * 28;
    if (tx >= bx && tx <= bx + 44 && ty >= by && ty <= by + 24) {
      if (game_can_access_world(gs, w)) {
        audio_nds_sfx(SFX_UI);
        game_load_level(gs, w * 4, 0, 0);
        return 1;
      }
      return 0;
    }
  }
  if (ty >= 108 && ty <= 132) {
    if (tx >= 10 && tx <= 124) {
      audio_nds_sfx(SFX_UI);
      game_load_level(gs, gs->levelIndex, 0, 0);
      return 1;
    }
    if (tx >= 132 && tx <= 246) {
      gs->save.muted = !gs->save.muted;
      audio_nds_set_muted(gs->save.muted);
      if (!gs->save.muted) audio_nds_sfx(SFX_UI);
      save_nds_persist(&gs->save);
      return 1;
    }
  }
  return 0;
}

void render_nds_touch_controls(int tx, int ty, uint8_t *outLeft, uint8_t *outRight, uint8_t *outJump) {
  if (ty >= 138 && ty <= 190) {
    if (tx >= 4 && tx <= 76) *outLeft = 1;
    if (tx >= 77 && tx <= 148) *outRight = 1;
    if (tx >= 150 && tx <= 252) *outJump = 1;
  }
}
