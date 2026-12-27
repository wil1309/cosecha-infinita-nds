#ifndef SAVE_NDS_H
#define SAVE_NDS_H

#include <stdint.h>

typedef struct {
  uint32_t magic;
  uint16_t version;
  uint16_t unlockedLevel;     /* 0..39 */
  uint16_t lastLevel;         /* 0..39 */
  uint16_t secretsFound;
  uint32_t bestCoffee;
  uint32_t bestScore;
  uint32_t totalTimeSec;
  uint8_t  campaignCompleted;
  uint8_t  muted;
  uint16_t reserved;
} SaveDataNDS;

void save_nds_set_enabled(int enabled);
void save_nds_load(SaveDataNDS *out);
void save_nds_persist(const SaveDataNDS *data);
void save_nds_unlock_up_to(SaveDataNDS *data, uint16_t levelIdx);

#endif
