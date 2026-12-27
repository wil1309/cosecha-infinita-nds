#ifndef AUDIO_NDS_H
#define AUDIO_NDS_H

#include <stdint.h>

enum {
  SFX_JUMP = 0,
  SFX_CHERRY = 1,
  SFX_SACK = 2,
  SFX_STOMP = 3,
  SFX_POWERUP = 4,
  SFX_HURT = 5,
  SFX_CHECKPOINT = 6,
  SFX_GOAL = 7
};

void audio_nds_init(void);
void audio_nds_set_muted(int muted);
void audio_nds_sfx(int sfxId);
void audio_nds_update(int paused, uint32_t frames);

#endif
