/**
 * Keyboard and mouse play (Mods menu, Gameplay, MOUSE AND KEYBOARD).
 *
 * Keys and mouse buttons become the pad inputs the game already reads, at the
 * pad read (sub_00205439 in recomp_manual.c), after the button layout, so a key
 * always means the same action whatever layout is chosen. The mouse turns the
 * view through the right stick. The scheme is on the Breakdown Controls page,
 * "Mouse & keyboard" tab, and in launcher-win/README.txt.
 */
#ifndef BREAKDOWN_MOUSE_KEYBOARD_H
#define BREAKDOWN_MOUSE_KEYBOARD_H

#include <windows.h>
#include "xinput_xbox.h"

#ifdef __cplusplus
extern "C" {
#endif

/* From the game window's procedure, before anything else sees the message.
 * Returns 1 when the message is handled and *result is the answer. */
int mk_window_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT *result);

/* From the pad read for port 0, after the button layout. `gameplay` is 1 while
 * the player is in control (the mouse is only taken then). Merges the keyboard
 * and mouse into `state`; returns 1 if it changed anything. */
int mk_apply(XBOX_INPUT_STATE *state, int gameplay);

/* From a menu whose Back is B and whose Start chooses (the Options lists on
 * the title screen and in the pause menu, and the Mods page over them), every
 * tick it is up: Esc means B there, not Start. */
void mk_escape_backs(void);

#ifdef __cplusplus
}
#endif

#endif /* BREAKDOWN_MOUSE_KEYBOARD_H */
