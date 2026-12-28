/**
 * Cosecha Infinita — Hacienda Biscucuy (Nintendo DS / R4 Flashcart Edition)
 * Controles:
 *   - Cruceta (o tactil < >): Mover izquierda / derecha
 *   - A / B / Arriba / SALTAR: Saltar (altura variable)
 *   - X: Reiniciar nivel
 *   - L / R: Cambiar entre mundos desbloqueados
 *   - START: Pausa
 *   - Pantalla tactil: M1..M10, Reinicio, Audio y controles de apoyo
 */
#include <nds.h>
#include <fat.h>
#include <stdlib.h>

#include "audio_nds.h"
#include "game.h"
#include "render_nds.h"

static volatile u32 g_vblanks = 0;
static void on_vblank(void) {
  g_vblanks++;
}

int main(void) {
  defaultExceptionHandler();

  irqSet(IRQ_VBLANK, on_vblank);
  irqEnable(IRQ_VBLANK);

  render_nds_init();

  int fatOk = fatInitDefault();
  save_nds_set_enabled(fatOk);

  srand(0xC0FEEE11u);

  static GameState gs;
  game_init(&gs);
  gs.devMode = 0;

  audio_nds_init();
  audio_nds_set_muted(gs.save.muted);

  render_nds_bottom(&gs, 1);

  uint8_t prevTouchJump = 0;
  u32 prevVb = g_vblanks;

  while (1) {
    if (g_vblanks == prevVb) {
      swiWaitForVBlank();
    }
    u32 nowVb = g_vblanks;
    u32 elapsed = nowVb - prevVb;
    prevVb = nowVb;
    if (elapsed == 0) elapsed = 1;
    if (elapsed > 3) elapsed = 3;

    scanKeys();
    u32 kHeld = keysHeld();
    u32 kDown = keysDown();
    u32 kUp   = keysUp();

    if (gs.gameOver) {
      if (gs.gameOverReady && !gs.gameOverMenu && (kDown & (KEY_A | KEY_B | KEY_START))) {
        audio_nds_sfx(SFX_UI);
        game_retry_from_gameover(&gs);
      }
    } else {
      if (kDown & KEY_START) gs.paused = !gs.paused;
      if (kDown & KEY_X) { audio_nds_sfx(SFX_UI); game_load_level(&gs, gs.levelIndex, 0, 0); }
      if (kDown & KEY_R) {
        int nextW = (gs.lvl->world) % 10;
        if (game_can_access_world(&gs, nextW)) { audio_nds_sfx(SFX_UI); game_load_level(&gs, nextW * 4, 0, 0); }
      }
      if (kDown & KEY_L) {
        int prevW = (gs.lvl->world + 8) % 10;
        if (game_can_access_world(&gs, prevW)) { audio_nds_sfx(SFX_UI); game_load_level(&gs, prevW * 4, 0, 0); }
      }
    }

    uint8_t tLeft = 0, tRight = 0, tJump = 0;
    if (kHeld & KEY_TOUCH) {
      touchPosition touch;
      touchRead(&touch);
      if (kDown & KEY_TOUCH) {
        render_nds_handle_ui_touch(&gs, touch.px, touch.py);
      }
      render_nds_touch_controls(touch.px, touch.py, &tLeft, &tRight, &tJump);
    }

    GameInput in;
    in.left  = ((kHeld & KEY_LEFT)  || tLeft)  ? 1 : 0;
    in.right = ((kHeld & KEY_RIGHT) || tRight) ? 1 : 0;
    in.jumpHeld       = ((kHeld & (KEY_A | KEY_B | KEY_UP)) || tJump) ? 1 : 0;
    in.jumpPressed    = ((kDown & (KEY_A | KEY_B | KEY_UP)) || (tJump && !prevTouchJump)) ? 1 : 0;
    in.jumpReleased   = ((kUp   & (KEY_A | KEY_B | KEY_UP)) || (!tJump && prevTouchJump)) ? 1 : 0;
    in.restartPressed = (kDown & KEY_X) ? 1 : 0;
    prevTouchJump = tJump;

    /* Sub-pasos fijos 1/60s segun VBlanks reales: nunca se mueve en camara lenta */
    for (u32 s = 0; s < elapsed; s++) {
      game_update(&gs, &in, 1.0f / 60.0f);
      in.jumpPressed = 0;
      in.jumpReleased = 0;
      in.restartPressed = 0;
    }

    audio_nds_update(gs.paused, elapsed);

    render_nds_top(&gs);
    render_nds_bottom(&gs, 0);
  }

  return 0;
}
