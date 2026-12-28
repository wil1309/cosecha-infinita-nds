#include "audio_nds.h"
#include <nds.h>

#ifdef HAVE_REAL_MUSIC
extern const signed short CI_MUSIC_PCM[];
extern const unsigned int CI_MUSIC_BYTES;
extern const unsigned int CI_MUSIC_RATE;
#endif

/* Balance independiente (0..100%) relativo al volumen maestro */
static uint8_t g_masterPct  = CI_AUDIO_MASTER_DEFAULT;
static uint8_t g_musicPct   = CI_AUDIO_MUSIC_DEFAULT;
static uint8_t g_specialPct = CI_AUDIO_SPECIAL_DEFAULT;
static uint8_t g_sfxPct     = CI_AUDIO_SFX_DEFAULT;
static uint8_t g_uiPct      = CI_AUDIO_UI_DEFAULT;

/* Conversion exacta porcentaje (0..100) -> escala hardware Nintendo DS (0..127) */
static u8 pct_to_hw(uint8_t pct) {
  uint32_t v = ((uint32_t)pct * (uint32_t)g_masterPct * 127u) / 10000u;
  if (v > 127u) v = 127u;
  return (u8)v;
}

/* Canales hardware DS (max 16) */
static int g_audioReady   = 0;
static int g_muted        = 0;
static int g_bgmCh        = -1;
static int g_melCh        = -1;
static int g_basCh        = -1;
static int g_sfxCh        = -1;
static int g_noiCh        = -1;
static int g_musicPlaying = 0;

#ifndef HAVE_REAL_MUSIC
static uint32_t g_musicTick = 0;
static uint8_t  g_musicStep = 0;
static const uint16_t MEL_NOTES[32] = {
  392, 494, 587, 494,  659, 587, 494, 0,
  440, 523, 659, 523,  587, 494, 440, 0,
  392, 494, 587, 659,  784, 659, 587, 494,
  523, 494, 440, 392,  440, 0,   392, 0
};
static const uint16_t BAS_NOTES[32] = {
  196, 0, 294, 0,  196, 0, 294, 0,
  220, 0, 330, 0,  147, 0, 220, 0,
  196, 0, 294, 0,  196, 0, 294, 0,
  165, 0, 247, 0,  147, 0, 196, 0
};
#endif

static int      g_sfxId   = -1;
static uint16_t g_sfxTick = 0;
static uint16_t g_noiTick = 0;

static void kill_ch(int *ch) {
  if (*ch >= 0) {
    soundKill(*ch);
    *ch = -1;
  }
}

static void stop_music(void) {
  kill_ch(&g_bgmCh);
  kill_ch(&g_melCh);
  kill_ch(&g_basCh);
  g_musicPlaying = 0;
}

static void stop_all(void) {
  stop_music();
  kill_ch(&g_sfxCh);
  kill_ch(&g_noiCh);
}

#ifdef HAVE_REAL_MUSIC
static void start_real_music(void) {
  if (g_musicPlaying || !g_audioReady || g_muted) return;
  if (CI_MUSIC_BYTES == 0) return;
  u8 vol = pct_to_hw(g_musicPct);
  if (vol == 0) return;
  /* La musica continua sin reiniciarse entre niveles ni al sonar efectos */
  g_bgmCh = soundPlaySample(CI_MUSIC_PCM, SoundFormat_16Bit, CI_MUSIC_BYTES,
                            (u16)CI_MUSIC_RATE, vol, 64, true, 0);
  g_musicPlaying = (g_bgmCh >= 0) ? 1 : 0;
}
#endif

void audio_nds_set_volumes(uint8_t masterPct, uint8_t musicPct, uint8_t specialPct,
                           uint8_t sfxPct, uint8_t uiPct) {
  g_masterPct  = masterPct > 100 ? 100 : masterPct;
  g_musicPct   = musicPct > 100 ? 100 : musicPct;
  g_specialPct = specialPct > 100 ? 100 : specialPct;
  g_sfxPct     = sfxPct > 100 ? 100 : sfxPct;
  g_uiPct      = uiPct > 100 ? 100 : uiPct;

  if (g_audioReady && g_musicPlaying && g_bgmCh >= 0) {
    soundSetVolume(g_bgmCh, pct_to_hw(g_musicPct));
  }
}

void audio_nds_init(void) {
  soundEnable();
  g_audioReady   = 1;
  g_muted        = 0;
  g_bgmCh = g_melCh = g_basCh = g_sfxCh = g_noiCh = -1;
  g_musicPlaying = 0;
  g_sfxId   = -1;
  g_sfxTick = 0;
  g_noiTick = 0;
  g_masterPct  = CI_AUDIO_MASTER_DEFAULT;
  g_musicPct   = CI_AUDIO_MUSIC_DEFAULT;
  g_specialPct = CI_AUDIO_SPECIAL_DEFAULT;
  g_sfxPct     = CI_AUDIO_SFX_DEFAULT;
  g_uiPct      = CI_AUDIO_UI_DEFAULT;
#ifndef HAVE_REAL_MUSIC
  g_musicTick = 0;
  g_musicStep = 0;
#endif
}

void audio_nds_set_muted(int muted) {
  g_muted = muted ? 1 : 0;
  if (g_muted && g_audioReady) {
    stop_all();
    g_sfxId = -1;
    g_sfxTick = 0;
    g_noiTick = 0;
  }
}

