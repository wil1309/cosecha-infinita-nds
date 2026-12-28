#include "audio_nds.h"
#include "game.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define P_WIDTH        14.0f
#define P_HEIGHT       24.0f
#define P_MOVE_SPEED   128.0f
#define P_SPEED_MULT   1.58f
#define P_GROUND_ACCEL 1080.0f
#define P_GROUND_FRIC  1120.0f
#define P_AIR_ACCEL    1060.0f
#define P_AIR_DRAG     300.0f
#define P_GRAVITY      675.0f
#define P_HOLD_MULT    0.84f
#define P_FALL_MULT    1.15f
#define P_MAX_FALL     335.0f
#define P_JUMP_VEL     -302.0f
#define P_JUMP_CUT     0.50f
#define P_COYOTE       0.12f
#define P_BUFFER       0.14f

static int rects_overlap(float ax, float ay, float aw, float ah, float bx, float by, float bw, float bh) {
  return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by;
}

static void spawn_part_typed(GameState *gs, uint8_t kind, float x, float y,
                             float vx, float vy, float grav, float life,
                             float size, uint32_t col) {
  int slot = -1;
  for (int i = 0; i < MAX_PART_RT; i++) {
    if (!gs->particles[i].active) { slot = i; break; }
  }
  if (slot < 0) {
    /* Reutiliza la particula mas vieja del pool (sin allocs ni fugas) */
    float minLife = 999.0f;
    slot = 0;
    for (int i = 0; i < MAX_PART_RT; i++) {
      if (gs->particles[i].life < minLife) {
        minLife = gs->particles[i].life;
        slot = i;
      }
    }
  }
  ParticleRT *pt = &gs->particles[slot];
  pt->active = 1;
  pt->kind = kind;
  pt->bounces = 0;
  pt->rot = (uint8_t)(rand() & 3);
  pt->x = x;
  pt->y = y;
  pt->vx = vx;
  pt->vy = vy;
  pt->gravity = grav;
  pt->life = life;
  pt->maxLife = life;
  pt->size = size;
  pt->color = col;
}

static void spawn_particles(GameState *gs, float x, float y, uint32_t col, int count, float spd) {
  for (int i = 0; i < count; i++) {
    float ang = ((float)i / (float)(count > 0 ? count : 1)) * 6.28318f + (float)(rand() % 100) * 0.005f;
    float s = spd * (0.6f + (float)(rand() % 60) * 0.01f);
    spawn_part_typed(gs, PART_SPARK, x, y, cosf(ang) * s, sinf(ang) * s - 38.0f,
                     210.0f, 0.42f, (i & 1) ? 2.0f : 3.0f, col);
  }
}

static void spawn_sack_burst(GameState *gs, float cx, float cy) {
  static const uint32_t BEAN_COLS[4]  = { 0xFF4E2C14u, 0xFF6B3D1Eu, 0xFF3A1F0Cu, 0xFF85522Cu };
  static const uint32_t SCRAP_COLS[3] = { 0xFFE6C792u, 0xFFCC9F62u, 0xFF8A5F2Fu };

  /* Granos de cafe tostado disparados en arco con gravedad y rebote */
  for (int i = 0; i < 10; i++) {
    float spread = ((float)i - 4.5f) * 18.0f + (float)(rand() % 18 - 9);
    float vy = -108.0f - (float)(rand() % 78);
    spawn_part_typed(gs, PART_BEAN, cx + (float)(rand() % 10 - 5), cy - 2.0f,
                     spread, vy, 360.0f, 1.35f, (i & 1) ? 4.0f : 3.0f, BEAN_COLS[i & 3]);
  }
  /* Cerezas rojas de cafe */
  for (int i = 0; i < 4; i++) {
    float vx = (float)(rand() % 130 - 65);
    float vy = -98.0f - (float)(rand() % 64);
    spawn_part_typed(gs, PART_CHERRY, cx, cy - 3.0f, vx, vy, 330.0f, 1.05f, 3.0f, 0xFFE03124u);
  }
  /* Trozos de saco de yute */
  for (int i = 0; i < 5; i++) {
    float ang = (float)i * 1.25f + (float)(rand() % 50) * 0.01f;
    float s = 34.0f + (float)(rand() % 38);
    spawn_part_typed(gs, PART_SCRAP, cx + (float)(rand() % 8 - 4), cy,
                     cosf(ang) * s, sinf(ang) * s - 46.0f, 190.0f, 0.72f, 4.0f, SCRAP_COLS[i % 3]);
  }
  /* Polvo de yute y hojas verdes */
  for (int i = 0; i < 3; i++) {
    spawn_part_typed(gs, PART_DUST, cx + (float)(rand() % 12 - 6), cy + 2.0f,
                     (float)(rand() % 44 - 22), -24.0f - (float)(rand() % 20), 20.0f, 0.55f, 4.0f, 0xFFD9C3A3u);
  }
  spawn_part_typed(gs, PART_LEAF, cx - 3.0f, cy - 2.0f, -28.0f, -68.0f, 95.0f, 0.90f, 3.0f, 0xFF52B038u);
  spawn_part_typed(gs, PART_LEAF, cx + 3.0f, cy - 2.0f,  26.0f, -60.0f, 95.0f, 0.90f, 3.0f, 0xFF6DB33Fu);
}

static void spawn_dust_puff(GameState *gs, float x, float y, int count) {
  for (int i = 0; i < count; i++) {
    spawn_part_typed(gs, PART_DUST, x + (float)(rand() % 10 - 5), y - 2.0f,
                     (float)(rand() % 44 - 22), -14.0f - (float)(rand() % 18), 18.0f, 0.38f, 3.0f, 0xFFD6BA92u);
  }
}

static void spawn_water_splash(GameState *gs, float x, float y) {
  for (int i = 0; i < 5; i++) {
    float vx = ((float)i - 2.0f) * 24.0f + (float)(rand() % 12 - 6);
    float vy = -72.0f - (float)(rand() % 36);
    spawn_part_typed(gs, PART_WATER, x, y, vx, vy, 290.0f, 0.45f, 2.0f, (i & 1) ? 0xFFCAF0F8u : 0xFF48CAE4u);
  }
}

