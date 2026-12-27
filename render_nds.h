#ifndef RENDER_NDS_H
#define RENDER_NDS_H

#include "game.h"

void render_nds_init(void);
void render_nds_top(const GameState *gs);
void render_nds_bottom(const GameState *gs, int force);
int  render_nds_handle_ui_touch(GameState *gs, int tx, int ty);
void render_nds_touch_controls(int tx, int ty, uint8_t *outLeft, uint8_t *outRight, uint8_t *outJump);

#endif
