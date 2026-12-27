#include "render_nds.h"
#include <nds.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define DS_W 256
#define DS_H 192
#define SX   (256.0f / 480.0f)
#define SY   (192.0f / 270.0f)

#define FAR_H 92
#define MID_H 76
#define TREE_W 40
#define TREE_H 52
#define MAX_TREE_SLOTS 4

static u16 *g_mainVram = NULL;
static u16 *g_subFb    = NULL;

/* Backbuffer y capas pre-renderizadas por nivel (~290 KB en total de los 4 MB RAM de la DS) */
static u16 g_mainFb[DS_W * DS_H];
static u16 g_skyBuf[DS_W * DS_H];
static u16 g_farBuf[DS_W * FAR_H];
static u16 g_midBuf[DS_W * MID_H];
static u16 g_trees[MAX_TREE_SLOTS][TREE_W * TREE_H];

static int g_cachedWorld = -1;
static int g_cachedStage = -1;
static u32 g_lastHudHash = 0xFFFFFFFFu;
static int g_hudInit = 0;

/* --- Utilidades de color RGB15 opaco (BIT 15 = 1 => siempre != 0, 0 = transparente) --- */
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

static void fill_rect(u16 *buf, int bw, int bh, int x, int y, int w, int h, u16 col) {
  if (w <= 0 || h <= 0) return;
  int x1 = x < 0 ? 0 : x;
  int y1 = y < 0 ? 0 : y;
  int x2 = (x + w) > bw ? bw : (x + w);
  int y2 = (y + h) > bh ? bh : (y + h);
  for (int yy = y1; yy < y2; yy++) {
    u16 *row = buf + yy * bw;
    for (int xx = x1; xx < x2; xx++) row[xx] = col;
  }
}

static void fill_rect_alpha(u16 *buf, int x, int y, int w, int h, u32 hexCol, int alpha256) {
  if (w <= 0 || h <= 0) return;
  int x1 = x < 0 ? 0 : x;
  int y1 = y < 0 ? 0 : y;
  int x2 = (x + w) > DS_W ? DS_W : (x + w);
  int y2 = (y + h) > DS_H ? DS_H : (y + h);
  u16 src = hex16(hexCol);
  for (int yy = y1; yy < y2; yy++) {
    u16 *row = buf + yy * DS_W;
    for (int xx = x1; xx < x2; xx++) row[xx] = blend16(row[xx], src, alpha256);
  }
}

/* PRNG determinista */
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
  int lightDir; /* -1 sol izq, 1 sol der, 0 centro */
  u32 far[3];   /* mid, dark, light */
  u32 mid[3];
  u32 nearCol;
  u32 fogCol;
  int fogAlpha; /* 0..256 */
  u32 grass, grassHi, grassDk, dirt, dirtDk, dirtLit, pebble;
  u8  species[4]; /* 0=cafe 1=cacao 2=aguacate 3=cambur */
} WorldArt;

static const WorldArt WORLD_ART[10] = {
  /* 1: Cafetal Bajo — Hacienda Biscucuy */
  {{0x2B7EC9,0x5EAEE0,0xA6D8E8,0xF3F0C8},{0xFFFFFF,0xE1F0F5,0x9DC2D6},0xFFF7C2,0xFFE88C, 62,28,11,0,0,-1,{0x4D857B,0x315C58,0x74AD99},{0x3D7A3F,0x234F29,0x69B04D},0x2F612C,0xEEF6D6,96,0x559C34,0x82D14F,0x2F6921,0x6B4223,0x452812,0x8A5A32,0x997352,{0,3,2,1}},
  /* 2: El Secadero — Hacienda Villa Rosa */
  {{0x2E6DB5,0x65A4D6,0xB8DCE0,0xFAE0AE},{0xFFFAF0,0xEBDCB9,0xB0A290},0xFFE99E,0xFFD478,194,32,11,0,0, 1,{0x5C7F7C,0x3E595A,0x92AFA1},{0x587D41,0x355227,0x89AD57},0x47632D,0xFCE4B4,86,0x6FA83C,0xA3D95B,0x3E6B24,0x704726,0x4A2C16,0x916136,0xA8845E,{0,1,3,0}},
  /* 3: El Beneficio — Hacienda La Concepcion */
  {{0x3C6F8C,0x6E9EB5,0xB2CED4,0xEBD7B0},{0xF2F5F7,0xCBD6DC,0x8A9BA6},0xFFF0BF,0xFAE09B,128,26,10,0,0,-1,{0x4E6973,0x32464F,0x7A959E},{0x4A6949,0x2C442F,0x709160},0x384D35,0xE0DECE,82,0x5B7D48,0x83AB65,0x354D2B,0x594032,0x38261D,0x785946,0x8C7B6E,{0,2,1,0}},
  /* 4: La Cima — Hacienda Palo Alzado */
  {{0x2C4A6B,0x547C9C,0x95B5C9,0xDDE8ED},{0xF0F4F7,0xC4D4DE,0x7B92A3},0xF7F3DA,0xE0EEFF, 76,30,10,0,0,-1,{0x3F5569,0x243442,0x6C879E},{0x344D47,0x1C2E2A,0x567567},0x263B36,0xD4E4F0,110,0x456E5B,0x6FA185,0x274236,0x4D3C34,0x2F231E,0x6E584D,0x7F8A94,{2,0,3,2}},
  /* 5: La Quebrada de los Cafetales */
  {{0x19667A,0x3A9AA8,0x7BD1CC,0xD8F2DC},{0xF0FFFC,0xBDE3DE,0x72ADAA},0xFFFBD1,0xB4FAEB, 98,25,11,0,0,-1,{0x295C63,0x15363D,0x4F9491},{0x205947,0x10332B,0x45946E},0x194735,0xB8F2EA,100,0x3F9456,0x72CC7E,0x215E34,0x4A3D32,0x2D241C,0x6E5B4A,0x6E8E94,{3,1,0,2}},
  /* 6: El Cafetal de las Sombras (Noche) */
  {{0x06091A,0x101836,0x1F2E57,0x3D4E73},{0x425478,0x2B3757,0x161E33},0xF6F2D8,0xC4D6FF,196,30,14,1,0, 1,{0x17223D,0x0B1121,0x31446E},{0x142B2E,0x091517,0x2D5753},0x102124,0x5676A0,70,0x234D41,0x3E7D68,0x122923,0x262030,0x15111C,0x3B3347,0x59526B,{1,2,0,1}},
  /* 7: Las Montanas de la Niebla */
  {{0x2C5273,0x58829E,0x99BAC4,0xE3EEF0},{0xF5FAFC,0xCBDCE3,0x8EA7B5},0xFFFBE6,0xDCF2FA,172,27,10,0,0, 1,{0x496780,0x2A4154,0x7B9EB8},{0x3D636E,0x223B42,0x6D99A1},0x2F4F4D,0xE0EEF5,128,0x528278,0x82B8A9,0x2E4F49,0x524E48,0x33302C,0x736E66,0x949DA1,{0,2,3,0}},
  /* 8: El Gran Beneficio Cafetalero */
  {{0x292022,0x5C3E36,0x996045,0xE09F5E},{0x6E5754,0x4A3938,0x2B2021},0xFFD38A,0xFFAA54, 52,41,11,0,0,-1,{0x3D3033,0x21191B,0x6B5255},{0x4A342A,0x291C16,0x7A5642},0x362823,0xE0A26C,74,0x66503D,0x8F7255,0x3B2C20,0x362E2E,0x1F1A1A,0x544745,0x786A62,{0,1,0,1}},
  /* 9: La Tormenta de Biscucuy */
  {{0x0B111C,0x1A283B,0x2F4459,0x5C7182},{0x3D5163,0x263545,0x141E29},0xE0FBFC,0x72EFDD,190,26, 0,0,1, 1,{0x1D2B3A,0x0E161F,0x3E556E},{0x1B3033,0x0C181A,0x36595C},0x142426,0x84A8BC,80,0x2A544B,0x4A8577,0x162E29,0x2A262E,0x17151A,0x423C47,0x5F6D75,{3,0,2,3}},
  /* 10: El Corazon de la Hacienda (Atardecer epico) */
  {{0x1F183D,0x6E2C4E,0xC9533A,0xFAC45A},{0xFFE0B5,0xD98B6C,0x7D4558},0xFFF0B3,0xFFB45A,130,66,17,0,0, 0,{0x4D2B47,0x2B1629,0x94495A},{0x403B30,0x221F19,0x7A6642},0x2D3B21,0xFFC27A,92,0x659433,0x99CC4D,0x38541A,0x59341A,0x381E0E,0x804D29,0xA1754C,{0,3,1,2}},
};

