/**
 * Cosecha Infinita — Hacienda Biscucuy (Nintendo DS / R4 Flashcart Edition)
 * Controles:
 *   - Cruceta (o tactil < >): Mover izquierda / derecha
 *   - A / B / Arriba / SALTAR: Saltar (altura variable)
 *   - X: Reiniciar nivel
 *   - L / R: Cambiar mundo (en modo TEST o desbloqueados)
 *   - SELECT: Activar / desactivar modo TEST
 *   - START: Pausa
 *   - Pantalla tactil: M1..M10, TEST, Reinicio, Audio y controles de apoyo
 */
#include <nds.h>
#include <fat.h>
#include <stdlib.h>

#include "game.h"
#include "render_nds.h"

int main(void) {
  defaultExceptionHandler();

  int fatOk = fatInitDefault();
  save_nds_set_enabled(fatOk);

  render_nds_init();

  srand(0xC0FEEE11u);

  static GameState gs;
  game_init(&gs);
  render_nds_bottom(&gs, 1);

  uint8_t prevTouchJump = 0;

  while (pmMainLoop()) {
    scanKeys();
    u32 kHeld = keysHeld();
    u32 kDown = keysDown();
    u32 kUp   = keysUp();

    if (kDown & KEY_START) gs.paused = !gs.paused;
    if (kDown & KEY_SELECT) gs.devMode = !gs.devMode;
    if (kDown & KEY_X) game_load_level(&gs, gs.levelIndex, 0, 0);
    if (kDown & KEY_R) {
      int nextW = (gs.lvl->world) % 10;
      if (game_can_access_world(&gs, nextW)) game_load_level(&gs, nextW * 4, 0, 0);
    }
    if (kDown & KEY_L) {
      int prevW = (gs.lvl->world + 8) % 10;
      if (game_can_access_world(&gs, prevW)) game_load_level(&gs, prevW * 4, 0, 0);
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
    in.jumpHeld     = ((kHeld & (KEY_A | KEY_B | KEY_UP)) || tJump) ? 1 : 0;
    in.jumpPressed  = ((kDown & (KEY_A | KEY_B | KEY_UP)) || (tJump && !prevTouchJump)) ? 1 : 0;
    in.jumpReleased = ((kUp   & (KEY_A | KEY_B | KEY_UP)) || (!tJump && prevTouchJump)) ? 1 : 0;
    in.restartPressed = (kDown & KEY_X) ? 1 : 0;
    prevTouchJump = tJump;

    game_update(&gs, &in, 1.0f / 60.0f);

    render_nds_top(&gs);
    render_nds_bottom(&gs, 0);

    swiWaitForVBlank();
  }

  return 0;
}