void audio_nds_sfx(int sfxId) {
  if (!g_audioReady || g_muted) return;

  u8 vNormal  = pct_to_hw(g_sfxPct);      /* 35% -> ~44/127 */
  u8 vSpecial = pct_to_hw(g_specialPct);  /* 10% -> ~13/127 */
  u8 vUi      = pct_to_hw(g_uiPct);       /* 25% -> ~32/127 */

  /* Nunca interrumpe ni baja la musica MP3 */
  kill_ch(&g_sfxCh);
  g_sfxId = sfxId;
  g_sfxTick = 0;

  switch (sfxId) {
    case SFX_JUMP:
      g_sfxCh = soundPlayPSG(DutyCycle_50, 320, vNormal, 64);
      break;
    case SFX_CHERRY:
      g_sfxCh = soundPlayPSG(DutyCycle_25, 880, vNormal, 64);
      break;
    case SFX_SACK:
      kill_ch(&g_noiCh);
      g_noiCh = soundPlayNoise(2400, (u8)((vNormal * 7) / 10), 64);
      g_noiTick = 8;
      g_sfxCh = soundPlayPSG(DutyCycle_50, 185, vNormal, 64);
      break;
    case SFX_STOMP:
      kill_ch(&g_noiCh);
      g_noiCh = soundPlayNoise(1600, (u8)((vNormal * 6) / 10), 64);
      g_noiTick = 5;
      g_sfxCh = soundPlayPSG(DutyCycle_50, 260, vNormal, 64);
      break;
    case SFX_POWERUP:
      /* Sonido especial secundario (10%): audible pero nunca tapa la musica */
      g_sfxCh = soundPlayPSG(DutyCycle_50, 440, vSpecial, 64);
      break;
    case SFX_HURT:
      kill_ch(&g_noiCh);
      g_noiCh = soundPlayNoise(900, (u8)((vNormal * 65) / 100), 64);
      g_noiTick = 10;
      g_sfxCh = soundPlayPSG(DutyCycle_12, 235, vNormal, 64);
      break;
    case SFX_CHECKPOINT:
      g_sfxCh = soundPlayPSG(DutyCycle_50, 587, vSpecial, 64);
      break;
    case SFX_GOAL:
      g_sfxCh = soundPlayPSG(DutyCycle_50, 523, vSpecial, 64);
      break;
    case SFX_UI:
      g_sfxCh = soundPlayPSG(DutyCycle_25, 660, vUi, 64);
      break;
    case SFX_GAMEOVER:
      g_sfxCh = soundPlayPSG(DutyCycle_50, 330, vSpecial, 64);
      break;
    default:
      g_sfxId = -1;
      break;
  }
}

static void step_sfx(void) {
  if (g_noiTick > 0) {
    g_noiTick--;
    if (g_noiTick == 0) kill_ch(&g_noiCh);
  }
  if (g_sfxId < 0) return;
  g_sfxTick++;

  switch (g_sfxId) {
    case SFX_JUMP:
      if (g_sfxTick < 10 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 320 + g_sfxTick * 38);
      else { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_CHERRY:
      if (g_sfxTick == 4 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 1175);
      else if (g_sfxTick >= 9) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_SACK:
      if (g_sfxTick < 8 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 185 - g_sfxTick * 12);
      else { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_STOMP:
      if (g_sfxTick < 7 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 260 - g_sfxTick * 22);
      else { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_POWERUP:
      if (g_sfxTick == 4 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 554);
      else if (g_sfxTick == 8 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 659);
      else if (g_sfxTick == 12 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 880);
      else if (g_sfxTick >= 18) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_HURT:
      if (g_sfxTick < 14 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 235 - g_sfxTick * 8);
      else { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_CHECKPOINT:
      if (g_sfxTick == 5 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 880);
      else if (g_sfxTick >= 12) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_GOAL:
      if (g_sfxTick == 6 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 659);
      else if (g_sfxTick == 12 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 784);
      else if (g_sfxTick == 18 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 1047);
      else if (g_sfxTick >= 28) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_UI:
      if (g_sfxTick == 3 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 880);
      else if (g_sfxTick >= 6) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_GAMEOVER:
      if (g_sfxTick == 10 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 294);
      else if (g_sfxTick == 20 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 262);
      else if (g_sfxTick == 30 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 196);
      else if (g_sfxTick >= 46) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    default:
      kill_ch(&g_sfxCh);
      g_sfxId = -1;
      break;
  }
}

void audio_nds_update(int paused, uint32_t frames) {
  if (!g_audioReady || g_muted) return;
  if (frames == 0) frames = 1;
  if (frames > 4) frames = 4;

  for (uint32_t f = 0; f < frames; f++) {
    step_sfx();
  }

  if (paused) {
    stop_music();
    return;
  }

#ifdef HAVE_REAL_MUSIC
  start_real_music();
#else
  g_musicTick += frames;
  if (g_musicTick >= 11) {
    g_musicTick -= 11;
    uint16_t mf = MEL_NOTES[g_musicStep];
    uint16_t bf = BAS_NOTES[g_musicStep];
    u8 vMus = pct_to_hw(g_musicPct);
    kill_ch(&g_melCh);
    if (mf > 0) g_melCh = soundPlayPSG(DutyCycle_25, mf, (u8)((vMus * 55) / 100), 58);
    kill_ch(&g_basCh);
    if (bf > 0) g_basCh = soundPlayPSG(DutyCycle_50, bf, (u8)((vMus * 38) / 100), 70);
    g_musicStep = (uint8_t)((g_musicStep + 1) & 31);
  }
#endif
}