/* --- Fuente bitmap 5x7 compacta --- */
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

/* Fuente mini 3x5 para el cartel de madera dentro del juego */
static const u8 FONT3X5[27][5] = {
  {0x2,0x5,0x7,0x5,0x5},{0x6,0x5,0x6,0x5,0x6},{0x3,0x4,0x4,0x4,0x3},{0x6,0x5,0x5,0x5,0x6},
  {0x7,0x4,0x6,0x4,0x7},{0x7,0x4,0x6,0x4,0x4},{0x3,0x4,0x5,0x5,0x3},{0x5,0x5,0x7,0x5,0x5},
  {0x7,0x2,0x2,0x2,0x7},{0x1,0x1,0x1,0x5,0x2},{0x5,0x5,0x6,0x5,0x5},{0x4,0x4,0x4,0x4,0x7},
  {0x5,0x7,0x7,0x5,0x5},{0x6,0x5,0x5,0x5,0x5},{0x2,0x5,0x5,0x5,0x2},{0x6,0x5,0x6,0x4,0x4},
  {0x2,0x5,0x5,0x7,0x3},{0x6,0x5,0x6,0x5,0x5},{0x3,0x4,0x2,0x1,0x6},{0x7,0x2,0x2,0x2,0x2},
  {0x5,0x5,0x5,0x5,0x7},{0x5,0x5,0x5,0x2,0x2},{0x5,0x5,0x7,0x7,0x5},{0x5,0x5,0x2,0x5,0x5},
  {0x5,0x5,0x2,0x2,0x2},{0x7,0x1,0x2,0x4,0x7},{0x0,0x0,0x0,0x0,0x0},
};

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

/* --- Sprites exactos en pixel art de js/sprites.js --- */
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

static const char *const SPR_PLAYER_IDLE[28] = {
  "......................",".......oooooo.........","......oHHHHHHo........",".....oHHHHHHHHo.......",
  ".....oRRRRRRRRo.......","...ooHHHHHHHHHHoo.....","..ohhhhhhhhhhhhhho....","...oooKKKKKKSSKoo.....",
  ".....KKKKKSSSSSSK.....",".....KKkKKSSSSKSS.....","....KKkKKsSSSSSS......","....KKk...sSSSs.......",
  "...KKk..wWWWWWWw......","...kK..AWWWWWWWw......","..pbb..AWWWWWWWw......",".prgrbpAWWWWwWWw......",
  ".pBBBBbpwWWWWww.......",".pbBbBbpDDDDDDDD......",".pBBBBbpDDDDdDDD......",".pbBbBbpDDDddDDD......",
  "..pppp.nDDddDDDDn.....",".......nDDdDDDDdn.....","........nDDDDddn......",".........T...T........",
  ".........T...T........",".........TT..TT.......","........tTT.tTT.......","......................",
};
static const char *const SPR_PLAYER_WALK[28] = {
  "......................",".......oooooo.........","......oHHHHHHo........",".....oHHHHHHHHo.......",
  ".....oRRRRRRRRo.......","...ooHHHHHHHHHHoo.....","..ohhhhhhhhhhhhhho....","...oooKKKKKKSSKoo.....",
  ".....KKKKKSSSSSSK.....",".....KKkKKSSSSKSS.....","....KKkKKsSSSSSS......","...KKk....sSSSs.......",
  "..KKk...wWWWWWWw......","..kK...AWWWWWWWw......","..pbb..AWWWWWWWw......",".prgrbpAWWWWwWWw......",
  ".pBBBBbpwWWWWww.......",".pbBbBbpDDDDDDDD......",".pBBBBbpDDDDdDDDn.....",".pbBbBbnDDDddDDDn.....",
  "..pppp.nDDddDDDDn.....",".......nDDdDDDDn......","......nDDd..dDDn......","......TT......TT......",
  ".....TT........TT.....",".....tTT......tTT.....","......................","......................",
};
static const char *const SPR_PLAYER_JUMP[28] = {
  ".......oooooo.........","......oHHHHHHo........",".....oHHHHHHHHo.......",".....oRRRRRRRRo.......",
  "...ooHHHHHHHHHHoo.....","..ohhhhhhhhhhhhhho....","...oooKKKKKKSSKoo.....",".....KKKKKSSSSSSK.....",
  ".....KKkKKSSSSKSS.....","...KKkKKsSSSSSSS......","..KKk.....sSSSs.......",".KKk...wWWWWWWwW......",
  "..kK..AWWWWWWWw.......","..pbb.AWWWWWWWw.......",".prgrbpAWWWwWWw.......",".pBBBBbpwWWWWww.......",
  ".pbBbBbpDDDDDDDD......",".pBBBBbpDDDDdDDDn.....",".pbBbBbnDDDddDDDn.....","..pppp.nDDddDDDDn.....",
  "......nDDd..dDDDn.....","......nDd....nDDn.....","......TT......TT......",".....tTT......tT......",
  "......................","......................","......................","......................",
};

static u16 snake_pal(char c) {
  switch (c) {
    case 'X': return hex16(0x173314); case 'G': return hex16(0x3C9E35); case 'L': return hex16(0x79D448);
    case 'D': return hex16(0x246624); case 'Y': return hex16(0xE8DF7A); case 'E': return hex16(0xFFF3A1);
    case 'K': return hex16(0x121212); case 'R': return hex16(0xE03131);
    default: return 0;
  }
}
static const char *const SPR_SNAKE_0[12] = {
  "..............XXXXX...",".............XLGGGLX..","............XGGKEKGGX.","............XGGGGGGGRR",
  "....XXXXX...XGGYGGXX..","..XXLGGGLXXXXGGDGGX...",".XGGDGGGDGGGLGGGGGX...","XGLGGDDGGGLGGGDDGGX...",
  "XXYYXXYYYYXXYYYYXX....","..XX..XXXX..XXXX......","......................","......................",
};
static const char *const SPR_SNAKE_1[12] = {
  "..............XXXXX...",".............XLGGGLX..","............XGGKEKGGX.","............XGGGGGGGR.",
  "...XXXXX....XGGYGGXX..",".XXLGGGLXXXXXGGDGGX...","XGGDGGGGDGGGLGGGGGX...","XGLGGGDDGGGLGGDDGGX...",
  ".XYYYYXXYYYYXXYYYXX...","..XXXX..XXXX..XXX.....","......................","......................",
};
static const char *const SPR_SNAKE_COIL[12] = {
  "......................","......................","......XXXXXXXXXX......","....XXLGGDGGGLGGXX....",
  "...XGGDGGGGGDGGKGGX...","..XGLGGXXXXXXGGDKGGX..",".XGGDGGXYYYYXGGDGGX...",".XGLGGGLGGGGGLGGDGGX..",
  "..XXGGGDDGGGGGDDGXX...","...XXXXXXXXXXXXXXX....","......................","......................",
};