static void spawn_rock_chips(GameState *gs, float x, float y) {
  for (int i = 0; i < 5; i++) {
    float vx = (float)(rand() % 90 - 45);
    float vy = -65.0f - (float)(rand() % 45);
    spawn_part_typed(gs, PART_ROCK, x, y, vx, vy, 340.0f, 0.65f, 3.0f, (i & 1) ? 0xFF786858u : 0xFF4F4339u);
  }
}

static void spawn_proj(GameState *gs, uint8_t kind, float x, float y, float w, float h, float vx, float vy, float grav, float life) {
  for (int i = 0; i < MAX_PROJ_RT; i++) {
    if (gs->projectiles[i].active) continue;
    gs->projectiles[i].active = 1;
    gs->projectiles[i].kind = kind;
    gs->projectiles[i].x = x;
    gs->projectiles[i].y = y;
    gs->projectiles[i].w = w;
    gs->projectiles[i].h = h;
    gs->projectiles[i].vx = vx;
    gs->projectiles[i].vy = vy;
    gs->projectiles[i].gravity = grav;
    gs->projectiles[i].life = life;
    return;
  }
}

int game_can_access_world(const GameState *gs, int worldIdx) {
  return gs->save.unlockedLevel >= worldIdx * 4;
}

static void persist_records(GameState *gs) {
  if (gs->sessionTime > 0.0f) {
    gs->save.totalTimeSec += (uint32_t)gs->sessionTime;
    gs->sessionTime = 0.0f;
  }
  if (gs->coffee > gs->save.bestCoffee) gs->save.bestCoffee = gs->coffee;
  if (gs->score > gs->save.bestScore) gs->save.bestScore = gs->score;
  save_nds_persist(&gs->save);
}

static void respawn_player(GameState *gs) {
  PlayerRT *p = &gs->player;
  p->x = p->spawnX;
  p->y = p->spawnY;
  p->prevY = p->y;
  p->vx = 0.0f;
  p->vy = 0.0f;
  p->facing = 1;
  p->onGround = 1;
  p->standingPlat = -1;
  p->coyoteTimer = 0.0f;
  p->jumpBufferTimer = 0.0f;
  p->speedTimer = 0.0f;
  p->giantTimer = 0.0f;
  p->goalState = 0;
  p->invulnTimer = 1.2f;
  gs->camX = p->x - CI_VIEW_W * 0.4f;
  if (gs->camX < 0.0f) gs->camX = 0.0f;
  float maxX = gs->lvl->width - CI_VIEW_W;
  if (maxX < 0.0f) maxX = 0.0f;
  if (gs->camX > maxX) gs->camX = maxX;
  gs->camY = 0.0f;
}

void game_load_level(GameState *gs, int index, uint8_t keepScore, uint8_t keepLives) {
  if (index < 0) index = 0;
  if (index >= CI_LEVEL_COUNT) index = 0;
  gs->levelIndex = (int16_t)index;
  const LevelDef *lvl = &CI_LEVELS[index];
  gs->lvl = lvl;

  if (!keepScore) {
    gs->coffee = 0;
    gs->score = 0;
  }
  if (!keepLives) {
    gs->player.maxLives = 3;
    gs->player.lives = 3;
  }

  gs->checkpointActive = 0;
  gs->checkpointPopup = 0.0f;
  gs->advanceTimer = 0.0f;
  gs->bonusCherries = 0;
  gs->shakeTimer = 0.0f;
  gs->shakeMag = 0.0f;
  gs->gameOver = 0;
  gs->gameOverMenu = 0;
  gs->gameOverReady = 0;
  gs->gameOverTimer = 0.0f;
  gs->gameOverSpawnAcc = 0.0f;
  gs->gameOverSpawned = 0;
  gs->gameOverLostCoffee = 0;
  memset(gs->goBeans, 0, sizeof(gs->goBeans));

  memset(gs->plats, 0, sizeof(gs->plats));
  memset(gs->enemies, 0, sizeof(gs->enemies));
  memset(gs->sacks, 0, sizeof(gs->sacks));
  memset(gs->cherries, 0, sizeof(gs->cherries));
  memset(gs->switches, 0, sizeof(gs->switches));
  memset(gs->hazardTimer, 0, sizeof(gs->hazardTimer));
  memset(gs->hazardPhase, 0, sizeof(gs->hazardPhase));
  memset(gs->hazardVal, 0, sizeof(gs->hazardVal));
  memset(gs->powerUps, 0, sizeof(gs->powerUps));
  memset(gs->particles, 0, sizeof(gs->particles));
  memset(gs->projectiles, 0, sizeof(gs->projectiles));
  memset(&gs->boss, 0, sizeof(gs->boss));

  for (int i = 0; i < lvl->platformCount && i < MAX_PLATS_RT; i++) {
    const LevelPlatform *lp = &lvl->platforms[i];
    PlatRT *rt = &gs->plats[i];
    rt->x = lp->x; rt->y = lp->y; rt->w = lp->w; rt->h = lp->h;
    rt->baseX = lp->x; rt->baseY = lp->y;
    rt->moveDir = 1;
    rt->ghostSolid = (lp->switchIdx >= 0) ? 0 : 1;
    rt->ghostAlpha = (lp->switchIdx >= 0) ? 0.16f : 1.0f;
    rt->ghostTimer = lp->aux2;
  }

  for (int i = 0; i < lvl->enemyCount && i < MAX_ENEMIES_RT; i++) {
    const LevelEnemy *le = &lvl->enemies[i];
    EnemyRT *rt = &gs->enemies[i];
    rt->x = le->x; rt->y = le->y;
    rt->facing = le->facing;
    rt->vx = le->speed * (float)le->facing;
    rt->hideTimer = 2.0f + (float)(i % 3) * 0.4f;
    rt->jumpTimer = 1.2f + (float)(i % 2) * 0.5f;
  }

  for (int i = 0; i < lvl->hazardCount && i < MAX_HAZARD_RT; i++) {
    gs->hazardTimer[i] = lvl->hazards[i].offset;
  }

  if (lvl->boss.kind != BOSS_NONE) {
    BossRT *b = &gs->boss;
    b->active = 1;
    b->kind = lvl->boss.kind;
    b->x = lvl->boss.x;
    b->y = lvl->boss.y;
    b->baseY = lvl->boss.y;
    b->w = (b->kind == BOSS_COSECHA) ? 64.0f : 52.0f;
    b->h = (b->kind == BOSS_COSECHA) ? 54.0f : 40.0f;
    b->hp = lvl->boss.maxHp;
    b->maxHp = lvl->boss.maxHp;
    b->phase = 1;
    b->facing = -1;
    b->vx = -56.0f;
  }

  gs->player.w = P_WIDTH;
  gs->player.h = P_HEIGHT;
  gs->player.spawnX = 68.0f;
  gs->player.spawnY = lvl->groundY - P_HEIGHT;
  respawn_player(gs);
  gs->player.invulnTimer = 0.0f;

  if (!gs->devMode) {
    gs->save.lastLevel = (uint16_t)index;
    if (gs->save.lastLevel > gs->save.unlockedLevel) {
      gs->save.unlockedLevel = gs->save.lastLevel;
    }
    save_nds_persist(&gs->save);
  }
}

