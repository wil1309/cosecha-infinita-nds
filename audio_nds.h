#ifndef AUDIO_NDS_H
#define AUDIO_NDS_H

#include <stdint.h>

enum {
  SFX_JUMP = 0,
  SFX_CHERRY = 1,
  SFX_SACK = 2,
  SFX_STOMP = 3,
  SFX_POWERUP = 4,     /* Sonido especial (10%) */
  SFX_HURT = 5,
  SFX_CHECKPOINT = 6,  /* Sonido especial (10%) */
  SFX_GOAL = 7,        /* Sonido especial (10%) */
  SFX_UI = 8,          /* Interfaz (25%) */
  SFX_GAMEOVER = 9     /* Sonido especial suave (10%) */
};

/* Balance por defecto (porcentajes relativos al volumen maestro) */
#define CI_AUDIO_MASTER_DEFAULT  100
#define CI_AUDIO_MUSIC_DEFAULT    75
#define CI_AUDIO_SPECIAL_DEFAULT  10
#define CI_AUDIO_SFX_DEFAULT      35
#define CI_AUDIO_UI_DEFAULT       25

void audio_nds_init(void);
void audio_nds_set_muted(int muted);
void audio_nds_set_volumes(uint8_t masterPct, uint8_t musicPct, uint8_t specialPct,
                           uint8_t sfxPct, uint8_t uiPct);
void audio_nds_sfx(int sfxId);
void audio_nds_update(int paused, uint32_t frames);

#endif
