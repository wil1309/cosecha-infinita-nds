#include "save_nds.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define SAVE_MAGIC 0x43494231u /* "CIB1" */
#define SAVE_VER   1
#define SAVE_DIR   "fat:/CosechaInfinita"
#define SAVE_PATH  "fat:/CosechaInfinita/save.dat"

static int g_fatEnabled = 0;

void save_nds_set_enabled(int enabled) {
  g_fatEnabled = enabled ? 1 : 0;
}

static void init_defaults(SaveDataNDS *out) {
  memset(out, 0, sizeof(*out));
  out->magic = SAVE_MAGIC;
  out->version = SAVE_VER;
}

void save_nds_load(SaveDataNDS *out) {
  init_defaults(out);
  if (!g_fatEnabled) return;
  FILE *fp = fopen(SAVE_PATH, "rb");
  if (!fp) return;
  SaveDataNDS tmp;
  size_t got = fread(&tmp, 1, sizeof(tmp), fp);
  fclose(fp);
  if (got == sizeof(tmp) && tmp.magic == SAVE_MAGIC && tmp.version == SAVE_VER) {
    if (tmp.unlockedLevel > 39) tmp.unlockedLevel = 39;
    if (tmp.lastLevel > 39) tmp.lastLevel = 39;
    *out = tmp;
  }
}

void save_nds_persist(const SaveDataNDS *data) {
  if (!g_fatEnabled) return;
  mkdir(SAVE_DIR, 0777);
  FILE *fp = fopen(SAVE_PATH, "wb");
  if (!fp) return;
  fwrite(data, 1, sizeof(*data), fp);
  fclose(fp);
}

void save_nds_unlock_up_to(SaveDataNDS *data, uint16_t levelIdx) {
  if (levelIdx > 39) levelIdx = 39;
  if (levelIdx > data->unlockedLevel) {
    data->unlockedLevel = levelIdx;
    save_nds_persist(data);
  }
}