void game_init(GameState *gs) {
  memset(gs, 0, sizeof(*gs));
  save_nds_load(&gs->save);
  int startIdx = gs->save.lastLevel;
  if (startIdx > gs->save.unlockedLevel) startIdx = gs->save.unlockedLevel;
  game_load_level(gs, startIdx, 0, 0);
}

static void start_gameover(GameState *gs) {
  gs->player.lives = 0;
  gs->player.vx = 0.0f;
  gs->player.vy = 0.0f;
  gs->gameOver = 1;
  gs->gameOverMenu = 0;
  gs->gameOverReady = 0;
  gs->gameOverTimer = 0.0f;
  gs->gameOverSpawnAcc = 0.0f;
  gs->gameOverSpawned = 0;
  gs->gameOverLostCoffee = gs->coffee;
  memset(gs->goBeans, 0, sizeof(gs->goBeans));
  persist_records(gs);
  audio_nds_sfx(SFX_GAMEOVER);
}

void game_retry_from_gameover(GameState *gs) {
  if (!gs->gameOver) return;
  if (gs->checkpointActive) {
    /* Respeta checkpoint activado y restaura 3 vidas sin borrar records */
    gs->gameOver = 0;
    gs->gameOverMenu = 0;
    gs->gameOverReady = 0;
    gs->gameOverTimer = 0.0f;
    memset(gs->goBeans, 0, sizeof(gs->goBeans));
    gs->player.lives = gs->player.maxLives;
    respawn_player(gs);
  } else {
    game_load_level(gs, gs->levelIndex, 0, 0);
  }
}

static void update_gameover(GameState *gs, float dt) {
  gs->gameOverTimer += dt;
  /* Etapa 3-5 (1.10s .. 2.60s): saco se vuelca y granos caen progresivamente */
  uint8_t target = (uint8_t)(gs->gameOverLostCoffee + 20u);
  if (target > MAX_GO_BEANS) target = MAX_GO_BEANS;
  if (target < 22) target = 22;

  if (gs->gameOverTimer >= 1.10f && gs->gameOverTimer <= 2.60f && gs->gameOverSpawned < target) {
    float rate = (gs->gameOverTimer < 1.50f) ? 12.0f : (gs->gameOverTimer < 2.20f) ? 24.0f : 10.0f;
    gs->gameOverSpawnAcc += dt * rate;
    static const uint32_t BC[4] = { 0xFF5A3418u, 0xFF6E3F1Du, 0xFF472711u, 0xFF854F25u };
    static const uint32_t BS[4] = { 0xFF30190Au, 0xFF3D210Du, 0xFF241307u, 0xFF4A2910u };
    while (gs->gameOverSpawnAcc >= 1.0f && gs->gameOverSpawned < target) {
      gs->gameOverSpawnAcc -= 1.0f;
      int idx = gs->gameOverSpawned++;
      GoBeanRT *b = &gs->goBeans[idx];
      b->active = 1;
      b->bounces = 0;
      b->isCherry = (idx % 7 == 0) ? 1 : 0;
      b->size = (idx % 3 == 0) ? 4 : 3;
      b->rot = (uint8_t)(rand() & 3);
      b->x = 114.0f + (float)(rand() % 6 - 3);
      b->y = 118.0f + (float)(rand() % 4 - 2);
      b->vx = -18.0f - (float)(rand() % 28) + (float)(rand() % 18 - 9);
      b->vy = -10.0f + (float)(rand() % 22);
      b->color = b->isCherry ? 0xFFD92D2Du : BC[idx & 3];
      b->shade = b->isCherry ? 0xFF8C1515u : BS[idx & 3];
    }
  }

  for (int i = 0; i < MAX_GO_BEANS; i++) {
    GoBeanRT *b = &gs->goBeans[i];
    if (!b->active || b->bounces >= 3) continue;
    b->vy += 260.0f * dt;
    b->x += b->vx * dt;
    b->y += b->vy * dt;
    float floorY = 152.0f - (float)b->size + (float)((i % 5) * 2);
    if (b->y >= floorY) {
      b->y = floorY;
      if (fabsf(b->vy) > 22.0f && b->bounces < 2) {
        b->vy = -b->vy * 0.36f;
        b->vx *= 0.62f;
        b->bounces++;
      } else {
        b->vy = 0.0f;
        b->vx = 0.0f;
        b->bounces = 3;
      }
    }
  }

  if (gs->gameOverTimer >= 2.75f) {
    gs->gameOverReady = 1;
  }
}

static void damage_player(GameState *gs) {
  if (gs->gameOver) return;
  gs->player.lives -= 1;
  gs->shakeTimer = 0.28f;
  gs->shakeMag = 4.5f;
  audio_nds_sfx(SFX_HURT);
  if (gs->player.lives <= 0) {
    start_gameover(gs);
    return;
  }
  respawn_player(gs);
}