static u16 worm_pal(char c) {
  switch (c) {
    case 'O': return hex16(0x3B3532); case 'W': return hex16(0xFAF7F0); case 'C': return hex16(0xFFFFFF);
    case 'S': return hex16(0xD4CBC1); case 'E': return hex16(0x1F1918); case 'P': return hex16(0xD9B1A3);
    default: return 0;
  }
}
static const char *const SPR_WORM_0[10] = {
  "...O..O..O..O..O......","..OCOOWOOWOOWOOWOO....",".OWCWWWWCWWWWCWWCWO...",".OWWWWWWWWWWWWWEWWO...",
  "OOWWSWWWSWWWSWWWPWO...","OWWWSSWWSSWWSSWWSSO...",".OPO.OPO.OPO.OPO.OO...","..O...O...O...O.......",
  "......................","......................",
};
static const char *const SPR_WORM_1[10] = {
  "......O..O..O.........","....OWCWOOWCWOO.......","..OOWWWWWWWWWWWOO.....",".OCWWWWWCWWWWCWCWO....",
  ".OWWWWWWWWWWWWWEWWO...","OWWSSWWSSWWSSWWWPWO...",".OOWSOOWSOOWSOOWSSO...","..OPO.OO..OO..OPO.....",
  "......................","......................",
};

static u16 bird_pal(char c) {
  switch (c) {
    case 'O': return hex16(0x1F1512); case 'B': return hex16(0x2D6A9F); case 'L': return hex16(0x63B3ED);
    case 'D': return hex16(0x1A4266); case 'Y': return hex16(0xF5B025); case 'R': return hex16(0xE03124);
    case 'W': return hex16(0xFFF8EB);
    default: return 0;
  }
}
static const char *const SPR_BIRD_0[11] = {
  "....OOOO..........","...OLLLLOO........","..OLBBBBBLOO......","...ODDBBBBBBOOO...",
  "....OBBBBRRBWOOY..","..OOBBBBBBBBBOYYY.",".OLDBBBBBBBBROOY..","OOBBBBBBBBBBOO....",
  "..OOOOOOOOOOO.....","....O...O.........","..................",
};
static const char *const SPR_BIRD_1[11] = {
  "..................","..................",".......OOOOO......",".....OOBBBBBBOO...",
  "..OOOBBBBRRBWOOY..",".OLDBBBBBBBBBOYYY.","OOBBBBBBBBBBROOY..","..OOOBBBBBBBBOO...",
  "...OLLLLBBOOO.....","..OLLDDLOO........","...OOOOO..........",
};

/* Saco de cafe de yute redondeado con hojas verdes y cerezas rojas (14x16) */
static u16 sack_pal(char c) {
  switch (c) {
    case 'X': return hex16(0x4E3219); /* Contorno */
    case 'B': return hex16(0xE6C792); /* Yute luz */
    case 'b': return hex16(0xCC9F62); /* Yute medio */
    case 's': return hex16(0xA67B43); /* Yute sombra */
    case 'T': return hex16(0x8C5E2A); /* Cuerda */
    case 'G': return hex16(0x52B038); /* Hoja cafe */
    case 'g': return hex16(0x2F7021); /* Hoja sombra */
    case 'R': return hex16(0xE03124); /* Cereza */
    case 'W': return hex16(0xFFF0EB); /* Brillo cereza */
    default: return 0;
  }
}
static const char *const SPR_SACK[16] = {
  "...XX.XX.XX...",
  "..XBBXBBXBBX..",
  "...XTTTTTTX...",
  "..XBBBBBBBBX..",
  ".XBBBBBBbBBbX.",
  "XBBBgGGBbGGbBX",
  "XBBbGgGRWGGbsX",
  "XBBbbGGRRggbsX",
  "XBBbBBBrrbbbsX",
  "XBBbsBBBBbbbsX",
  "XBBbXXsXXsXXsX",
  "XBBbsbXbsbXbsX",
  "XBBbXXsXXsXXsX",
  ".XbbssbbbbssX.",
  "..XssssssssX..",
  "...XXXXXXXX...",
};

/* Cereza de cafe brillante (8x9) */
static const char *const SPR_CHERRY[9] = {
  "....ggG.",
  "...gGGG.",
  "...s....",
  "..sRR...",
  ".RWRrR..",
  ".RRRRrR.",
  "..rRRRr.",
  "...rrr..",
  "........",
};
static u16 cherry_pal(char c) {
  switch (c) {
    case 'G': return hex16(0x6DB33F); case 'g': return hex16(0x3D7522);
    case 's': return hex16(0x593718); case 'R': return hex16(0xE03124);
    case 'r': return hex16(0x991A12); case 'W': return hex16(0xFFC9C4);
    default: return 0;
  }
}

/* Corazon pixel art (11x10) */
static void blit_heart(u16 *buf, int bw, int bh, int x, int y, int full) {
  static const char *const H[10] = {
    "..XX...XX..",
    ".XRRX.XRRX.",
    "XWRRRRRRRRX",
    "XWRRRRRRRrX",
    "XRRRRRRRRrX",
    ".XRRRRRRrX.",
    "..XRRRRrX..",
    "...XRrrX...",
    "....XrX....",
    ".....X.....",
  };
  u16 cOut = full ? hex16(0x590D16) : hex16(0x21150F);
  u16 cMid = full ? hex16(0xE63946) : hex16(0x4F392E);
  u16 cDrk = full ? hex16(0xA4161A) : hex16(0x382720);
  u16 cHi  = full ? hex16(0xFFB3BA) : hex16(0x6B5044);
  for (int r = 0; r < 10; r++) {
    for (int k = 0; k < 11; k++) {
      char ch = H[r][k];
      if (ch == '.') continue;
      u16 col = (ch == 'X') ? cOut : (ch == 'W') ? cHi : (ch == 'r') ? cDrk : cMid;
      put_px(buf, bw, bh, x + k, y + r, col);
    }
  }
}

static void blit_ascii_sprite(u16 *buf, const char *const *rows, int sw, int sh,
                              int dx, int dy, u16 (*pal)(char), int flipX, int scaleX, int scaleY) {
  for (int r = 0; r < sh; r++) {
    const char *row = rows[r];
    for (int c = 0; c < sw; c++) {
      char ch = row[flipX ? (sw - 1 - c) : c];
      if (ch == '.' || ch == ' ') continue;
      u16 col = pal(ch);
      if (!col) continue;
      if (scaleX == 1 && scaleY == 1) {
        put_px(buf, DS_W, DS_H, dx + c, dy + r, col);
      } else {
        fill_rect(buf, DS_W, DS_H, dx + c * scaleX, dy + r * scaleY, scaleX, scaleY, col);
      }
    }
  }
}

/* Version escalada flotante solo para el poder Gigante */
static void blit_ascii_scaled(u16 *buf, const char *const *rows, int sw, int sh,
                              int dx, int dy, int dw, int dh, u16 (*pal)(char), int flipX) {
  for (int yy = 0; yy < dh; yy++) {
    int sr = (yy * sh) / dh;
    const char *row = rows[sr];
    for (int xx = 0; xx < dw; xx++) {
      int sc = (xx * sw) / dw;
      if (flipX) sc = sw - 1 - sc;
      char ch = row[sc];
      if (ch == '.' || ch == ' ') continue;
      u16 col = pal(ch);
      if (col) put_px(buf, DS_W, DS_H, dx + xx, dy + yy, col);
    }
  }
}

