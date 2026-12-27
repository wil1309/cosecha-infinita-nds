#include "audio_nds.h"
#include <nds.h>

#ifdef HAVE_REAL_MUSIC
extern const signed short CI_MUSIC_PCM[];
extern const unsigned int CI_MUSIC_BYTES;
extern const unsigned int CI_MUSIC_RATE;
#endif

/* Canales hardware DS (evita agotar los 16 canales) */
static int g_audioReady = 0;
static int g_muted      = 0;
static int g_bgmCh      = -1;
static int g_melCh      = -1;
static int g_basCh      = -1;
static int g_sfxCh      = -1;
static int g_noiCh      = -1;
static int g_musicPlaying = 0;

#ifndef HAVE_REAL_MUSIC
/* Fallback chiptune cafetalero si no se incluyo music.mp3 */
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

/* Estado del efecto de sonido actual */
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
  g_bgmCh = soundPlaySample(CI_MUSIC_PCM, SoundFormat_16Bit, CI_MUSIC_BYTES,
                            (u16)CI_MUSIC_RATE, 76, 64, true, 0);
  g_musicPlaying = (g_bgmCh >= 0) ? 1 : 0;
}
#endif

void audio_nds_init(void) {
  soundEnable();
  g_audioReady   = 1;
  g_muted        = 0;
  g_bgmCh = g_melCh = g_basCh = g_sfxCh = g_noiCh = -1;
  g_musicPlaying = 0;
  g_sfxId   = -1;
  g_sfxTick = 0;
  g_noiTick = 0;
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
  kill_ch(&g_sfxCh);
  g_sfxId = sfxId;
  g_sfxTick = 0;

  switch (sfxId) {
    case SFX_JUMP:
      g_sfxCh = soundPlayPSG(DutyCycle_50, 320, 72, 64);
      break;
    case SFX_CHERRY:
      g_sfxCh = soundPlayPSG(DutyCycle_25, 880, 68, 64);
      break;
    case SFX_SACK:
      kill_ch(&g_noiCh);
      g_noiCh = soundPlayNoise(2600, 76, 64);
      g_noiTick = 9;
      g_sfxCh = soundPlayPSG(DutyCycle_50, 180, 64, 64);
      break;
    case SFX_STOMP:
      kill_ch(&g_noiCh);
      g_noiCh = soundPlayNoise(1600, 62, 64);
      g_noiTick = 5;
      g_sfxCh = soundPlayPSG(DutyCycle_50, 260, 78, 64);
      break;
    case SFX_POWERUP:
      g_sfxCh = soundPlayPSG(DutyCycle_50, 440, 78, 64);
      break;
    case SFX_HURT:
      kill_ch(&g_noiCh);
      g_noiCh = soundPlayNoise(900, 72, 64);
      g_noiTick = 12;
      g_sfxCh = soundPlayPSG(DutyCycle_12, 240, 82, 64);
      break;
    case SFX_CHECKPOINT:
      g_sfxCh = soundPlayPSG(DutyCycle_50, 587, 74, 64);
      break;
    case SFX_GOAL:
      g_sfxCh = soundPlayPSG(DutyCycle_50, 523, 84, 64);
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
      else if (g_sfxTick >= 10) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_SACK:
      if (g_sfxTick < 8 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 180 - g_sfxTick * 12);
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
      else if (g_sfxTick >= 20) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_HURT:
      if (g_sfxTick < 16 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 240 - g_sfxTick * 9);
      else { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_CHECKPOINT:
      if (g_sfxTick == 5 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 880);
      else if (g_sfxTick >= 14) { kill_ch(&g_sfxCh); g_sfxId = -1; }
      break;
    case SFX_GOAL:
      if (g_sfxTick == 6 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 659);
      else if (g_sfxTick == 12 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 784);
      else if (g_sfxTick == 18 && g_sfxCh >= 0) soundSetFreq(g_sfxCh, 1047);
      else if (g_sfxTick >= 32) { kill_ch(&g_sfxCh); g_sfxId = -1; }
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
  /* Musica real en bucle por hardware ARM7 (0% CPU!) */
  start_real_music();
#else
  g_musicTick += frames;
  if (g_musicTick >= 11) {
    g_musicTick -= 11;
    uint16_t mf = MEL_NOTES[g_musicStep];
    uint16_t bf = BAS_NOTES[g_musicStep];
    kill_ch(&g_melCh);
    if (mf > 0) g_melCh = soundPlayPSG(DutyCycle_25, mf, 34, 58);
    kill_ch(&g_basCh);
    if (bf > 0) g_basCh = soundPlayPSG(DutyCycle_50, bf, 24, 70);
    g_musicStep = (uint8_t)((g_musicStep + 1) & 31);
  }
#endif
}