static void damage_boss(GameState *gs) {
  BossRT *b = &gs->boss;
  if (!b->active || b->defeated || b->invulnTimer > 0.0f || b->state == 6) return;
  b->hp -= 1;
  b->invulnTimer = 0.9f;
  gs->score += 150;
  gs->coffee += 2;
  gs->shakeTimer = 0.30f;
  gs->shakeMag = 6.0f;
  spawn_particles(gs, b->x + b->w * 0.5f, b->y + b->h * 0.4f, 0xFFFFD166u, 12, 96.0f);

  float ratio = (float)b->hp / (float)b->maxHp;
  if (b->kind == BOSS_COSECHA) {
    b->phase = (b->hp <= 2) ? 4 : (ratio <= 0.45f) ? 3 : (ratio <= 0.75f) ? 2 : 1;
  } else {
    b->phase = (ratio <= 0.34f) ? 3 : (ratio <= 0.68f) ? 2 : 1;
  }

  if (b->hp <= 0) {
    b->state = 6;
    b->stateTimer = 1.4f;
    b->vx = 0.0f;
    memset(gs->projectiles, 0, sizeof(gs->projectiles));
  }
}

static void complete_level(GameState *gs, uint8_t isBossWin) {
  gs->score += isBossWin ? (500u + (uint32_t)gs->player.lives * 100u) : 120u;
  audio_nds_sfx(SFX_GOAL);
  if (!gs->devMode) {
    if (gs->levelIndex + 1 < CI_LEVEL_COUNT) {
      save_nds_unlock_up_to(&gs->save, (uint16_t)(gs->levelIndex + 1));
    }
    if (gs->lvl->world == 10 && isBossWin) {
      gs->save.campaignCompleted = 1;
    }
  }
  persist_records(gs);
  gs->player.goalState = 2;
  gs->player.vx = 0.0f;
  gs->player.vy = 0.0f;
  gs->player.invulnTimer = 99.0f;
  gs->advanceTimer = (gs->levelIndex + 1 < CI_LEVEL_COUNT) ? 2.4f : 0.0f;
  spawn_particles(gs, gs->player.x + 7.0f, gs->player.y + 6.0f, 0xFF76C944u, 18, 84.0f);
}

static int is_over_gap(const LevelDef *lvl, float x1, float x2) {
  for (int i = 0; i < lvl->gapCount; i++) {
    if (x1 >= lvl->gaps[i].x1 && x2 <= lvl->gaps[i].x2) return 1;
  }
  return 0;
}

static void update_boss(GameState *gs, float dt) {
  BossRT *b = &gs->boss;
  if (!b->active || b->defeated) return;
  const LevelBossDef *bd = &gs->lvl->boss;
  PlayerRT *p = &gs->player;
  b->animTime += dt;
  if (b->invulnTimer > 0.0f) b->invulnTimer -= dt;

  if (b->state == 0) {
    if (p->x >= bd->triggerX) {
      b->state = 1;
      b->introTimer = 1.4f;
    }
    return;
  }
  if (b->state == 1) {
    b->introTimer -= dt;
    if (b->introTimer <= 0.0f) { b->state = 2; b->stateTimer = 1.6f; }
    return;
  }
  if (b->state == 6) {
    b->stateTimer -= dt;
    if (b->stateTimer <= 0.0f) {
      b->defeated = 1;
      complete_level(gs, 1);
    }
    return;
  }

  float spdMult = 1.0f + (float)(b->phase - 1) * 0.22f;
  uint8_t isFly = (b->kind == BOSS_LUCIFERO || b->kind == BOSS_CONDOR || b->kind == BOSS_COSECHA);
  b->stateTimer -= dt;

  if (b->state == 2) {
    b->x += b->vx * spdMult * dt;
    if (isFly) b->y = b->baseY + sinf(b->animTime * 3.5f) * 16.0f;
    if (b->x <= bd->minX) { b->x = bd->minX; b->vx = 58.0f; b->facing = 1; }
    if (b->x >= bd->maxX) { b->x = bd->maxX; b->vx = -58.0f; b->facing = -1; }
    if (b->stateTimer <= 0.0f) {
      b->facing = (p->x < b->x) ? -1 : 1;
      b->state = 3;
      b->stateTimer = 0.58f;
    }
  } else if (b->state == 3) {
    if (b->stateTimer <= 0.0f) {
      int count = (b->phase >= 3) ? 2 : 1;
      if (b->kind == BOSS_COSECHA && b->phase == 4) count = 3;
      for (int i = 0; i < count; i++) {
        float ox = (float)b->facing * (140.0f + (float)i * 22.0f);
        spawn_proj(gs, b->kind, b->x + b->w * 0.5f, b->y + b->h * 0.5f, 12.0f, 12.0f, ox, (i - 0.5f) * 24.0f, 0.0f, 2.8f);
      }
      if (b->kind == BOSS_QUEBRADA || b->kind == BOSS_TITAN || b->kind == BOSS_COSECHA) {
        spawn_proj(gs, 99, b->x - 10.0f, bd->groundY - 14.0f, 18.0f, 14.0f, -125.0f, 0.0f, 0.0f, 2.6f);
        spawn_proj(gs, 99, b->x + b->w, bd->groundY - 14.0f, 18.0f, 14.0f, 125.0f, 0.0f, 0.0f, 2.6f);
      }
      b->state = 5;
      b->stateTimer = 1.05f;
    }
  } else if (b->state == 5) {
    if (isFly) b->y += (bd->groundY - b->h - 22.0f - b->y) * dt * 4.5f;
    if (b->stateTimer <= 0.0f) { b->state = 2; b->stateTimer = 1.5f; b->vx = (float)b->facing * 58.0f; }
  }

  /* Colision jugador <-> proyectiles y cuerpo del jefe */
  if (p->goalState) return;
  uint8_t giant = (p->giantTimer > 0.0f);
  for (int i = 0; i < MAX_PROJ_RT; i++) {
    ProjectileRT *pr = &gs->projectiles[i];
    if (!pr->active) continue;
    if (rects_overlap(p->x, p->y, p->w, p->h, pr->x, pr->y, pr->w, pr->h)) {
      pr->active = 0;
      if (!giant && p->invulnTimer <= 0.0f) { damage_player(gs); return; }
    }
  }
  if (rects_overlap(p->x, p->y, p->w, p->h, b->x, b->y, b->w, b->h)) {
    uint8_t isStomp = (p->vy > 0.0f && p->prevY + p->h <= b->y + b->h * 0.65f);
    if (giant || isStomp) {
      damage_boss(gs);
      p->y = b->y - p->h;
      p->vy = -268.0f;
      p->onGround = 0;
    } else if (p->invulnTimer <= 0.0f) {
      damage_player(gs);
    }
  }
}