/* --- Pre-render de flora venezolana organica (leafCluster) --- */
static void leaf_cluster(u16 *buf, int bw, int bh, int cx, int cy, int rx, int ry,
                         u32 dk, u32 md, u32 lt, u32 hi) {
  u16 cDk = hex16(dk), cMd = hex16(md), cLt = hex16(lt), cHi = hex16(hi);
  for (int y = cy - ry; y <= cy + ry; y++) {
    float ny = (float)(y - cy) / (float)ry;
    for (int x = cx - rx; x <= cx + rx; x++) {
      float nx = (float)(x - cx) / (float)rx;
      float d2 = nx * nx + ny * ny;
      if (d2 > 1.0f) continue;
      float jit = sinf(x * 0.7f + y * 0.9f) * 0.14f;
      if (d2 > 0.92f + jit) continue;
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
  if (species == 0) { /* Cafeto frondoso con cerezas rojas y verdes */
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
  } else if (species == 1) { /* Cacao con mazorcas amarillas/naranjas en el tronco */
    fill_rect(buf, TREE_W, TREE_H, cx - 3, TREE_H - 26, 6, 26, hex16(0x4A2E1B));
    fill_rect(buf, TREE_W, TREE_H, cx - 1, TREE_H - 26, 2, 26, hex16(0x784E32));
    leaf_cluster(buf, TREE_W, TREE_H, cx - 7, TREE_H - 31, 11, 9, 0x1B4A23, 0x307834, 0x59AD44, 0x8CD45E);
    leaf_cluster(buf, TREE_W, TREE_H, cx + 7, TREE_H - 30, 10, 8, 0x1B4A23, 0x2B6B2E, 0x4E993C, 0x7EC251);
    leaf_cluster(buf, TREE_W, TREE_H, cx, TREE_H - 38, 10, 7, 0x215928, 0x3B8A3A, 0x67BA4A, 0x9AE06E);
    fill_rect(buf, TREE_W, TREE_H, cx - 5, TREE_H - 17, 3, 5, hex16(0xE89B2D));
    put_px(buf, TREE_W, TREE_H, cx - 4, TREE_H - 16, hex16(0xFFE066));
    fill_rect(buf, TREE_W, TREE_H, cx + 2, TREE_H - 13, 3, 5, hex16(0xC95B24));
    put_px(buf, TREE_W, TREE_H, cx + 3, TREE_H - 12, hex16(0xF59F47));
  } else if (species == 2) { /* Aguacate alto con frutos en forma de pera */
    fill_rect(buf, TREE_W, TREE_H, cx - 3, TREE_H - 28, 6, 28, hex16(0x52341F));
    fill_rect(buf, TREE_W, TREE_H, cx - 1, TREE_H - 28, 2, 28, hex16(0x825737));
    leaf_cluster(buf, TREE_W, TREE_H, cx, TREE_H - 34, 15, 11, 0x163820, 0x265E33, 0x4B8F4C, 0x79BD6B);
    leaf_cluster(buf, TREE_W, TREE_H, cx - 9, TREE_H - 29, 9, 8, 0x163820, 0x245930, 0x458546, 0x70B362);
    leaf_cluster(buf, TREE_W, TREE_H, cx + 9, TREE_H - 29, 9, 8, 0x14331C, 0x204F2B, 0x3D783F, 0x629E56);
    leaf_cluster(buf, TREE_W, TREE_H, cx, TREE_H - 42, 10, 6, 0x1D4728, 0x2F703D, 0x56A354, 0x89CC76);
    for (int i = 0; i < 6; i++) {
      int ax = cx - 9 + (i * 4) + (i % 2);
      int ay = TREE_H - 28 - (i % 3) * 5;
      fill_rect(buf, TREE_W, TREE_H, ax, ay, 2, 3, hex16(0x2F4F24));
      put_px(buf, TREE_W, TREE_H, ax, ay + 1, hex16(0x70993D));
    }
  } else { /* Mata de cambur con hojas largas arqueadas y racimo amarillo */
    fill_rect(buf, TREE_W, TREE_H, cx - 3, TREE_H - 24, 6, 24, hex16(0x3D6E2E));
    fill_rect(buf, TREE_W, TREE_H, cx - 1, TREE_H - 24, 2, 24, hex16(0x6BA346));
    /* Hojas arqueadas */
    for (int i = 0; i < 18; i++) {
      int dy = -(i / 2) + (i * i) / 48;
      fill_rect(buf, TREE_W, TREE_H, cx - 2 - i, TREE_H - 24 + dy, 2, 4, hex16(i < 9 ? 0x5CA832 : 0x3B7A21));
      fill_rect(buf, TREE_W, TREE_H, cx + i, TREE_H - 24 + dy, 2, 4, hex16(i < 9 ? 0x76C944 : 0x4C942B));
      if (i < 12) {
        fill_rect(buf, TREE_W, TREE_H, cx - 1 - i, TREE_H - 29 - i / 3 + (i * i) / 55, 2, 3, hex16(0x8BE055));
        fill_rect(buf, TREE_W, TREE_H, cx + i, TREE_H - 29 - i / 3 + (i * i) / 55, 2, 3, hex16(0x68BA3A));
      }
    }
    /* Racimo de cambures amarillos y bellota morada */
    fill_rect(buf, TREE_W, TREE_H, cx + 3, TREE_H - 20, 4, 8, hex16(0xF5CF3B));
    fill_rect(buf, TREE_W, TREE_H, cx + 4, TREE_H - 19, 2, 6, hex16(0xFFF099));
    fill_rect(buf, TREE_W, TREE_H, cx + 4, TREE_H - 12, 2, 3, hex16(0x7A2E4D));
  }
}

/* --- Pre-render de cielo, sol/luna, estrellas, nubes, relampago y montanas con sombreado real --- */
static void draw_cloud(u16 *buf, int cx, int cy, int w, int h, const u32 c[3]) {
  u16 cHi = hex16(c[0]), cMid = hex16(c[1]), cDk = hex16(c[2]);
  int lobes = 4;
  for (int i = 0; i < lobes; i++) {
    int lx = cx - w / 3 + (i * w) / (lobes + 1) + (i % 2) * 3;
    int ly = cy - ((i == 1 || i == 2) ? h / 3 : 0);
    int rx = w / 4 + ((i == 1) ? 4 : 0);
    int ry = h / 2 + ((i == 1) ? 2 : 0);
    for (int y = ly - ry; y <= cy + h / 2; y++) {
      for (int x = lx - rx; x <= lx + rx; x++) {
        float nx = (float)(x - lx) / (float)rx;
        float ny = (float)(y - ly) / (float)ry;
        if (nx * nx + ny * ny <= 1.0f) {
          u16 col = (y < ly - ry / 4) ? cHi : (y > cy + h / 6) ? cDk : cMid;
          put_px(buf, DS_W, DS_H, x, y, col);
        }
      }
    }
  }
}

static void build_mtn_layer(u16 *buf, int h, float baseH, float amp1, float amp2, float amp3,
                            const u32 pal[3], u32 fogCol, int fogAlpha, int lightDir, u32 seed) {
  memset(buf, 0, DS_W * h * sizeof(u16));
  u16 cMid = hex16(pal[0]), cDk = hex16(pal[1]), cLt = hex16(pal[2]);
  u16 cFog = hex16(fogCol);
  float ph1 = (float)(seed & 0xFF) * 0.05f;
  float ph2 = (float)((seed >> 8) & 0xFF) * 0.09f;
  float heights[DS_W];
  for (int x = 0; x < DS_W; x++) {
    float a = (float)x * (6.28318f / (float)DS_W);
    float val = baseH + sinf(a * 2.0f + ph1) * amp1
                      + sinf(a * 5.0f + ph2) * amp2
                      + cosf(a * 9.0f + ph1) * amp3;
    heights[x] = val;
  }
  for (int x = 0; x < DS_W; x++) {
    int topY = h - (int)heights[x];
    if (topY < 2) topY = 2;
    float slope = heights[(x + 1) & 255] - heights[(x - 1) & 255];
    int lit = (lightDir < 0) ? (slope > 0.35f) : (lightDir > 0) ? (slope < -0.35f) : (fabsf(slope) < 0.8f);
    int shd = (lightDir < 0) ? (slope < -0.35f) : (lightDir > 0) ? (slope > 0.35f) : (fabsf(slope) > 1.8f);
    u16 baseCol = lit ? cLt : (shd ? cDk : cMid);
    for (int y = topY; y < h; y++) {
      int depth = y - topY;
      u16 col = baseCol;
      if (depth < 2 && lit) col = blend16(col, 0xFFFF, 60);
      if (depth > 14 && depth < 32 && ((x + y) & 3) == 0 && !lit) col = cDk;
      /* Neblina atmosferica suave hacia la base */
      int fAmt = (fogAlpha * depth) / (h > 0 ? h : 1);
      if (fAmt > fogAlpha) fAmt = fogAlpha;
      buf[y * DS_W + x] = blend16(col, cFog, fAmt);
    }
  }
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

  /* 1. Cielo en degradado suave de 4 paradas */
  for (int y = 0; y < DS_H; y++) {
    float p = (float)y / (float)(DS_H - 28);
    if (p > 1.0f) p = 1.0f;
    u16 col;
    if (p < 0.33f) col = lerp_hex(art->sky[0], art->sky[1], p / 0.33f);
    else if (p < 0.66f) col = lerp_hex(art->sky[1], art->sky[2], (p - 0.33f) / 0.33f);
    else col = lerp_hex(art->sky[2], art->sky[3], (p - 0.66f) / 0.34f);
    u16 *row = g_skyBuf + y * DS_W;
    for (int x = 0; x < DS_W; x++) row[x] = col;
  }

  /* Estrellas titilantes en Mundo 6 (noche) */
  if (art->isMoon) {
    for (int i = 0; i < 42; i++) {
      int sx = (int)(rng_f(&seed) * DS_W);
      int sy = (int)(rng_f(&seed) * 95);
      put_px(g_skyBuf, DS_W, DS_H, sx, sy, (i % 4 == 0) ? hex16(0xFFF6C2) : hex16(0xC8DCFF));
    }
  }

  /* Sol o Luna redonda con halo suave */
  if (art->orbR > 0) {
    int gr = art->orbR + 14;
    for (int y = art->orbY - gr; y <= art->orbY + gr; y++) {
      for (int x = art->orbX - gr; x <= art->orbX + gr; x++) {
        if ((unsigned)x >= DS_W || (unsigned)y >= DS_H) continue;
        int dx = x - art->orbX, dy = y - art->orbY;
        int d2 = dx * dx + dy * dy;
        if (d2 <= art->orbR * art->orbR) {
          g_skyBuf[y * DS_W + x] = hex16(art->orbCol);
        } else if (d2 <= gr * gr) {
          float fall = 1.0f - sqrtf((float)d2 - (float)(art->orbR * art->orbR)) / 15.0f;
          if (fall > 0.0f) g_skyBuf[y * DS_W + x] = blend_hex(g_skyBuf[y * DS_W + x], art->orbGlow, (int)(fall * 85));
        }
      }
    }
    if (art->isMoon) {
      fill_rect(g_skyBuf, DS_W, DS_H, art->orbX - 4, art->orbY - 2, 3, 3, hex16(0xCFC9A8));
      fill_rect(g_skyBuf, DS_W, DS_H, art->orbX + 2, art->orbY + 3, 4, 3, hex16(0xCFC9A8));
    }
  }

  /* Relampago bifurcado de fondo (Mundo 9 Tormenta) */
  if (art->hasBolt) {
    int bx = 178, by = 8;
    for (int i = 0; i < 12; i++) {
      int nx = bx + ((i % 2 == 0) ? -4 : 6);
      int ny = by + 7;
      for (int t = 0; t <= 8; t++) {
        int px = bx + ((nx - bx) * t) / 8;
        int py = by + ((ny - by) * t) / 8;
        put_px(g_skyBuf, DS_W, DS_H, px, py, hex16(0xE0FBFC));
        put_px(g_skyBuf, DS_W, DS_H, px + 1, py, hex16(0x72EFDD));
      }
      bx = nx; by = ny;
    }
  }

  /* 3 siluetas de nubes con volumen */
  draw_cloud(g_skyBuf, 44 + st * 9, 44, 46, 12, art->cloud);
  draw_cloud(g_skyBuf, 146 - st * 6, 32, 54, 14, art->cloud);
  draw_cloud(g_skyBuf, 218 - st * 5, 52, 42, 11, art->cloud);

  /* 2. Montanas lejanas y lomas cafetaleras medias (256px seamless wrap) */
  build_mtn_layer(g_farBuf, FAR_H, 52.0f + st * 2, 16.0f, 8.0f, 4.0f, art->far, art->fogCol, art->fogAlpha, art->lightDir, seed + 11);
  build_mtn_layer(g_midBuf, MID_H, 36.0f, 12.0f, 6.0f, 3.0f, art->mid, art->fogCol, (art->fogAlpha * 2) / 3, art->lightDir, seed + 47);

  /* 3. Flora venezolana organica (4 arboles distintos del mundo) */
  for (int i = 0; i < MAX_TREE_SLOTS; i++) {
    build_tree_sprite(g_trees[i], art->species[i], seed + i * 97);
  }
}

static void blit_wrap_layer(u16 *dst, const u16 *src, int lh, int scrollX, int dstY) {
  int ox = ((scrollX % DS_W) + DS_W) % DS_W;
  for (int y = 0; y < lh; y++) {
    int sy = dstY + y;
    if ((unsigned)sy >= DS_H) continue;
    const u16 *sr = src + y * DS_W;
    u16 *dr = dst + sy * DS_W;
    for (int x = 0; x < DS_W; x++) {
      u16 p = sr[(x + ox) & 255];
      if (p) dr[x] = p;
    }
  }
}

static void blit_buf_sprite(u16 *dst, const u16 *src, int sw, int sh, int dx, int dy) {
  for (int y = 0; y < sh; y++) {
    int sy = dy + y;
    if ((unsigned)sy >= DS_H) continue;
    const u16 *sr = src + y * sw;
    u16 *dr = dst + sy * DS_W;
    for (int x = 0; x < sw; x++) {
      int sx = dx + x;
      if ((unsigned)sx >= DS_W) continue;
      u16 p = sr[x];
      if (p) dr[sx] = p;
    }
  }
}

/* --- API publica --- */
void render_nds_init(void) {
  videoSetMode(MODE_5_2D);
  vramSetBankA(VRAM_A_MAIN_BG);
  int bgMain = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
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

  float camX = gs->camX + (gs->shakeTimer > 0.0f ? sinf(gs->time * 90.0f) * gs->shakeMag : 0.0f);
  float camY = -gs->camY;
  int gy = (int)((lvl->groundY + camY) * SY);
  if (gy > DS_H - 12) gy = DS_H - 12;

  /* 1. Cielo pre-renderizado (ultra rapido con dmaCopy) */
  dmaCopy(g_skyBuf, g_mainFb, DS_W * DS_H * sizeof(u16));

  /* 2. Montanas lejanas y lomas medias en parallax suave */
  blit_wrap_layer(g_mainFb, g_farBuf, FAR_H, (int)(camX * 0.14f), gy - FAR_H + 8);
  blit_wrap_layer(g_mainFb, g_midBuf, MID_H, (int)(camX * 0.30f), gy - MID_H + 10);

  /* 3. Arboles venezolanos (cafe, cacao, aguacate, cambur) */
  int treeSpacing = 74;
  int startTile = (int)((camX * 0.45f) / treeSpacing) - 1;
  for (int i = startTile; i < startTile + 6; i++) {
    int bx = (int)(i * treeSpacing - camX * 0.45f) + ((i * 19) & 15);
    if (bx < -TREE_W || bx > DS_W) continue;
    blit_buf_sprite(g_mainFb, g_trees[((i % MAX_TREE_SLOTS) + MAX_TREE_SLOTS) % MAX_TREE_SLOTS],
                    TREE_W, TREE_H, bx, gy - TREE_H + 6);
  }

  /* 4. Suelo texturizado con pasto, raices, tierra en capas y piedritas */
  u16 cDirt = hex16(art->dirt), cDirtDk = hex16(art->dirtDk), cDirtLt = hex16(art->dirtLit);
  u16 cPeb = hex16(art->pebble), cGrass = hex16(art->grass), cGrassHi = hex16(art->grassHi), cGrassDk = hex16(art->grassDk);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy, DS_W, DS_H - gy, cDirt);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy, DS_W, 3, cGrassHi);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy + 3, DS_W, 3, cGrass);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy + 6, DS_W, 2, cGrassDk);
  fill_rect(g_mainFb, DS_W, DS_H, 0, gy + 16, DS_W, DS_H - (gy + 16), cDirtDk);
  int scrollG = (int)(camX * SX);
  for (int x = 0; x < DS_W; x++) {
    int wx = x + scrollG;
    if ((wx & 7) == 0 || (wx & 7) == 3) put_px(g_mainFb, DS_W, DS_H, x, gy + 8, cGrassDk);
    if ((wx % 13) == 0) fill_rect(g_mainFb, DS_W, DS_H, x, gy + 10 + (wx % 5), 2, 2, cDirtLt);
    if ((wx % 19) == 0) fill_rect(g_mainFb, DS_W, DS_H, x, gy + 18 + (wx % 7), 3, 2, cPeb);
  }

  /* Barrancos y rios animados */
  for (int i = 0; i < lvl->gapCount; i++) {
    const LevelGap *g = &lvl->gaps[i];
    int gx = (int)((g->x1 - camX) * SX);
    int gw = (int)((g->x2 - g->x1) * SX);
    if (gx + gw < 0 || gx >= DS_W) continue;
    fill_rect(g_mainFb, DS_W, DS_H, gx, gy, gw, DS_H - gy, hex16(g->isRiver ? 0x0B3954 : 0x120A07));
    fill_rect(g_mainFb, DS_W, DS_H, gx - 2, gy, 2, DS_H - gy, cDirtDk);
    fill_rect(g_mainFb, DS_W, DS_H, gx + gw, gy, 2, DS_H - gy, cDirtDk);
    if (g->isRiver) {
      fill_rect(g_mainFb, DS_W, DS_H, gx, gy + 2, gw, 3, hex16(0x48CAE4));
      int waveOff = ((int)(gs->time * 24.0f)) % 12;
      for (int wx = gx + waveOff; wx < gx + gw - 3; wx += 12) {
        fill_rect(g_mainFb, DS_W, DS_H, wx, gy + 2, 5, 1, hex16(0xCAF0F8));
      }
    }
  }

  /* 5. Cartel de madera real con nombre de la Hacienda legible */
  int signX = (int)((10.0f - camX) * SX);
  if (signX > -84 && signX < DS_W) {
    fill_rect(g_mainFb, DS_W, DS_H, signX + 8, gy - 44, 4, 44, hex16(0x3D220F));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 9, gy - 44, 2, 44, hex16(0x693E1E));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 62, gy - 44, 4, 44, hex16(0x3D220F));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 63, gy - 44, 2, 44, hex16(0x693E1E));
    fill_rect(g_mainFb, DS_W, DS_H, signX, gy - 58, 74, 22, hex16(0x4A2912));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 1, gy - 57, 72, 20, hex16(0x8C582B));
    fill_rect(g_mainFb, DS_W, DS_H, signX + 3, gy - 55, 68, 16, hex16(0xF5E3BD));
    /* Clavos en las esquinas */
    put_px(g_mainFb, DS_W, DS_H, signX + 4, gy - 54, hex16(0x3D220F));
    put_px(g_mainFb, DS_W, DS_H, signX + 69, gy - 54, hex16(0x3D220F));
    put_px(g_mainFb, DS_W, DS_H, signX + 4, gy - 41, hex16(0x3D220F));
    put_px(g_mainFb, DS_W, DS_H, signX + 69, gy - 41, hex16(0x3D220F));
    draw_mini_text(g_mainFb, signX + 6, gy - 53, lvl->signTop, hex16(0x45240E));
    draw_mini_text(g_mainFb, signX + 6, gy - 46, lvl->signBottom, hex16(0x9C2F1E));
  }

  /* 6. Plataformas texturizadas */
  for (int i = 0; i < lvl->platformCount && i < MAX_PLATS_RT; i++) {
    const LevelPlatform *lp = &lvl->platforms[i];
    const PlatRT *rt = &gs->plats[i];
    if (rt->fallen) continue;
    int px = (int)((rt->x - camX) * SX);
    int py = (int)((rt->y + camY) * SY);
    int pw = (int)(rt->w * SX + 0.5f);
    int ph = (int)(rt->h * SY + 0.5f);
    if (ph < 6) ph = 6;
    if (px + pw < 0 || px >= DS_W) continue;

    if ((lp->flags & 16) && !rt->ghostSolid) {
      fill_rect_alpha(g_mainFb, px, py, pw, ph, 0x9D4EDD, 70);
      continue;
    }
    if (lp->switchIdx >= 0 && !rt->ghostSolid) {
      fill_rect_alpha(g_mainFb, px, py, pw, ph, 0xFFD166, 65);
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

    fill_rect(g_mainFb, DS_W, DS_H, px, py, pw, ph, hex16(dk));
    fill_rect(g_mainFb, DS_W, DS_H, px + 1, py + 1, pw - 2, ph - 2, hex16(base));
    fill_rect(g_mainFb, DS_W, DS_H, px + 1, py + 1, pw - 2, 2, hex16(hi));
    /* Vetas/remaches/rayas */
    for (int xx = px + 8; xx < px + pw - 3; xx += 10) {
      fill_rect(g_mainFb, DS_W, DS_H, xx, py + 2, 1, ph - 3, hex16(dk));
    }
    if (lp->type == PLAT_CONVEYOR) {
      int ao = ((int)(gs->time * 28.0f)) % 8;
      for (int xx = px + ao; xx < px + pw - 4; xx += 8) {
        fill_rect(g_mainFb, DS_W, DS_H, xx, py + 3, 3, 2, hex16(0xFFD166));
      }
    }
  }

  /* 7. Hazards */
  for (int i = 0; i < lvl->hazardCount && i < MAX_HAZARD_RT; i++) {
    const LevelHazard *hz = &lvl->hazards[i];
    int hx = (int)((hz->x - camX) * SX);
    int hw = (int)(hz->w * SX + 0.5f);
    if (hx + hw < -6 || hx >= DS_W + 6) continue;
    if (hz->kind == 0) {
      fill_rect_alpha(g_mainFb, hx, (int)((hz->y + camY) * SY), hw, (int)(hz->h * SY), 0x48CAE4, 150);
    } else if (gs->hazardPhase[i] >= 1) {
      float hy = ((hz->kind == 1 || hz->kind == 2) ? (hz->y - hz->h) : hz->y) + camY;
      u32 hc = (hz->kind == 4) ? 0xFFFFA0 : (hz->kind == 3 ? 0xD90429 : 0x72EFDD);
      fill_rect_alpha(g_mainFb, hx, (int)(hy * SY), hw, (int)(hz->h * SY * gs->hazardVal[i]), hc, 200);
    }
  }

  /* 8. Sacos de cafe de yute reales */
  for (int i = 0; i < lvl->sackCount && i < MAX_SACKS_RT; i++) {
    if (gs->sacks[i].broken) continue;
    const LevelSack *sk = &lvl->sacks[i];
    int sx = (int)((sk->x - camX) * SX);
    int sy = (int)((sk->y + camY) * SY);
    if (sx < -20 || sx >= DS_W + 20) continue;
    if (sk->powerUp) {
      fill_rect_alpha(g_mainFb, sx - 2, sy - 2, 18, 20, sk->powerUp == PU_SPEED ? 0x6DD5FA : 0xFFE46B,
                      110 + (int)(sinf(gs->time * 8.0f) * 40.0f));
    }
    blit_ascii_sprite(g_mainFb, SPR_SACK, 14, 16, sx, sy, sack_pal, 0, 1, 1);
  }

  /* 9. Cerezas brillantes animadas */
  for (int i = 0; i < lvl->cherryCount && i < MAX_CHERRY_RT; i++) {
    if (gs->cherries[i].collected) continue;
    int cx = (int)((lvl->cherries[i].x - camX) * SX);
    int cy = (int)((lvl->cherries[i].y + sinf(gs->time * 4.5f + i) * 2.0f + camY) * SY);
    if (cx < -10 || cx >= DS_W + 10) continue;
    blit_ascii_sprite(g_mainFb, SPR_CHERRY, 8, 9, cx, cy, cherry_pal, 0, 1, 1);
  }

  /* 10. Checkpoint */
  int cpx = (int)((lvl->checkpointX - camX) * SX);
  int cpy = (int)((lvl->checkpointY + camY) * SY);
  if (cpx > -16 && cpx < DS_W + 16) {
    fill_rect(g_mainFb, DS_W, DS_H, cpx, cpy - 28, 3, 28, hex16(0x5D391C));
    fill_rect(g_mainFb, DS_W, DS_H, cpx + 3, cpy - 26, 12, 8, hex16(gs->checkpointActive ? 0xE03124 : 0x8A7968));
    if (gs->checkpointActive) fill_rect(g_mainFb, DS_W, DS_H, cpx + 5, cpy - 24, 3, 3, hex16(0xFFD166));
  }

  /* 11. Meta / Mata de cambur */
  int gx = (int)((lvl->goal.x - camX) * SX);
  int goalY = (int)((lvl->goal.y + camY) * SY);
  if (lvl->goal.goalType == GOAL_SIMPLE && gx > -40 && gx < DS_W + 10) {
    fill_rect(g_mainFb, DS_W, DS_H, gx, goalY - 40, 4, 40, hex16(0x5D391C));
    fill_rect(g_mainFb, DS_W, DS_H, gx + 24, goalY - 40, 4, 40, hex16(0x5D391C));
    fill_rect(g_mainFb, DS_W, DS_H, gx - 3, goalY - 46, 34, 8, hex16(0xB84A2D));
    fill_rect(g_mainFb, DS_W, DS_H, gx - 2, goalY - 45, 32, 2, hex16(0xFFE46B));
  } else if (lvl->goal.goalType == GOAL_BANANA && gx > -30 && gx < DS_W + 30) {
    int ty = (int)((lvl->goal.topY + camY) * SY);
    fill_rect(g_mainFb, DS_W, DS_H, gx, ty, 7, goalY - ty, hex16(0x4D8A2D));
    fill_rect(g_mainFb, DS_W, DS_H, gx + 2, ty, 2, goalY - ty, hex16(0x76C944));
    leaf_cluster(g_mainFb, DS_W, DS_H, gx - 6, ty, 12, 5, 0x2F691A, 0x55A32E, 0x76C944, 0xB3EB65);
    leaf_cluster(g_mainFb, DS_W, DS_H, gx + 12, ty + 2, 12, 5, 0x2F691A, 0x55A32E, 0x76C944, 0xB3EB65);
    fill_rect(g_mainFb, DS_W, DS_H, gx - 5, ty + 6, 5, 9, hex16(0xFFE46B));
  }

  /* 12. Enemigos reales en pixel art (serpiente, gusano peludo blanco, pajaro) */
  for (int i = 0; i < lvl->enemyCount && i < MAX_ENEMIES_RT; i++) {
    const EnemyRT *e = &gs->enemies[i];
    if (e->state == 2) continue;
    const LevelEnemy *le = &lvl->enemies[i];
    int ex = (int)((e->x - camX) * SX) - 3;
    int ey = (int)((e->y + camY) * SY) - 3;
    if (ex < -24 || ex >= DS_W + 24) continue;
    int flip = (e->facing < 0);
    int frame = ((int)(gs->time * 6.0f + i) & 1);
    if (le->kind == ENEMY_SNAKE) {
      const char *const *spr = (e->state == 1) ? SPR_SNAKE_COIL : (frame ? SPR_SNAKE_1 : SPR_SNAKE_0);
      blit_ascii_sprite(g_mainFb, spr, 22, 12, ex, ey, snake_pal, flip, 1, 1);
    } else if (le->kind == ENEMY_WORM) {
      blit_ascii_sprite(g_mainFb, frame ? SPR_WORM_1 : SPR_WORM_0, 22, 10, ex, ey + 1, worm_pal, flip, 1, 1);
    } else {
      blit_ascii_sprite(g_mainFb, frame ? SPR_BIRD_1 : SPR_BIRD_0, 18, 11, ex, ey, bird_pal, flip, 1, 1);
    }
  }

  /* 13. Jefe */
  if (gs->boss.active && !gs->boss.defeated && gs->boss.state != 0) {
    int bx = (int)((gs->boss.x - camX) * SX);
    int by = (int)((gs->boss.y + camY) * SY);
    int bw = (int)(gs->boss.w * SX);
    int bh = (int)(gs->boss.h * SY);
    u32 bc = (gs->boss.state == 3) ? 0xFF6B35 :
             (gs->boss.kind == BOSS_LUCIFERO ? 0x9D4EDD :
              gs->boss.kind == BOSS_QUEBRADA ? 0x2EC4B6 : 0xD90429);
    fill_rect(g_mainFb, DS_W, DS_H, bx - 1, by - 1, bw + 2, bh + 2, hex16(0x180E0A));
    fill_rect(g_mainFb, DS_W, DS_H, bx, by, bw, bh, hex16(bc));
    fill_rect(g_mainFb, DS_W, DS_H, bx + 4, by + 5, 7, 5, hex16(0xFFF3A1));
    fill_rect(g_mainFb, DS_W, DS_H, bx + 6, by + 6, 3, 3, hex16(0x121212));
    float pct = (gs->boss.maxHp > 0) ? ((float)gs->boss.hp / (float)gs->boss.maxHp) : 0.0f;
    if (pct < 0.0f) pct = 0.0f;
    fill_rect(g_mainFb, DS_W, DS_H, 58, 174, 140, 8, hex16(0x180E0A));
    fill_rect(g_mainFb, DS_W, DS_H, 60, 176, (int)(136.0f * pct), 4, hex16(0xE03124));
  }

  /* 14. Proyectiles y particulas */
  for (int i = 0; i < MAX_PROJ_RT; i++) {
    const ProjectileRT *pr = &gs->projectiles[i];
    if (!pr->active) continue;
    fill_rect(g_mainFb, DS_W, DS_H, (int)((pr->x - camX) * SX), (int)((pr->y + camY) * SY),
              (int)(pr->w * SX + 1), (int)(pr->h * SY + 1), hex16(0xFFD166));
  }
  for (int i = 0; i < MAX_PART_RT; i++) {
    const ParticleRT *pt = &gs->particles[i];
    if (!pt->active) continue;
    fill_rect(g_mainFb, DS_W, DS_H, (int)((pt->x - camX) * SX), (int)((pt->y + camY) * SY),
              (int)pt->size, (int)pt->size, hex16(pt->color));
  }

  /* 15. Cosechadora de cafe real en pixel art (22x28 de js/sprites.js) */
  if (!(gs->player.invulnTimer > 0.0f && ((int)(gs->player.invulnTimer * 14) % 2 == 0))) {
    const char *const *pspr = (!gs->player.onGround) ? SPR_PLAYER_JUMP
                              : (fabsf(gs->player.vx) > 10.0f && ((int)(gs->time * 10.0f) & 1)) ? SPR_PLAYER_WALK
                              : SPR_PLAYER_IDLE;
    int flip = (gs->player.facing < 0);
    if (gs->player.giantTimer > 0.0f) {
      int dw = 30, dh = 38;
      int ppx = (int)((gs->player.x + gs->player.w * 0.5f - camX) * SX) - dw / 2;
      int ppy = (int)((gs->player.y + gs->player.h + camY) * SY) - dh;
      blit_ascii_scaled(g_mainFb, pspr, 22, 28, ppx, ppy, dw, dh, player_pal, flip);
    } else {
      int ppx = (int)((gs->player.x + gs->player.w * 0.5f - camX) * SX) - 11;
      int ppy = (int)((gs->player.y + gs->player.h + camY) * SY) - 27;
      blit_ascii_sprite(g_mainFb, pspr, 22, 28, ppx, ppy, player_pal, flip, 1, 1);
    }
  }

  /* 16. Lluvia (Mundo 9 y 10-3) */
  if (lvl->rainIntensity > 0.0f) {
    int drops = (int)(26 * lvl->rainIntensity);
    for (int i = 0; i < drops; i++) {
      int rx = ((int)(i * 31.0f - gs->time * 90.0f) % DS_W + DS_W) % DS_W;
      int ry = ((int)(i * 23.0f + gs->time * 195.0f) % DS_H + DS_H) % DS_H;
      for (int k = 0; k < 6; k++) {
        put_px(g_mainFb, DS_W, DS_H, rx - (k >> 1), ry + k, hex16(0xB8F0FF));
      }
    }
  }

  /* 17. Luciérnagas animadas en Mundo 6 */
  if (lvl->world == 6) {
    for (int i = 0; i < 10; i++) {
      int fx = ((int)(i * 37 + sinf(gs->time * 1.5f + i) * 14.0f - camX * 0.6f) % DS_W + DS_W) % DS_W;
      int fy = 60 + (i * 11) % 100 + (int)(cosf(gs->time * 2.1f + i * 2) * 8.0f);
      fill_rect_alpha(g_mainFb, fx - 1, fy - 1, 3, 3, 0xFFE66D, 110);
      put_px(g_mainFb, DS_W, DS_H, fx, fy, hex16(0xFFFAD1));
    }
  }

  /* 18. Overlay de Pausa */
  if (gs->paused) {
    fill_rect_alpha(g_mainFb, 78, 76, 100, 32, 0x1A100B, 215);
    fill_rect(g_mainFb, DS_W, DS_H, 78, 76, 100, 2, hex16(0xFFE46B));
    fill_rect(g_mainFb, DS_W, DS_H, 78, 106, 100, 2, hex16(0xFFE46B));
    draw_text_buf(g_mainFb, DS_W, DS_H, 100, 86, "PAUSA", hex16(0xFFF4DF), 2);
  }

  /* Copia rapida DMA al framebuffer real de VRAM A */
  DC_FlushRange(g_mainFb, DS_W * DS_H * sizeof(u16));
  dmaCopy(g_mainFb, g_mainVram, DS_W * DS_H * sizeof(u16));
}

