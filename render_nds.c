#include "render_nds.h"
#include <nds.h>
#include <gl2d.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Escala de 480x270 (niveles reales) -> pantalla Nintendo DS 256x192 */
#define DS_W 256
#define DS_H 192
#define SX   (256.0f / 480.0f)
#define SY   (192.0f / 270.0f)

static u16 *g_subFb = NULL;
static u32  g_lastHudHash = 0xFFFFFFFFu;
static int  g_hudInit = 0;

/* Conversion ARGB (0xAARRGGBB) -> RGB15 de Nintendo DS */
static inline int argb_to_rgb15(u32 argb) {
  int r = (int)((argb >> 16) & 0xFF) >> 3;
  int g = (int)((argb >> 8) & 0xFF) >> 3;
  int b = (int)(argb & 0xFF) >> 3;
  return RGB15(r, g, b);
}

static inline u16 argb_to_bmp16(u32 argb) {
  return (u16)(argb_to_rgb15(argb) | BIT(15));
}

/* Rectangulo en pantalla superior (clipping estricto para GPU 2D de DS) */
static void draw_rect(int x, int y, int w, int h, u32 argb) {
  if (w <= 0 || h <= 0) return;
  int x1 = x;
  int y1 = y;
  int x2 = x + w - 1;
  int y2 = y + h - 1;
  if (x2 < 0 || x1 >= DS_W || y2 < 0 || y1 >= DS_H) return;
  if (x1 < 0) x1 = 0;
  if (y1 < 0) y1 = 0;
  if (x2 >= DS_W) x2 = DS_W - 1;
  if (y2 >= DS_H) y2 = DS_H - 1;

  u8 alpha = (u8)((argb >> 24) & 0xFF);
  if (alpha == 0) return;
  int a5 = (alpha * 31) / 255;
  if (a5 < 1) a5 = 1;

  if (a5 < 31) glPolyFmt(POLY_ALPHA(a5) | POLY_CULL_NONE);
  glBoxFilled(x1, y1, x2, y2, argb_to_rgb15(argb));
  if (a5 < 31) glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
}

static void draw_rect_f(float x, float y, float w, float h, u32 argb) {
  draw_rect((int)x, (int)y, (int)(w + 0.5f), (int)(h + 0.5f), argb);
}

typedef struct {
  u32 skyTop, skyBot, farMtn, midMtn, nearHill, grass, dirt, accent;
} WorldPal;

static const WorldPal WORLD_PALS[10] = {
  { 0xFF2B7EC9, 0xFFF3F0C8, 0xFF4D857B, 0xFF3D7A3F, 0xFF2F612C, 0xFF559C34, 0xFF613B20, 0xFFD92D2D }, /* 1 */
  { 0xFF2E6DB5, 0xFFFAE0AE, 0xFF5C7F7C, 0xFF587D41, 0xFF47632D, 0xFF6FA83C, 0xFF694324, 0xFFE6B422 }, /* 2 */
  { 0xFF3C6F8C, 0xFFEBD7B0, 0xFF4E6973, 0xFF4A6949, 0xFF384D35, 0xFF5B7D48, 0xFF523B2D, 0xFFD99E57 }, /* 3 */
  { 0xFF2C4A6B, 0xFFDDE8ED, 0xFF3F5569, 0xFF344D47, 0xFF263B36, 0xFF3E6352, 0xFF45362F, 0xFF90B8D4 }, /* 4 */
  { 0xFF19667A, 0xFFD8F2DC, 0xFF295C63, 0xFF205947, 0xFF194735, 0xFF3F9456, 0xFF4A3D32, 0xFF48CAE4 }, /* 5 */
  { 0xFF06091A, 0xFF3D4E73, 0xFF17223D, 0xFF142B2E, 0xFF102124, 0xFF1F4238, 0xFF231E2B, 0xFFFFD166 }, /* 6 */
  { 0xFF2C5273, 0xFFE3EEF0, 0xFF496780, 0xFF3D636E, 0xFF2F4F4D, 0xFF528278, 0xFF4D4A45, 0xFFCAF0F8 }, /* 7 */
  { 0xFF292022, 0xFFE09F5E, 0xFF3D3033, 0xFF4A342A, 0xFF362823, 0xFF5C4B3B, 0xFF2B2626, 0xFFE6A700 }, /* 8 */
  { 0xFF0B111C, 0xFF5C7182, 0xFF1D2B3A, 0xFF1B3033, 0xFF142426, 0xFF2A4D45, 0xFF2A262B, 0xFF72EFDD }, /* 9 */
  { 0xFF1F183D, 0xFFFAC45A, 0xFF4D2B47, 0xFF403B30, 0xFF2D3B21, 0xFF5F8C32, 0xFF543018, 0xFFFFD166 }, /* 10 */
};