void game_update(GameState *gs, const GameInput *in, float dt) {
  if (gs->paused) return;
  if (gs->gameOver) {
    update_gameover(gs, dt);
    return;
  }
  const LevelDef *lvl = gs->lvl;
  PlayerRT *p = &gs->player;
  gs->time += dt;
  if (!p->goalState) gs->sessionTime += dt;

  if (gs->checkpointPopup > 0.0f) gs->checkpointPopup -= dt;
  if (gs->shakeTimer > 0.0f) gs->shakeTimer -= dt;

  /* 1. Actualizar plataformas especiales */
  for (int i = 0; i < lvl->platformCount && i < MAX_PLATS_RT; i++) {
    const LevelPlatform *lp = &lvl->platforms[i];
    PlatRT *rt = &gs->plats[i];
    rt->dx = 0.0f; rt->dy = 0.0f;
    if (lp->flags & 1) {
      float oldX = rt->x;
      rt->x += lp->moveSpeed * (float)rt->moveDir * dt;
      if (rt->x <= lp->moveMin) { rt->x = lp->moveMin; rt->moveDir = 1; }
      if (rt->x >= lp->moveMax) { rt->x = lp->moveMax; rt->moveDir = -1; }
      rt->dx = rt->x - oldX;
    } else if (lp->flags & 2) {
      float oldY = rt->y;
      rt->y += lp->moveSpeed * (float)rt->moveDir * dt;
      if (rt->y <= lp->moveMin) { rt->y = lp->moveMin; rt->moveDir = 1; }
      if (rt->y >= lp->moveMax) { rt->y = lp->moveMax; rt->moveDir = -1; }
      rt->dy = rt->y - oldY;
    }
    if (lp->flags & 4) {
      if (rt->fallen) {
        rt->respawnTimer -= dt;
        if (rt->respawnTimer <= 0.0f) { rt->fallen = 0; rt->crumbling = 0; rt->y = rt->baseY; }
      } else if (rt->crumbling) {
        rt->crumbleTimer -= dt;
        if (rt->crumbleTimer <= 0.0f) { rt->fallen = 1; rt->respawnTimer = 2.6f; }
      }
    }
    if (lp->flags & 32) {
      float oldY = rt->y;
      rt->swayPhase += dt * (rt->occupied ? 5.8f : 2.1f);
      float target = rt->occupied ? (5.5f + sinf(rt->swayPhase) * 2.4f) : sinf(rt->swayPhase) * 1.1f;
      rt->dip += (target - rt->dip) * dt * 8.0f;
      rt->y = rt->baseY + rt->dip;
      rt->dy = rt->y - oldY;
      rt->occupied = 0;
    }
    if (lp->flags & 16) {
      float per = (lp->aux > 0.1f) ? lp->aux : 3.4f;
      float onT = per * 0.68f;
      rt->ghostTimer = fmodf(rt->ghostTimer + dt, per);
      rt->ghostSolid = (rt->ghostTimer < onT);
      rt->ghostWarn = (rt->ghostSolid && rt->ghostTimer > onT - 0.6f);
      rt->ghostAlpha = rt->ghostSolid ? (rt->ghostWarn ? 0.55f : 0.92f) : 0.14f;
    }
    if (lp->switchIdx >= 0 && lp->switchIdx < MAX_SWITCH_RT) {
      uint8_t on = gs->switches[lp->switchIdx];
      rt->ghostSolid = on;
      rt->ghostAlpha = on ? 1.0f : 0.14f;
    }
  }

  /* 2. Hazards periódicos */
  for (int i = 0; i < lvl->hazardCount && i < MAX_HAZARD_RT; i++) {
    const LevelHazard *hz = &lvl->hazards[i];
    if (hz->period <= 0.01f) continue;
    gs->hazardTimer[i] = fmodf(gs->hazardTimer[i] + dt, hz->period);
    float frac = gs->hazardTimer[i] / hz->period;
    if (frac < 0.50f) { gs->hazardPhase[i] = 0; gs->hazardVal[i] = 0.0f; }
    else if (frac < 0.72f) { gs->hazardPhase[i] = 1; gs->hazardVal[i] = 0.25f; }
    else { gs->hazardPhase[i] = 2; gs->hazardVal[i] = 1.0f; }
  }

  /* 3. Proyectiles & partículas */
  for (int i = 0; i < MAX_PROJ_RT; i++) {
    ProjectileRT *pr = &gs->projectiles[i];
    if (!pr->active) continue;
    pr->x += pr->vx * dt;
    pr->vy += pr->gravity * dt;
    pr->y += pr->vy * dt;
    pr->life -= dt;
    if (pr->life <= 0.0f) pr->active = 0;
  }
  for (int i = 0; i < MAX_PART_RT; i++) {
    ParticleRT *pt = &gs->particles[i];
    if (!pt->active) continue;
    pt->x += pt->vx * dt;
    pt->y += pt->vy * dt;
    pt->vy += pt->gravity * dt;
    if (pt->kind == PART_LEAF) {
      pt->vx *= (1.0f - dt * 1.4f);
      pt->x += sinf(gs->time * 7.0f + (float)i) * 18.0f * dt;
    } else if (pt->kind == PART_DUST) {
      pt->vx *= (1.0f - dt * 2.5f);
    }
    if ((pt->kind == PART_BEAN || pt->kind == PART_CHERRY || pt->kind == PART_ROCK) &&
        pt->y >= lvl->groundY - pt->size && pt->vy > 0.0f) {
      pt->y = lvl->groundY - pt->size;
      if (pt->bounces < 2 && pt->vy > 30.0f) {
        pt->vy = -pt->vy * (pt->kind == PART_ROCK ? 0.28f : 0.40f);
        pt->vx *= 0.65f;
        pt->bounces++;
      } else {
        pt->vy = 0.0f;
        pt->vx *= 0.4f;
      }
    }
    pt->life -= dt;
    if (pt->life <= 0.0f) pt->active = 0;
  }

  /* Avanza animacion visual de sacos abriendose */
  for (int i = 0; i < lvl->sackCount && i < MAX_SACKS_RT; i++) {
    if (gs->sacks[i].broken && gs->sacks[i].openTimer > 0.0f) {
      gs->sacks[i].openTimer -= dt;
      if (gs->sacks[i].openTimer < 0.0f) gs->sacks[i].openTimer = 0.0f;
    }
  }

  /* 4. Secuencia de celebración / deslizamiento en cambur */
  if (p->goalState == 1) {
    p->animTime += dt;
    p->y += lvl->goal.slideSpeed * dt;
    if (p->y + p->h >= lvl->goal.y) {
      p->y = lvl->goal.y - p->h;
      complete_level(gs, 0);
    }
    return;
  }
  if (p->goalState == 2) {
    p->animTime += dt;
    if (gs->levelIndex + 1 < CI_LEVEL_COUNT) {
      gs->advanceTimer -= dt;
      if (gs->advanceTimer <= 0.0f || in->restartPressed || in->jumpPressed) {
        game_load_level(gs, gs->levelIndex + 1, 1, 1);
      }
    } else if (in->restartPressed || in->jumpPressed) {
      game_load_level(gs, 0, 0, 0);
    }
    return;
  }

  /* 5. Física del jugador */
  p->prevY = p->y;
  if (p->standingPlat >= 0 && p->standingPlat < lvl->platformCount) {
    p->x += gs->plats[p->standingPlat].dx;
    p->y += gs->plats[p->standingPlat].dy;
    p->prevY = p->y;
  }
  uint8_t slippery = (p->standingPlat >= 0 && (lvl->platforms[p->standingPlat].flags & 64));
  if (p->invulnTimer > 0.0f) p->invulnTimer -= dt;
  if (p->speedTimer > 0.0f) p->speedTimer -= dt;
  if (p->giantTimer > 0.0f) p->giantTimer -= dt;

  float envPush = 0.0f;
  uint8_t inWater = 0;
  for (int i = 0; i < lvl->zoneCount; i++) {
    const LevelZone *z = &lvl->zones[i];
    if (p->x + p->w <= z->x1 || p->x >= z->x2) continue;
    if (z->kind == 0) {
      envPush += z->force + (z->varAmp > 0.0f ? sinf(gs->time * z->varFreq) * z->varAmp : 0.0f);
    } else if (z->kind == 1 && p->y + p->h >= lvl->groundY - 12.0f) {
      envPush += z->force;
    } else if (z->kind == 2 && p->y + p->h >= lvl->groundY - 10.0f) {
      inWater = 1;
    } else if (z->kind == 3 && p->onGround) {
      envPush += z->force;
    }
  }
  if (p->standingPlat >= 0 && lvl->platforms[p->standingPlat].type == PLAT_CONVEYOR) {
    envPush += lvl->platforms[p->standingPlat].aux;
  }

  float spdMult = (p->speedTimer > 0.0f ? P_SPEED_MULT : 1.0f) * (inWater ? 0.56f : 1.0f);
  float maxSpd = P_MOVE_SPEED * spdMult;
  int moveDir = (in->right ? 1 : 0) - (in->left ? 1 : 0);
  if (moveDir != 0) {
    p->facing = (int8_t)moveDir;
    float accel = (p->onGround ? P_GROUND_ACCEL : P_AIR_ACCEL) * (slippery ? 0.68f : 1.0f);
    p->vx += (float)moveDir * accel * dt;
    if (p->vx > maxSpd) p->vx = maxSpd;
    if (p->vx < -maxSpd) p->vx = -maxSpd;
  } else {
    float decel = p->onGround ? P_GROUND_FRIC * (slippery ? 0.20f : 1.0f) : P_AIR_DRAG;
    if (fabsf(p->vx) <= decel * dt) p->vx = 0.0f;
    else p->vx -= (p->vx > 0.0f ? 1.0f : -1.0f) * decel * dt;
  }

  if (p->onGround) p->coyoteTimer = P_COYOTE;
  else if (p->coyoteTimer > 0.0f) p->coyoteTimer -= dt;
  if (in->jumpPressed) p->jumpBufferTimer = P_BUFFER;
  else if (p->jumpBufferTimer > 0.0f) p->jumpBufferTimer -= dt;

  if (p->jumpBufferTimer > 0.0f && p->coyoteTimer > 0.0f) {
    p->vy = P_JUMP_VEL * (inWater ? 0.86f : 1.0f);
    p->onGround = 0;
    p->coyoteTimer = 0.0f;
    p->jumpBufferTimer = 0.0f;
    audio_nds_sfx(SFX_JUMP);
    if (inWater) spawn_water_splash(gs, p->x + 7.0f, p->y + p->h);
    else spawn_dust_puff(gs, p->x + 7.0f, p->y + p->h, 4);
  }
  if (in->jumpReleased && p->vy < 0.0f) p->vy *= P_JUMP_CUT;

  float grav = P_GRAVITY * (p->vy > 0.0f ? P_FALL_MULT : (in->jumpHeld ? P_HOLD_MULT : 1.0f));
  p->vy += grav * dt;
  if (p->vy > P_MAX_FALL) p->vy = P_MAX_FALL;

  /* Eje X */
  p->x += (p->vx + envPush) * dt;
  if (p->x < 4.0f) { p->x = 4.0f; p->vx = 0.0f; }
  if (p->x + p->w > lvl->width - 4.0f) { p->x = lvl->width - 4.0f - p->w; p->vx = 0.0f; }

  for (int i = 0; i < lvl->platformCount && i < MAX_PLATS_RT; i++) {
    PlatRT *rt = &gs->plats[i];
    if (rt->fallen || !rt->ghostSolid) continue;
    if (rects_overlap(p->x, p->y, p->w, p->h, rt->x, rt->y, rt->w, rt->h)) {
      if (p->vx > 0.0f) p->x = rt->x - p->w;
      else if (p->vx < 0.0f) p->x = rt->x + rt->w;
      p->vx = 0.0f;
    }
  }
  for (int i = 0; i < lvl->doorCount; i++) {
    const LevelDoor *dr = &lvl->doors[i];
    if (gs->switches[dr->switchId]) continue;
    if (rects_overlap(p->x, p->y, p->w, p->h, dr->x, dr->y, dr->w, dr->h)) {
      if (p->vx > 0.0f) p->x = dr->x - p->w;
      else if (p->vx < 0.0f) p->x = dr->x + dr->w;
      p->vx = 0.0f;
    }
  }

  /* Eje Y */
  p->y += p->vy * dt;
  p->onGround = 0;
  p->standingPlat = -1;
  for (int i = 0; i < lvl->platformCount && i < MAX_PLATS_RT; i++) {
    const LevelPlatform *lp = &lvl->platforms[i];
    PlatRT *rt = &gs->plats[i];
    if (rt->fallen || !rt->ghostSolid) continue;
    if (rects_overlap(p->x, p->y, p->w, p->h, rt->x, rt->y, rt->w, rt->h)) {
      if (p->vy >= 0.0f) {
        p->y = rt->y - p->h;
        p->vy = 0.0f;
        p->onGround = 1;
        p->standingPlat = (int16_t)i;
        if (lp->flags & 32) rt->occupied = 1;
        if ((lp->flags & 4) && !rt->crumbling) { rt->crumbling = 1; rt->crumbleTimer = 0.52f; }
      } else if (!(lp->flags & (8 | 16)) && lp->switchIdx < 0) {
        p->y = rt->y + rt->h;
        p->vy = 0.0f;
      }
    }
  }

  /* Suelo principal respetando barrancos */
  if (!is_over_gap(lvl, p->x + 2.0f, p->x + p->w - 2.0f) &&
      p->y + p->h >= lvl->groundY && p->prevY + p->h <= lvl->groundY + 12.0f) {
    p->y = lvl->groundY - p->h;
    p->vy = 0.0f;
    p->onGround = 1;
  }

  /* Sacos rompibles */
  for (int i = 0; i < lvl->sackCount && i < MAX_SACKS_RT; i++) {
    if (gs->sacks[i].broken) continue;
    const LevelSack *sk = &lvl->sacks[i];
    if (p->giantTimer > 0.0f && rects_overlap(p->x - 4.0f, p->y - 8.0f, p->w + 8.0f, p->h + 8.0f, sk->x, sk->y, 24.0f, 26.0f)) {
      gs->sacks[i].broken = 1;
      gs->sacks[i].openTimer = 0.85f;
      gs->coffee += sk->cherries; gs->score += sk->cherries * 15u;
      audio_nds_sfx(SFX_SACK);
      spawn_sack_burst(gs, sk->x + 12.0f, sk->y + 13.0f);
      continue;
    }
    if (p->prevY >= sk->y + 18.0f && p->x + p->w > sk->x && p->x < sk->x + 24.0f && p->y - 3.0f <= sk->y + 26.0f && p->y + p->h > sk->y) {
      gs->sacks[i].broken = 1;
      gs->sacks[i].openTimer = 0.85f;
      p->y = sk->y + 27.0f;
      if (p->vy < 0.0f) p->vy = 0.0f;
      gs->coffee += sk->cherries; gs->score += sk->cherries * 15u;
      if (sk->secret) gs->save.secretsFound++;
      if (sk->powerUp) {
        if (sk->powerUp == PU_SPEED) p->speedTimer = 10.0f;
        else if (sk->powerUp == PU_GIANT) p->giantTimer = 8.0f;
        audio_nds_sfx(SFX_POWERUP);
      } else {
        audio_nds_sfx(SFX_SACK);
      }
      spawn_sack_burst(gs, sk->x + 12.0f, sk->y + 13.0f);
    } else if (rects_overlap(p->x, p->y, p->w, p->h, sk->x, sk->y, 24.0f, 26.0f) && p->prevY + p->h <= sk->y + 6.0f && p->vy >= 0.0f) {
      p->y = sk->y - p->h; p->vy = 0.0f; p->onGround = 1;
    }
  }

  /* Interruptores */
  for (int i = 0; i < lvl->switchCount && i < MAX_SWITCH_RT; i++) {
    if (gs->switches[i]) continue;
    const LevelSwitch *sw = &lvl->switches[i];
    if (fabsf(p->x + 7.0f - (sw->x + 8.0f)) < 22.0f && fabsf(p->y + p->h - sw->y) < 32.0f) {
      gs->switches[i] = 1;
      audio_nds_sfx(SFX_CHECKPOINT);
      spawn_particles(gs, sw->x + 8.0f, sw->y - 16.0f, 0xFFFFE46Bu, 8, 56.0f);
    }
  }

  /* Hazards activos (cascadas, updrafts, chorros, vapor, prensas, rayos) */
  for (int i = 0; i < lvl->hazardCount && i < MAX_HAZARD_RT; i++) {
    const LevelHazard *hz = &lvl->hazards[i];
    if (hz->kind == 0 && hz->pushDown && rects_overlap(p->x, p->y, p->w, p->h, hz->x, hz->y, hz->w, hz->h)) {
      p->vy += hz->offset * dt;
    } else if (hz->kind == 5 && rects_overlap(p->x, p->y, p->w, p->h, hz->x, hz->y, hz->w, hz->h)) {
      p->vy += hz->offset * dt;
      if (p->vy < -230.0f) p->vy = -230.0f;
    } else if (gs->hazardPhase[i] == 2 && p->giantTimer <= 0.0f && p->invulnTimer <= 0.0f) {
      float hy = (hz->kind == 1 || hz->kind == 2) ? (hz->y - hz->h) : hz->y;
      if (rects_overlap(p->x, p->y, p->w, p->h, hz->x - (hz->kind == 1 || hz->kind == 2 ? hz->w * 0.4f : 0.0f), hy, hz->w, hz->h)) {
        damage_player(gs);
        return;
      }
    }
  }

  /* Cerezas */
  for (int i = 0; i < lvl->cherryCount && i < MAX_CHERRY_RT; i++) {
    if (gs->cherries[i].collected) continue;
    if (rects_overlap(p->x, p->y, p->w, p->h, lvl->cherries[i].x, lvl->cherries[i].y, 12.0f, 12.0f)) {
      gs->cherries[i].collected = 1;
      gs->coffee += 1;
      gs->score += 10;
      audio_nds_sfx(SFX_CHERRY);
      spawn_particles(gs, lvl->cherries[i].x + 6.0f, lvl->cherries[i].y + 6.0f, 0xFFFF6B57u, 5, 42.0f);
    }
  }

  /* Checkpoint */
  if (!gs->checkpointActive) {
    if (p->x + p->w >= lvl->checkpointX - 6.0f && p->x <= lvl->checkpointX + 20.0f &&
        p->y + p->h >= lvl->checkpointY - 52.0f && p->y <= lvl->checkpointY + 4.0f) {
      gs->checkpointActive = 1;
      gs->checkpointPopup = 1.6f;
      audio_nds_sfx(SFX_CHECKPOINT);
      p->spawnX = lvl->checkpointX - 4.0f;
      p->spawnY = lvl->checkpointY - p->h;
      spawn_particles(gs, lvl->checkpointX + 6.0f, lvl->checkpointY - 36.0f, 0xFFFFE46Bu, 10, 62.0f);
    }
  }

  /* Caida al precipicio */
  if (p->y > CI_VIEW_H + 26.0f) {
    if (is_over_gap(lvl, p->x + 2.0f, p->x + p->w - 2.0f)) {
      spawn_rock_chips(gs, p->x + 7.0f, lvl->groundY + 6.0f);
    }
    damage_player(gs);
    return;
  }

  /* Enemigos */
  for (int i = 0; i < lvl->enemyCount && i < MAX_ENEMIES_RT; i++) {
    const LevelEnemy *le = &lvl->enemies[i];
    EnemyRT *e = &gs->enemies[i];
    if (e->state == 2) continue;
    e->animTime += dt;
    if (e->state == 1) {
      e->defeatedTimer -= dt;
      if (e->defeatedTimer <= 0.0f) e->state = 2;
      continue;
    }
    e->x += e->vx * dt;
    if (e->x <= le->minX) { e->x = le->minX; e->vx = le->speed; e->facing = 1; }
    if (e->x >= le->maxX) { e->x = le->maxX; e->vx = -le->speed; e->facing = -1; }
    float ew = 18.0f, eh = (le->kind == ENEMY_BIRD) ? 12.0f : 10.0f;
    if (rects_overlap(p->x, p->y, p->w, p->h, e->x, e->y, ew, eh)) {
      if (p->giantTimer > 0.0f) {
        e->state = 1; e->defeatedTimer = 0.45f; gs->score += 25; gs->coffee += 1;
        audio_nds_sfx(SFX_STOMP);
        spawn_particles(gs, e->x + 9.0f, e->y + 5.0f, 0xFFFFE46Bu, 8, 52.0f);
      } else if (p->vy > 0.0f && p->prevY + p->h <= e->y + eh * 0.72f) {
        e->state = 1; e->defeatedTimer = 0.45f; p->y = e->y - p->h; p->vy = -225.0f; p->onGround = 0;
        audio_nds_sfx(SFX_STOMP);
        spawn_particles(gs, e->x + 9.0f, e->y + 5.0f, 0xFFD8F5A2u, 8, 48.0f);
      } else if (p->invulnTimer <= 0.0f) {
        damage_player(gs);
        return;
      }
    }
  }

  /* Jefe */
  update_boss(gs, dt);

  /* Meta (simple o cambur) */
  if (lvl->goal.goalType == GOAL_SIMPLE) {
    if (p->x + p->w >= lvl->goal.x + 6.0f && p->x <= lvl->goal.x + lvl->goal.w - 6.0f && p->y + p->h >= lvl->goal.y - 58.0f) {
      complete_level(gs, 0);
    }
  } else if (lvl->goal.goalType == GOAL_BANANA) {
    if (p->x + p->w >= lvl->goal.x - 2.0f && p->x <= lvl->goal.x + lvl->goal.w + 2.0f &&
        p->y + p->h <= lvl->goal.y - 28.0f && p->y + p->h >= lvl->goal.topY + 10.0f) {
      p->goalState = 1;
      p->x = lvl->goal.x - p->w + 3.0f;
      p->vx = 0.0f; p->vy = 0.0f; p->invulnTimer = 99.0f;
      gs->bonusCherries = 5;
      gs->coffee += 5; gs->score += 150;
      audio_nds_sfx(SFX_GOAL);
    }
  }

  /* Cámara suave */
  p->animTime += dt;
  float targetX = p->x + p->w * 0.5f + (float)p->facing * 38.0f - CI_VIEW_W * 0.5f;
  if (gs->boss.active && !gs->boss.defeated && gs->boss.state != 0) {
    targetX = (p->x + gs->boss.x) * 0.5f - CI_VIEW_W * 0.45f;
  }
  gs->camX += (targetX - gs->camX) * dt * 6.0f;
  if (gs->camX < 0.0f) gs->camX = 0.0f;
  float maxCam = lvl->width - CI_VIEW_W;
  if (maxCam < 0.0f) maxCam = 0.0f;
  if (gs->camX > maxCam) gs->camX = maxCam;

  float targetY = 0.0f;
  if (lvl->allowVerticalCam) {
    targetY = p->y - CI_VIEW_H * 0.56f;
    if (targetY < -72.0f) targetY = -72.0f;
    if (targetY > 0.0f) targetY = 0.0f;
  }
  gs->camY += (targetY - gs->camY) * dt * 5.0f;
}