/* --- Boton biselado de madera para la pantalla tactil --- */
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
           ^ ((u32)gs->devMode << 24)
           ^ ((u32)gs->save.muted << 25)
           ^ ((u32)gs->save.unlockedLevel << 12)
           ^ (gs->paused ? 0x80000000u : 0u);
  if (!force && g_hudInit && hash == g_lastHudHash) return;
  g_lastHudHash = hash;
  g_hudInit = 1;

  fill_rect(g_subFb, DS_W, DS_H, 0, 0, DS_W, DS_H, hex16(0x1E120C));
  fill_rect(g_subFb, DS_W, DS_H, 4, 4, DS_W - 8, DS_H - 8, hex16(0x362218));
  fill_rect(g_subFb, DS_W, DS_H, 4, 4, DS_W - 8, 2, hex16(0x6E472B));

  /* Corazones reales en pixel art */
  for (int i = 0; i < 3; i++) {
    blit_heart(g_subFb, DS_W, DS_H, 10 + i * 14, 10, i < gs->player.lives);
  }
  char line1[48];
  snprintf(line1, sizeof(line1), "M %s  C:%lu  P:%lu",
           gs->lvl->id, (unsigned long)gs->coffee, (unsigned long)gs->score);
  draw_text_buf(g_subFb, DS_W, DS_H, 58, 12, line1, hex16(0xFFE46B), 1);

  char line2[48];
  snprintf(line2, sizeof(line2), "%s  R:%lu", gs->lvl->signBottom, (unsigned long)gs->save.bestCoffee);
  draw_text_buf(g_subFb, DS_W, DS_H, 10, 27, line2, hex16(0xF5E6D0), 1);

  /* Selector M1..M10 con candadito sutil en los bloqueados */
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
      /* Mini candado dorado apagado */
      fill_rect(g_subFb, DS_W, DS_H, bx + 34, by + 5, 5, 5, hex16(0x9E8259));
      fill_rect(g_subFb, DS_W, DS_H, bx + 35, by + 3, 3, 2, hex16(0xC2A373));
    }
  }

  /* TEST | REINICIO | AUDIO */
  draw_wood_btn(10, 108, 72, 24, gs->devMode ? 0xC47A18 : 0x4D3120, gs->devMode ? 0xFFE46B : 0x7D5234, 0x26170F);
  draw_wood_btn(90, 108, 78, 24, 0x693F21, 0x996238, 0x2E1A0D);
  draw_wood_btn(176, 108, 70, 24, gs->save.muted ? 0x7A3128 : 0x3A6B46, gs->save.muted ? 0xC46B5E : 0x68B077, 0x1D110C);
  draw_text_buf(g_subFb, DS_W, DS_H, gs->devMode ? 18 : 30, 117, gs->devMode ? "TEST ON" : "TEST", hex16(0xFFF4DF), 1);
  draw_text_buf(g_subFb, DS_W, DS_H, 104, 117, "REINICIO", hex16(0xFFF4DF), 1);
  draw_text_buf(g_subFb, DS_W, DS_H, 192, 117, gs->save.muted ? "MUDO" : "AUDIO", hex16(0xFFF4DF), 1);

  /* Controles tactiles de apoyo (<  >  SALTAR) */
  draw_wood_btn(10, 142, 62, 40, 0x5C3A23, 0x96653C, 0x29180E);
  draw_text_buf(g_subFb, DS_W, DS_H, 35, 155, "<", hex16(0xFFF4DF), 2);
  draw_wood_btn(80, 142, 62, 40, 0x5C3A23, 0x96653C, 0x29180E);
  draw_text_buf(g_subFb, DS_W, DS_H, 105, 155, ">", hex16(0xFFF4DF), 2);
  draw_wood_btn(154, 142, 92, 40, 0xC4512D, 0xFFE46B, 0x5C2210);
  draw_text_buf(g_subFb, DS_W, DS_H, 182, 159, "SALTAR", hex16(0xFFF4DF), 1);
}

int render_nds_handle_ui_touch(GameState *gs, int tx, int ty) {
  for (int w = 0; w < 10; w++) {
    int col = w % 5;
    int row = w / 5;
    int bx = 10 + col * 48;
    int by = 43 + row * 28;
    if (tx >= bx && tx <= bx + 44 && ty >= by && ty <= by + 24) {
      if (game_can_access_world(gs, w)) {
        game_load_level(gs, w * 4, 0, 0);
        return 1;
      }
      return 0;
    }
  }
  if (ty >= 108 && ty <= 132) {
    if (tx >= 10 && tx <= 82) {
      gs->devMode = !gs->devMode;
      return 1;
    }
    if (tx >= 90 && tx <= 168) {
      game_load_level(gs, gs->levelIndex, 0, 0);
      return 1;
    }
    if (tx >= 176 && tx <= 246) {
      gs->save.muted = !gs->save.muted;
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