/* --- Pantalla inferior: fuente bitmap 5x7 compacta sin archivos externos --- */
static const u8 FONT5X7[37][7] = {
  {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
  {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
  {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
  {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 3 */
  {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
  {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
  {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
  {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
  {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
  {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
  {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* A */
  {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
  {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
  {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, /* D */
  {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
  {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
  {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
  {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
  {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* I */
  {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* J */
  {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
  {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
  {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
  {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, /* N */
  {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
  {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
  {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
  {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
  {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* S */
  {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
  {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
  {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
  {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, /* W */
  {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
  {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* Y */
  {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}  /* space */
};

static int glyph_index(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
  if (c >= 'a' && c <= 'z') return 10 + (c - 'a');
  return -1;
}

static void sub_fill_rect(int x, int y, int w, int h, u32 argb) {
  if (!g_subFb || w <= 0 || h <= 0) return;
  int x1 = x < 0 ? 0 : x;
  int y1 = y < 0 ? 0 : y;
  int x2 = (x + w) > DS_W ? DS_W : (x + w);
  int y2 = (y + h) > DS_H ? DS_H : (y + h);
  u16 col = argb_to_bmp16(argb);
  for (int yy = y1; yy < y2; yy++) {
    u16 *row = g_subFb + yy * 256;
    for (int xx = x1; xx < x2; xx++) {
      row[xx] = col;
    }
  }
}

static void sub_draw_char(int x, int y, char c, u32 argb, int scale) {
  u16 col = argb_to_bmp16(argb);
  if (c == ':') {
    sub_fill_rect(x + scale, y + scale * 2, scale, scale, argb);
    sub_fill_rect(x + scale, y + scale * 4, scale, scale, argb);
    return;
  }
  if (c == '-') {
    sub_fill_rect(x, y + scale * 3, scale * 4, scale, argb);
    return;
  }
  if (c == '<') {
    for (int r = 0; r < 7; r++) {
      int off = (r <= 3) ? (3 - r) : (r - 3);
      sub_fill_rect(x + off * scale, y + r * scale, scale * 2, scale, argb);
    }
    return;
  }
  if (c == '>') {
    for (int r = 0; r < 7; r++) {
      int off = (r <= 3) ? r : (6 - r);
      sub_fill_rect(x + off * scale, y + r * scale, scale * 2, scale, argb);
    }
    return;
  }
  if (c == '/') {
    for (int r = 0; r < 7; r++) {
      sub_fill_rect(x + (4 - (r * 4) / 6) * scale, y + r * scale, scale, scale, argb);
    }
    return;
  }
  if (c == '.') {
    sub_fill_rect(x + scale, y + scale * 6, scale, scale, argb);
    return;
  }
  int idx = glyph_index(c);
  if (idx < 0) return;
  for (int r = 0; r < 7; r++) {
    u8 bits = FONT5X7[idx][r];
    for (int k = 0; k < 5; k++) {
      if (bits & (1 << (4 - k))) {
        int px = x + k * scale;
        int py = y + r * scale;
        for (int dy = 0; dy < scale; dy++) {
          int yy = py + dy;
          if (yy < 0 || yy >= DS_H) continue;
          u16 *row = g_subFb + yy * 256;
          for (int dx = 0; dx < scale; dx++) {
            int xx = px + dx;
            if (xx >= 0 && xx < DS_W) row[xx] = col;
          }
        }
      }
    }
  }
}

static void sub_draw_text(int x, int y, const char *s, u32 argb, int scale) {
  int cx = x;
  while (*s) {
    sub_draw_char(cx, y, *s, argb, scale);
    cx += 6 * scale;
    s++;
  }
}

void render_nds_init(void) {
  videoSetMode(MODE_5_3D);
  vramSetBankA(VRAM_A_TEXTURE);
  glScreen2D();

  videoSetModeSub(MODE_5_2D);
  vramSetBankC(VRAM_C_SUB_BG);
  int bgSub = bgInitSub(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
  g_subFb = bgGetGfxPtr(bgSub);
  g_hudInit = 0;
  lcdMainOnTop();
}

void render_nds_top(const GameState *gs) {
  const LevelDef *lvl = gs->lvl;
  int wIdx = (lvl->world >= 1 && lvl->world <= 10) ? (lvl->world - 1) : 0;
  const WorldPal *pal = &WORLD_PALS[wIdx];

  float camX = gs->camX + (gs->shakeTimer > 0.0f ? sinf(gs->time * 90.0f) * gs->shakeMag : 0.0f);
  float camY = -gs->camY;

  glBegin2D();

  /* 1. Cielo degradado */
  draw_rect(0, 0, DS_W, 100, pal->skyTop);
  draw_rect(0, 100, DS_W, 92, pal->skyBot);

  /* Sol o Luna */
  int orbX = (lvl->world == 6) ? 198 : 62;
  int orbY = (lvl->world == 10) ? 62 : 28;
  draw_rect(orbX - 12, orbY - 12, 24, 24, (lvl->world == 6) ? 0x44C4D6FFu : 0x55FFF0A0u);
  draw_rect(orbX - 8, orbY - 8, 16, 16, (lvl->world == 6) ? 0xFFF6F2D8u : 0xFFFFF5B8u);

  /* 2. Montanas lejanas en parallax */
  float farOff = fmodf(camX * 0.12f, 52.0f);
  for (int x = -52; x < DS_W + 52; x += 16) {
    float h = 44.0f + sinf((x + camX * 0.12f) * 0.045f) * 18.0f + cosf((x + camX * 0.12f) * 0.09f) * 6.0f;
    draw_rect(x - (int)(farOff * 0.3f), (int)(160.0f - h), 17, (int)h + 32, pal->farMtn);
  }

  /* 3. Lomas cafetaleras medias */
  float midOff = fmodf(camX * 0.25f, 44.0f);
  for (int x = -44; x < DS_W + 44; x += 12) {
    float h = 28.0f + sinf((x + camX * 0.25f) * 0.06f) * 12.0f;
    draw_rect(x - (int)(midOff * 0.35f), (int)(168.0f - h), 13, (int)h + 24, pal->midMtn);
  }

  /* 4. Flora venezolana cercana (cafe, cacao, aguacate, cambur) */
  float nearOff = fmodf(camX * 0.42f, 80.0f);
  for (int i = -1; i < 5; i++) {
    int bx = i * 80 - (int)nearOff + 14;
    draw_rect(bx + 6, 138, 4, 28, 0xFF4A2C18u);
    draw_rect(bx - 4, 122, 24, 18, pal->nearHill);
    draw_rect(bx, 116, 16, 10, pal->grass);
    draw_rect(bx + 3, 128, 3, 3, pal->accent);
  }

  /* 5. Suelo con barrancos y rios */
  int gy = (int)((lvl->groundY + camY) * SY);
  draw_rect(0, gy, DS_W, DS_H - gy, pal->dirt);
  draw_rect(0, gy, DS_W, 5, pal->grass);
  for (int i = 0; i < lvl->gapCount; i++) {
    const LevelGap *g = &lvl->gaps[i];
    float gx = (g->x1 - camX) * SX;
    float gw = (g->x2 - g->x1) * SX;
    if (gx + gw < 0 || gx > DS_W) continue;
    draw_rect_f(gx, (float)gy, gw, (float)(DS_H - gy), g->isRiver ? 0xFF0B3954u : 0xFF140B07u);
    if (g->isRiver) draw_rect_f(gx, (float)(gy + 1), gw, 3.0f, 0xFF72EFDDu);
  }

  /* 6. Cartel de madera de la hacienda */
  float signX = (10.0f - camX) * SX;
  if (signX > -72.0f && signX < DS_W) {
    draw_rect_f(signX + 7, (float)(gy - 50), 4, 50, 0xFF3D220Fu);
    draw_rect_f(signX + 54, (float)(gy - 50), 4, 50, 0xFF3D220Fu);
    draw_rect_f(signX, (float)(gy - 60), 65, 20, 0xFF7D4F25u);
    draw_rect_f(signX + 3, (float)(gy - 57), 59, 14, 0xFFF2DFB5u);
  }

  /* 7. Plataformas */
  for (int i = 0; i < lvl->platformCount && i < MAX_PLATS_RT; i++) {
    const LevelPlatform *lp = &lvl->platforms[i];
    const PlatRT *rt = &gs->plats[i];
    if (rt->fallen) continue;
    float px = (rt->x - camX) * SX;
    float py = (rt->y + camY) * SY;
    float pw = rt->w * SX;
    float ph = rt->h * SY;
    if (px + pw < 0 || px > DS_W) continue;
    u32 col = 0xFF8E5B2Eu;
    if (lp->type == PLAT_DIRT) col = 0xFF613B20u;
    else if (lp->type == PLAT_STONE) col = (lp->flags & 64) ? 0xFF4D7882u : 0xFF5C6E73u;
    else if (lp->type == PLAT_LOG) col = 0xFF7F4F24u;
    else if (lp->type == PLAT_METAL || lp->type == PLAT_GEAR) col = 0xFF5A6875u;
    else if (lp->type == PLAT_CONVEYOR) col = 0xFF3F4A54u;
    else if (lp->type == PLAT_SACKSTACK) col = 0xFFCC9F62u;
    else if (lp->flags & 16) col = rt->ghostSolid ? (rt->ghostWarn ? 0xFFFFD166u : 0xFF9D4EDDu) : 0x44FFFFFFu;
    else if (lp->switchIdx >= 0 && !rt->ghostSolid) col = 0x44FFD166u;
    draw_rect_f(px, py, pw, ph, col);
    draw_rect_f(px, py, pw, 2.0f, (lp->flags & 64) ? 0xFF90E0EFu : pal->grass);
  }

  /* 8. Hazards */
  for (int i = 0; i < lvl->hazardCount && i < MAX_HAZARD_RT; i++) {
    const LevelHazard *hz = &lvl->hazards[i];
    float hx = (hz->x - camX) * SX;
    float hw = hz->w * SX;
    if (hx + hw < -6 || hx > DS_W + 6) continue;
    if (hz->kind == 0) {
      draw_rect_f(hx, (hz->y + camY) * SY, hw, hz->h * SY, 0x9948CAE4u);
    } else if (gs->hazardPhase[i] >= 1) {
      float hy = ((hz->kind == 1 || hz->kind == 2) ? (hz->y - hz->h) : hz->y) + camY;
      u32 hc = (hz->kind == 4) ? 0xCCFFFFA0u : (hz->kind == 3 ? 0xFFD90429u : 0xCC72EFDDu);
      draw_rect_f(hx, hy * SY, hw, hz->h * SY * gs->hazardVal[i], hc);
    }
  }

  /* 9. Sacos de cafe rompibles */
  for (int i = 0; i < lvl->sackCount && i < MAX_SACKS_RT; i++) {
    if (gs->sacks[i].broken) continue;
    const LevelSack *sk = &lvl->sacks[i];
    float sx = (sk->x - camX) * SX;
    float sy = (sk->y + camY) * SY;
    if (sx < -18 || sx > DS_W + 18) continue;
    if (sk->powerUp) draw_rect_f(sx - 2, sy - 2, 17, 19, sk->powerUp == PU_SPEED ? 0x666DD5FAu : 0x66FFE46Bu);
    draw_rect_f(sx, sy, 13, 15, 0xFFCC9F62u);
    draw_rect_f(sx + 4, sy + 4, 5, 4, 0xFF4AA336u);
    draw_rect_f(sx + 5, sy + 7, 3, 3, 0xFFE03124u);
  }

  /* 10. Cerezas */
  for (int i = 0; i < lvl->cherryCount && i < MAX_CHERRY_RT; i++) {
    if (gs->cherries[i].collected) continue;
    float cx = (lvl->cherries[i].x - camX) * SX;
    float cy = (lvl->cherries[i].y + sinf(gs->time * 4.0f + i) * 2.0f + camY) * SY;
    if (cx < -8 || cx > DS_W + 8) continue;
    draw_rect_f(cx, cy + 1, 5, 5, 0xFFE03124u);
    draw_rect_f(cx + 1, cy, 3, 1, 0xFF6DB33Fu);
  }

  /* 11. Checkpoint */
  float cpx = (lvl->checkpointX - camX) * SX;
  float cpy = (lvl->checkpointY + camY) * SY;
  draw_rect_f(cpx, cpy - 26, 3, 26, 0xFF5D391Cu);
  draw_rect_f(cpx + 3, cpy - 24, 10, 7, gs->checkpointActive ? 0xFFE03124u : 0xFF8A7968u);

  /* 12. Meta */
  float gx = (lvl->goal.x - camX) * SX;
  float goalY = (lvl->goal.y + camY) * SY;
  if (lvl->goal.goalType == GOAL_SIMPLE) {
    draw_rect_f(gx, goalY - 38, 4, 38, 0xFF5D391Cu);
    draw_rect_f(gx + 21, goalY - 38, 4, 38, 0xFF5D391Cu);
    draw_rect_f(gx - 2, goalY - 43, 29, 6, 0xFFB84A2Du);
  } else if (lvl->goal.goalType == GOAL_BANANA) {
    draw_rect_f(gx, (lvl->goal.topY + camY) * SY, 7, (lvl->goal.y - lvl->goal.topY) * SY, 0xFF4D8A2Du);
    draw_rect_f(gx - 12, (lvl->goal.topY + camY) * SY, 31, 8, 0xFF76C944u);
    draw_rect_f(gx - 5, (lvl->goal.topY + 9 + camY) * SY, 6, 9, 0xFFFFE46Bu);
  }

  /* 13. Enemigos */
  for (int i = 0; i < lvl->enemyCount && i < MAX_ENEMIES_RT; i++) {
    const EnemyRT *e = &gs->enemies[i];
    if (e->state == 2) continue;
    const LevelEnemy *le = &lvl->enemies[i];
    float ex = (e->x - camX) * SX;
    float ey = (e->y + camY) * SY;
    u32 ec = (le->kind == ENEMY_WORM) ? 0xFFFAF7F0u : (le->kind == ENEMY_BIRD) ? 0xFF3B82F6u : 0xFF2F8A30u;
    draw_rect_f(ex, ey, 10, (le->kind == ENEMY_BIRD) ? 7 : 6, ec);
    if (le->flags & 4) draw_rect_f(ex + 2, ey + 1, 2, 2, 0xFFFFDE59u);
  }

  /* 14. Jefe */
  if (gs->boss.active && !gs->boss.defeated && gs->boss.state != 0) {
    float bx = (gs->boss.x - camX) * SX;
    float by = (gs->boss.y + camY) * SY;
    u32 bc = (gs->boss.state == 3) ? 0xFFFF6B35u :
             (gs->boss.kind == BOSS_LUCIFERO ? 0xFF9D4EDDu :
              gs->boss.kind == BOSS_QUEBRADA ? 0xFF2EC4B6u : 0xFFD90429u);
    draw_rect_f(bx, by, gs->boss.w * SX, gs->boss.h * SY, bc);
    draw_rect_f(bx + 5, by + 4, 5, 4, 0xFFFFF3A1u);
    float pct = (gs->boss.maxHp > 0) ? ((float)gs->boss.hp / (float)gs->boss.maxHp) : 0.0f;
    if (pct < 0.0f) pct = 0.0f;
    draw_rect(58, 174, 140, 8, 0xCC180E0Au);
    draw_rect(60, 176, (int)(136.0f * pct), 4, 0xFFE03124u);
  }

  /* 15. Proyectiles y particulas */
  for (int i = 0; i < MAX_PROJ_RT; i++) {
    const ProjectileRT *pr = &gs->projectiles[i];
    if (!pr->active) continue;
    draw_rect_f((pr->x - camX) * SX, (pr->y + camY) * SY, pr->w * SX, pr->h * SY, 0xFFFFD166u);
  }
  for (int i = 0; i < MAX_PART_RT; i++) {
    const ParticleRT *pt = &gs->particles[i];
    if (!pt->active) continue;
    draw_rect_f((pt->x - camX) * SX, (pt->y + camY) * SY, pt->size, pt->size, pt->color);
  }

  /* 16. Cosechadora de cafe */
  float sc = (gs->player.giantTimer > 0.0f) ? 1.45f : 1.0f;
  float pw = gs->player.w * SX * sc;
  float ph = gs->player.h * SY * sc;
  float ppx = (gs->player.x - camX) * SX;
  float ppy = (gs->player.y + gs->player.h + camY) * SY - ph;
  if (!(gs->player.invulnTimer > 0.0f && ((int)(gs->player.invulnTimer * 14) % 2 == 0))) {
    draw_rect_f(ppx, ppy + 4, pw, ph - 4, 0xFF2D5DA1u);
    draw_rect_f(ppx + 1, ppy + 1, pw - 2, 5, 0xFFF2C6A0u);
    draw_rect_f(ppx - 1, ppy, pw + 2, 3, 0xFFE6C27Au);
    draw_rect_f(ppx + (gs->player.facing > 0 ? -3 : pw - 1), ppy + 6, 4, 6, 0xFFB07D4Fu);
  }

  /* 17. Lluvia (Mundo 9 y 10-3) */
  if (lvl->rainIntensity > 0.0f) {
    int drops = (int)(20 * lvl->rainIntensity);
    for (int i = 0; i < drops; i++) {
      float rx = fmodf(i * 31.0f - gs->time * 90.0f + 5000.0f, (float)DS_W);
      float ry = fmodf(i * 23.0f + gs->time * 180.0f, (float)DS_H);
      draw_rect_f(rx, ry, 1.0f, 6.0f, 0x88CAF0F8u);
    }
  }

  /* 18. Primer plano en parallax */
  float fgOff = fmodf(camX * 1.15f, 110.0f);
  for (int i = -1; i < 4; i++) {
    draw_rect(i * 110 - (int)fgOff + 14, 185, 16, 7, 0x661A3B1Bu);
  }

  if (gs->paused) {
    draw_rect(86, 82, 84, 24, 0xCC21150Fu);
    draw_rect(88, 84, 80, 2, 0xFFFFE46Bu);
  }

  glEnd2D();
  glFlush(0);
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

  sub_fill_rect(0, 0, DS_W, DS_H, 0xFF21150Fu);
  sub_fill_rect(4, 4, DS_W - 8, DS_H - 8, 0xFF322017u);

  /* Fila 1: Corazones + Nivel + Cafe + Puntos */
  for (int i = 0; i < 3; i++) {
    u32 col = (i < gs->player.lives) ? 0xFFE63946u : 0xFF4A3328u;
    sub_fill_rect(10 + i * 14, 10, 11, 10, col);
  }
  char line1[48];
  snprintf(line1, sizeof(line1), "M %s C:%lu P:%lu",
           gs->lvl->id, (unsigned long)gs->coffee, (unsigned long)gs->score);
  sub_draw_text(58, 12, line1, 0xFFFFE46Bu, 1);

  /* Fila 2: Hacienda y Record */
  char line2[48];
  snprintf(line2, sizeof(line2), "%s R:%lu", gs->lvl->signBottom, (unsigned long)gs->save.bestCoffee);
  sub_draw_text(10, 28, line2, 0xFFF3E4CDu, 1);

  /* Fila 3: Selector tactil M1..M10 (2 filas x 5 columnas) */
  for (int w = 0; w < 10; w++) {
    int col = w % 5;
    int row = w / 5;
    int bx = 10 + col * 48;
    int by = 44 + row * 28;
    int unlocked = game_can_access_world(gs, w);
    int active = (gs->lvl->world - 1 == w);
    u32 bg = active ? 0xFF8C5A2Cu : (unlocked ? 0xFF4F311Eu : 0xFF2B1D16u);
    sub_fill_rect(bx, by, 44, 24, bg);
    sub_fill_rect(bx, by, 44, 2, active ? 0xFFFFE46Bu : 0xFF8B5E3Cu);
    char lbl[8];
    snprintf(lbl, sizeof(lbl), unlocked ? "M%d" : "X%d", w + 1);
    sub_draw_text(bx + 12, by + 9, lbl, unlocked ? 0xFFFFF4DFu : 0xFF8A7562u, 1);
  }

  /* Fila 4: TEST | REINICIO | AUDIO */
  sub_fill_rect(10, 108, 72, 24, gs->devMode ? 0xFF9C5F14u : 0xFF462D1Eu);
  sub_fill_rect(90, 108, 78, 24, 0xFF5D391Cu);
  sub_fill_rect(176, 108, 70, 24, gs->save.muted ? 0xFF6B2D24u : 0xFF3A5A40u);
  sub_draw_text(gs->devMode ? 18 : 30, 117, gs->devMode ? "TEST ON" : "TEST", 0xFFFFF4DFu, 1);
  sub_draw_text(104, 117, "REINICIO", 0xFFFFF4DFu, 1);
  sub_draw_text(192, 117, gs->save.muted ? "MUDO" : "AUDIO", 0xFFFFF4DFu, 1);

  /* Fila 5: Controles tactiles de apoyo (<  >  SALTAR) */
  sub_fill_rect(10, 142, 62, 40, 0xFF4F311Eu);
  sub_fill_rect(10, 142, 62, 2, 0xFF8B5E3Cu);
  sub_draw_text(35, 155, "<", 0xFFFFF4DFu, 2);

  sub_fill_rect(80, 142, 62, 40, 0xFF4F311Eu);
  sub_fill_rect(80, 142, 62, 2, 0xFF8B5E3Cu);
  sub_draw_text(105, 155, ">", 0xFFFFF4DFu, 2);

  sub_fill_rect(154, 142, 92, 40, 0xFFB84A2Du);
  sub_fill_rect(154, 142, 92, 2, 0xFFFFE46Bu);
  sub_draw_text(182, 159, "SALTAR", 0xFFFFF4DFu, 1);
}

int render_nds_handle_ui_touch(GameState *gs, int tx, int ty) {
  for (int w = 0; w < 10; w++) {
    int col = w % 5;
    int row = w / 5;
    int bx = 10 + col * 48;
    int by = 44 + row * 28;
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
