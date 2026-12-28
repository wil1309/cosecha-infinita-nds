#ifndef GAME_H
#define GAME_H

#include "levels_data.h"
#include "save_nds.h"
#include <stdint.h>

#define MAX_PLATS_RT   64
#define MAX_ENEMIES_RT 32
#define MAX_SACKS_RT   24
#define MAX_CHERRY_RT  64
#define MAX_PU_RT      8
#define MAX_PART_RT    48
#define MAX_PROJ_RT    16
#define MAX_SWITCH_RT  8
#define MAX_HAZARD_RT  24

typedef struct {
  float x, y, w, h;
  float baseX, baseY;
  float dx, dy;
  int8_t moveDir;
  uint8_t crumbling, fallen, occupied;
  float crumbleTimer, respawnTimer;
  float ghostTimer, ghostAlpha;
  uint8_t ghostSolid, ghostWarn;
  float swayPhase, dip;
} PlatRT;

typedef struct {
  float x, y, vx, vy;
  int8_t facing;
  uint8_t state; /* 0=patrol 1=defeated 2=removed */
  uint8_t hidden;
  float animTime, defeatedTimer, hideTimer, jumpTimer;
} EnemyRT;

typedef struct {
  uint8_t broken;
  float openTimer; /* Animacion de apertura del saco roto (0..0.9s) */
} SackRT;

typedef struct {
  uint8_t collected;
} CherryRT;

typedef struct {
  uint8_t active, kind;
  float x, y, targetY, time;
} PowerUpRT;

enum ParticleKind {
  PART_SPARK  = 0,
  PART_BEAN   = 1, /* Grano de cafe tostado con surco + rebote */
  PART_DUST   = 2, /* Polvo suave al caer */
  PART_SCRAP  = 3, /* Trozo de yute del saco */
  PART_ROCK   = 4, /* Piedra / tierra */
  PART_WATER  = 5, /* Salpicadura de agua */
  PART_LEAF   = 6, /* Hoja / vegetacion */
  PART_CHERRY = 7  /* Cereza de cafe roja + rebote */
};

typedef struct {
  uint8_t active, kind, bounces, rot;
  float x, y, vx, vy, gravity, life, maxLife, size;
  uint32_t color;
} ParticleRT;

#define MAX_GO_BEANS 34
typedef struct {
  uint8_t active, bounces, size, isCherry, rot;
  float x, y, vx, vy;
  uint32_t color, shade;
} GoBeanRT;

typedef struct {
  uint8_t active, kind;
  float x, y, w, h, vx, vy, gravity, life;
} ProjectileRT;

typedef struct {
  float x, y, baseY, prevY, vx, vy;
  float spawnX, spawnY;
  float w, h;
  int8_t facing;
  uint8_t onGround;
  int16_t standingPlat; /* -1 si no esta en plataforma */
  float coyoteTimer, jumpBufferTimer, invulnTimer;
  float speedTimer, giantTimer;
  uint8_t goalState; /* 0=none 1=sliding 2=celebrating */
  int8_t lives, maxLives;
  float animTime;
} PlayerRT;

typedef struct {
  uint8_t active, defeated;
  uint8_t kind;
  uint8_t state; /* 0=idle 1=intro 2=patrol 3=telegraph 4=attack 5=recover 6=defeated */
  uint8_t phase, attackType;
  int8_t hp, maxHp, facing;
  float x, y, baseY, w, h, vx, vy;
  float stateTimer, introTimer, invulnTimer, animTime;
} BossRT;

typedef struct {
  int16_t levelIndex;
  const LevelDef *lvl;
  PlayerRT player;
  SaveDataNDS save;
  uint8_t devMode;
  uint8_t paused;
  uint8_t gameOver;
  uint8_t gameOverMenu;
  uint8_t gameOverReady;
  float   gameOverTimer;
  float   gameOverSpawnAcc;
  uint8_t gameOverSpawned;
  uint32_t gameOverLostCoffee;
  GoBeanRT goBeans[MAX_GO_BEANS];
  uint8_t checkpointActive;
  float checkpointPopup;
  float camX, camY, shakeTimer, shakeMag;
  float time, advanceTimer, sessionTime;
  uint32_t coffee, score;
  uint8_t bonusCherries;

  PlatRT plats[MAX_PLATS_RT];
  EnemyRT enemies[MAX_ENEMIES_RT];
  SackRT sacks[MAX_SACKS_RT];
  CherryRT cherries[MAX_CHERRY_RT];
  uint8_t switches[MAX_SWITCH_RT];
  float hazardTimer[MAX_HAZARD_RT];
  uint8_t hazardPhase[MAX_HAZARD_RT];
  float hazardVal[MAX_HAZARD_RT];
  PowerUpRT powerUps[MAX_PU_RT];
  ParticleRT particles[MAX_PART_RT];
  ProjectileRT projectiles[MAX_PROJ_RT];
  BossRT boss;
} GameState;

typedef struct {
  uint8_t left, right, jumpHeld, jumpPressed, jumpReleased, restartPressed;
} GameInput;

void game_init(GameState *gs);
void game_load_level(GameState *gs, int index, uint8_t keepScore, uint8_t keepLives);
void game_retry_from_gameover(GameState *gs);
void game_update(GameState *gs, const GameInput *in, float dt);
int  game_can_access_world(const GameState *gs, int worldIdx);

#endif
