/* Generado automaticamente por tools/export_levels.js — NO editar a mano */
#ifndef LEVELS_DATA_H
#define LEVELS_DATA_H

#include <stdint.h>

#define CI_WORLD_COUNT 10
#define CI_LEVEL_COUNT 40
#define CI_WORLD_GROUND_Y 232.0f
#define CI_VIEW_W 480.0f
#define CI_VIEW_H 270.0f

enum PlatType {
  PLAT_DIRT = 0, PLAT_WOOD = 1, PLAT_BRANCH = 2, PLAT_STONE = 3,
  PLAT_LOG = 4, PLAT_BRIDGE = 5, PLAT_CONVEYOR = 6, PLAT_GEAR = 7,
  PLAT_SACKSTACK = 8, PLAT_METAL = 9, PLAT_CEILING = 10
};
enum GoalType { GOAL_SIMPLE = 0, GOAL_BANANA = 1, GOAL_BOSS = 2 };
enum BossKind { BOSS_NONE = 0, BOSS_SNAKE = 1, BOSS_QUEBRADA = 2, BOSS_LUCIFERO = 3, BOSS_CONDOR = 4, BOSS_CAPATAZ = 5, BOSS_TITAN = 6, BOSS_COSECHA = 7 };
enum PowerKind { PU_NONE = 0, PU_SPEED = 1, PU_GIANT = 2 };
enum EnemyKind { ENEMY_SNAKE = 0, ENEMY_WORM = 1, ENEMY_BIRD = 2 };

typedef struct { float x1, x2; uint8_t isRiver; } LevelGap;
typedef struct {
  float x, y, w, h;
  uint8_t type;
  uint8_t flags; /* 1=moveX 2=moveY 4=crumble 8=ghost 16=ghostCycle 32=sway 64=slippery 128=secret */
  float moveMin, moveMax, moveSpeed;
  float aux; /* conveyorSpeed / ghostPeriod */
  float aux2; /* ghostOffset / onRatio */
  int8_t switchIdx; /* -1 si no depende de interruptor */
} LevelPlatform;
typedef struct { float x, y; } LevelCherry;
typedef struct { float x, y; uint8_t cherries; uint8_t powerUp; uint8_t secret; uint8_t nearBoss; } LevelSack;
typedef struct { uint8_t kind; float x, y, minX, maxX, speed; int8_t facing; uint8_t flags; /* 1=hiding 2=jumping 4=nocturnal */ } LevelEnemy;
typedef struct { float x1, x2, force, varAmp, varFreq; uint8_t kind; /* 0=wind 1=current 2=water 3=slope 4=fog 5=cave */ } LevelZone;
typedef struct { float x, y, w, h, period, offset; uint8_t kind; /* 0=waterfall 1=geyser 2=steam 3=press 4=lightning 5=updraft */ uint8_t pushDown; } LevelHazard;
typedef struct { float x, y; uint8_t id; } LevelSwitch;
typedef struct { float x, y, w, h; uint8_t switchId; } LevelDoor;
typedef struct {
  uint8_t kind;
  float x, y, minX, maxX, triggerX, groundY;
  int8_t maxHp;
} LevelBossDef;
typedef struct {
  uint8_t goalType;
  float x, y, w, topY, slideSpeed;
} LevelGoalDef;
typedef struct {
  const char *id;
  const char *name;
  const char *signTop;
  const char *signBottom;
  uint8_t world;
  uint8_t nightMode;
  uint8_t allowVerticalCam;
  float rainIntensity;
  float width;
  float groundY;
  float checkpointX, checkpointY;
  LevelGoalDef goal;
  LevelBossDef boss;
  const LevelGap *gaps; uint16_t gapCount;
  const LevelPlatform *platforms; uint16_t platformCount;
  const LevelCherry *cherries; uint16_t cherryCount;
  const LevelSack *sacks; uint16_t sackCount;
  const LevelEnemy *enemies; uint16_t enemyCount;
  const LevelZone *zones; uint16_t zoneCount;
  const LevelHazard *hazards; uint16_t hazardCount;
  const LevelSwitch *switches; uint16_t switchCount;
  const LevelDoor *doors; uint16_t doorCount;
} LevelDef;

extern const LevelDef CI_LEVELS[CI_LEVEL_COUNT];
extern const char *CI_WORLD_TITLES[CI_WORLD_COUNT];

#endif
