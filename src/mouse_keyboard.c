/**
 * Keyboard and mouse play. See mouse_keyboard.h.
 *
 * KEYS (Mods menu, Gameplay, MOUSE AND KEYBOARD; on by default):
 *   W A S D move at full tilt; Shift held walks (half tilt). The mouse looks.
 *   Left mouse = RT (right punch, fire, Pulse when held). Right mouse or R =
 *   LT (left punch, reload). Both buttons = LT+RT. Space = Black (jump). F =
 *   left stick click (block). C or Left Ctrl = right stick click (crouch).
 *   V = both stick clicks (Boost). Q = A (lock on). Z = B (centre camera).
 *   E = X (access, pick up). Mouse wheel = Y (switch weapon). 1 2 3 4 = D-pad
 *   up, right, down, left. G = White (grenade). Esc = Start (pause), but B
 *   in the Options lists and the Mods page (mk_escape_backs).
 *   In menus: arrows = D-pad, Enter or Space = A, Backspace = B.
 * Space is the one key whose meaning changes: Black while the player is in
 * control, A everywhere else (operator, 2026-12-05). The engine's keyboard
 * stand-in is turned off while this is on (xbox_InputSetKeyboardKeys), so no
 * key is read twice.
 *
 * THE MOUSE. Raw input (WM_INPUT) counts reach the window thread; the pad read
 * turns the counts since the last read into right-stick values. The game does
 * not turn smoothly with the stick: it reads the stick in steps of 4096 and
 * turns by a fixed amount per step and frame. Measured 2026-12-04/05 in
 * scripted runs (HeroLab 5b89bce3), degrees a frame at 30 frames a second:
 *   turn right  1.12  3.04  4.97  6.89  8.55     look up    1.93  5.06  7.23 10.93
 *   turn left   0.97  2.64  4.29  5.97  7.41     look down  1.36  2.18  4.69  7.16 10.60
 * and nothing below those (see the tables below). So each read sends the step
 * nearest what the mouse asks for and carries the rest to the next read. Small
 * moves come out as single steps on some frames. The most it can turn is about
 * 250 degrees a second, and look up or down about 320; a faster move finishes
 * over the next few frames (at most four steps are kept).
 *
 * TAKING THE MOUSE. A left click in the game window while the player is in
 * control takes the mouse; that click does not fire. The cursor is hidden and
 * kept in the window while the player is in control, and given back in menus,
 * movies and loads, or when the window loses focus. Coming back to play takes
 * it again by itself, unless the window lost focus: then it needs a click.
 *
 * TESTS. XBOXRECOMP_MK_SCRIPT="SECONDS=TOKENS;..." stands in for the keyboard
 * and mouse, as XBOXRECOMP_PAD_SCRIPT does for the pad. TOKENS is '+'-joined,
 * held until the next event: key names (W A S D Q E R F G C V Z SHIFT SPACE ESC
 * ENTER BACKSPACE LCTRL 1 2 3 4 UP DOWN LEFT RIGHT), LMB, RMB, MX<n> and MY<n>
 * (mouse counts per pad read), WHEELUP and WHEELDOWN (one notch when the event
 * starts). The mouse counts as taken while a script runs. XBOXRECOMP_MK_TRACE=1
 * logs every read the mouse moves.
 */
#include "mouse_keyboard.h"
#include "d3d8_mods.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#define WM_MK_CAPTURE (WM_APP + 0x4B1)   /* wParam 1 takes the mouse, 0 gives it back */

/* Written on the window thread, read on the game's. */
static volatile LONG g_dx, g_dy;          /* raw counts since the last pad read */
static volatile LONG g_wheel;             /* wheel units (120 a notch), + away from you */
static volatile LONG g_buttons;           /* bit 0 left, 1 right, 2 middle */
static volatile LONG g_armed;             /* a click in play took the mouse */
static volatile LONG g_swallow_left;      /* the click that took it: not a shot */
static volatile LONG g_gameplay;          /* the last pad read's gameplay flag */
static volatile LONG g_enabled = -1;
static HWND g_hwnd;                        /* the window raw input goes to */
static int g_cursor_hidden;                /* window thread only */
static volatile LONG g_captured;           /* the window thread's view of it */

/* ── Window thread ─────────────────────────────────────────────────── */

static void register_raw_input(HWND hwnd)
{
    RAWINPUTDEVICE rid;
    rid.usUsagePage = 0x01;    /* generic desktop */
    rid.usUsage = 0x02;        /* mouse */
    rid.dwFlags = 0;
    rid.hwndTarget = hwnd;
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid)))
        fprintf(stderr, "[MK] raw mouse input on window %p\n", (void *)hwnd);
    else
        fprintf(stderr, "[MK] raw mouse input failed (%lu); the mouse won't look\n", GetLastError());
}

static void apply_capture(HWND hwnd, int take)
{
    if (take) {
        RECT r;
        GetClientRect(hwnd, &r);
        MapWindowPoints(hwnd, NULL, (POINT *)&r, 2);
        ClipCursor(&r);
        if (!g_captured)
            SetCursorPos((r.left + r.right) / 2, (r.top + r.bottom) / 2);
        if (!g_cursor_hidden) {
            ShowCursor(FALSE);
            g_cursor_hidden = 1;
        }
        SetCursor(NULL);
    } else {
        ClipCursor(NULL);
        if (g_cursor_hidden) {
            ShowCursor(TRUE);
            g_cursor_hidden = 0;
        }
    }
    InterlockedExchange(&g_captured, take);
}

int mk_window_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT *result)
{
    /* Not while the standalone window is still being created. */
    if (!g_hwnd && msg != WM_GETMINMAXINFO && msg != WM_NCCREATE && msg != WM_NCCALCSIZE && msg != WM_CREATE) {
        g_hwnd = hwnd;
        register_raw_input(hwnd);
    }
    switch (msg) {
    case WM_INPUT: {
        RAWINPUT ri;
        UINT size = sizeof(ri);
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1
                && ri.header.dwType == RIM_TYPEMOUSE) {
            const RAWMOUSE *m = &ri.data.mouse;
            USHORT f = m->usButtonFlags;
            if (!(m->usFlags & MOUSE_MOVE_ABSOLUTE)) {
                InterlockedExchangeAdd(&g_dx, m->lLastX);
                InterlockedExchangeAdd(&g_dy, m->lLastY);
            }
            if (f & RI_MOUSE_LEFT_BUTTON_DOWN)   InterlockedOr(&g_buttons, 1);
            if (f & RI_MOUSE_LEFT_BUTTON_UP)     InterlockedAnd(&g_buttons, ~1);
            if (f & RI_MOUSE_RIGHT_BUTTON_DOWN)  InterlockedOr(&g_buttons, 2);
            if (f & RI_MOUSE_RIGHT_BUTTON_UP)    InterlockedAnd(&g_buttons, ~2);
            if (f & RI_MOUSE_MIDDLE_BUTTON_DOWN) InterlockedOr(&g_buttons, 4);
            if (f & RI_MOUSE_MIDDLE_BUTTON_UP)   InterlockedAnd(&g_buttons, ~4);
            if (f & RI_MOUSE_WHEEL)
                InterlockedExchangeAdd(&g_wheel, (SHORT)m->usButtonData);
        }
        return 0;   /* DefWindowProc still runs, as WM_INPUT asks */
    }
    case WM_LBUTTONDOWN:
        if (g_enabled > 0 && g_gameplay && !g_armed) {
            InterlockedExchange(&g_swallow_left, 1);
            InterlockedExchange(&g_armed, 1);
            fprintf(stderr, "[MK] a click took the mouse\n");
        }
        return 0;
    case WM_KILLFOCUS:
        InterlockedExchange(&g_armed, 0);
        return 0;
    case WM_SETCURSOR:
        if (g_captured && LOWORD(lp) == HTCLIENT) {
            SetCursor(NULL);
            *result = TRUE;
            return 1;
        }
        return 0;
    case WM_MK_CAPTURE:
        apply_capture(hwnd, (int)wp);
        *result = 0;
        return 1;
    }
    return 0;
}

/* ── Test script ───────────────────────────────────────────────────── */

static const struct { const char *name; int vk; } k_keys[] = {
    { "W", 'W' }, { "A", 'A' }, { "S", 'S' }, { "D", 'D' }, { "Q", 'Q' }, { "E", 'E' },
    { "R", 'R' }, { "F", 'F' }, { "G", 'G' }, { "C", 'C' }, { "V", 'V' }, { "Z", 'Z' },
    { "SHIFT", VK_SHIFT }, { "SPACE", VK_SPACE }, { "ESC", VK_ESCAPE }, { "ENTER", VK_RETURN },
    { "BACKSPACE", VK_BACK }, { "LCTRL", VK_LCONTROL }, { "1", '1' }, { "2", '2' },
    { "3", '3' }, { "4", '4' }, { "UP", VK_UP }, { "DOWN", VK_DOWN }, { "LEFT", VK_LEFT },
    { "RIGHT", VK_RIGHT },
};
#define MK_KEY_COUNT ((int)(sizeof(k_keys) / sizeof(k_keys[0])))
#define MK_SCRIPT_MAX 160

typedef struct {
    double t;
    unsigned long keys;     /* bit i: k_keys[i] held */
    int buttons;            /* bit 0 left, 1 right */
    int mx, my, wheel;
} MkEvent;

static MkEvent g_script[MK_SCRIPT_MAX];
static int g_script_count, g_script_applied = -1;
static LARGE_INTEGER g_script_t0, g_qpf;

static int parse_token(const char *p, size_t n, MkEvent *e)
{
    char tok[24];
    int i;
    if (n == 0 || n >= sizeof(tok))
        return 0;
    for (i = 0; i < (int)n; i++)
        tok[i] = (char)toupper((unsigned char)p[i]);
    tok[n] = 0;
    if (!strcmp(tok, "LMB")) { e->buttons |= 1; return 1; }
    if (!strcmp(tok, "RMB")) { e->buttons |= 2; return 1; }
    if (!strcmp(tok, "WHEELUP")) { e->wheel += 1; return 1; }
    if (!strcmp(tok, "WHEELDOWN")) { e->wheel -= 1; return 1; }
    if ((tok[0] == 'M') && (tok[1] == 'X' || tok[1] == 'Y') && tok[2]) {
        char *end;
        long v = strtol(tok + 2, &end, 10);
        if (*end)
            return 0;
        if (tok[1] == 'X') e->mx = (int)v; else e->my = (int)v;
        return 1;
    }
    for (i = 0; i < MK_KEY_COUNT; i++)
        if (!strcmp(tok, k_keys[i].name)) {
            e->keys |= 1ul << i;
            return 1;
        }
    return 0;
}

static void script_setup(void)
{
    static int done;
    const char *s, *p;
    if (done)
        return;
    done = 1;
    s = getenv("XBOXRECOMP_MK_SCRIPT");
    if (!s || !*s)
        return;
    QueryPerformanceFrequency(&g_qpf);
    QueryPerformanceCounter(&g_script_t0);
    for (p = s; *p && g_script_count < MK_SCRIPT_MAX; ) {
        const char *end = p, *eq;
        MkEvent e;
        while (*end && *end != ';')
            end++;
        eq = memchr(p, '=', (size_t)(end - p));
        memset(&e, 0, sizeof(e));
        if (!eq) {
            fprintf(stderr, "[MK] XBOXRECOMP_MK_SCRIPT does not parse; ignoring it\n");
            g_script_count = 0;
            return;
        }
        e.t = atof(p);
        {
            const char *q = eq + 1;
            while (q < end) {
                const char *plus = q;
                while (plus < end && *plus != '+')
                    plus++;
                if (plus > q && !parse_token(q, (size_t)(plus - q), &e)) {
                    fprintf(stderr, "[MK] XBOXRECOMP_MK_SCRIPT: unknown token near '%.*s'; ignoring the script\n",
                            (int)(plus - q), q);
                    g_script_count = 0;
                    return;
                }
                q = plus + 1;
            }
        }
        g_script[g_script_count++] = e;
        p = *end ? end + 1 : end;
    }
    fprintf(stderr, "[MK] test script: %d event(s)\n", g_script_count);
}

static const MkEvent *script_now(int *index)
{
    LARGE_INTEGER now;
    double t;
    int i;
    QueryPerformanceCounter(&now);
    t = (double)(now.QuadPart - g_script_t0.QuadPart) / (double)g_qpf.QuadPart;
    for (i = g_script_count - 1; i >= 0; i--)
        if (g_script[i].t <= t) {
            *index = i;
            return &g_script[i];
        }
    *index = -1;
    return NULL;
}

/* ── Game thread: the pad read ─────────────────────────────────────── */

typedef struct { short value; float step; } MkLevel;
typedef struct { const MkLevel *pos, *neg; int npos, nneg; float first_pos, first_neg; } MkAxis;

/* Stick values in the middle of each 4096-wide band, so none sits on an edge,
 * and the degrees a frame each turns. Turning: the yaw of the character's
 * forward vector. Looking up and down: the pitch of the bullets fired before
 * and after each hold (bullets fly along the view). The lowest band up does
 * not move the view at all, and the view stops at about 63 degrees up or down. */
static const MkLevel k_yaw_right[] = {
    { 14336, 1.12f }, { 18432, 3.04f }, { 22528, 4.97f }, { 26624, 6.89f }, { 32767, 8.55f },
};
static const MkLevel k_yaw_left[] = {
    { -10240, 0.97f }, { -14336, 2.64f }, { -18432, 4.29f }, { -22528, 5.97f }, { -26624, 7.41f },
};
static const MkLevel k_pitch_up[] = {
    { 18432, 1.93f }, { 22528, 5.06f }, { 26624, 7.23f }, { 30720, 10.93f },
};
static const MkLevel k_pitch_down[] = {
    { -10240, 1.36f }, { -14336, 2.18f }, { -18432, 4.69f }, { -22528, 7.16f }, { -26624, 10.60f },
};
static const MkAxis k_yaw = { k_yaw_right, k_yaw_left, sizeof(k_yaw_right) / sizeof(k_yaw_right[0]),
                              sizeof(k_yaw_left) / sizeof(k_yaw_left[0]), 0.70f, 0.78f };
static const MkAxis k_pitch = { k_pitch_up, k_pitch_down, sizeof(k_pitch_up) / sizeof(k_pitch_up[0]),
                                sizeof(k_pitch_down) / sizeof(k_pitch_down[0]), 1.20f, 0.95f };

/* A frame on its own, after the stick was centred or on the other side, does
 * not move the view by a full step. Turning moves 0.70 of a step right and 0.78
 * left that frame; looking moves on past it, 1.2 of a step up and 0.95 down
 * (fitted to slow sweeps checked with bullets). Slow mouse moves are all such
 * single frames, so the sums have to know. */

/* Degrees asked for this read (plus what is left from earlier) -> the stick
 * value whose turn comes nearest. What can't be sent is carried, up to
 * MK_BACKLOG full steps: a move faster than the game turns finishes over the
 * next few frames (about 130 ms at most) instead of being lost, which made the
 * first test build feel slow at any sensitivity. Moving the other way drops a
 * backlog (more than a full step), so the view never keeps going against the
 * hand; a smaller remainder is the rounding of slow moves and stays. */
#define MK_BACKLOG 4.0f
static short diffuse(float *carry, float want, short *prev, const MkAxis *axis)
{
    float e, best, sent = 0.0f;
    if (want != 0.0f && *carry != 0.0f && (want > 0.0f) != (*carry > 0.0f) &&
        fabsf(*carry) > (*carry > 0.0f ? axis->pos[axis->npos - 1].step : axis->neg[axis->nneg - 1].step))
        *carry = 0.0f;
    e = *carry + want;
    best = fabsf(e);
    int right = e > 0.0f;
    const MkLevel *t = right ? axis->pos : axis->neg;
    int n = right ? axis->npos : axis->nneg;
    float first = (*prev == 0 || (*prev > 0) != right) ? (right ? axis->first_pos : axis->first_neg) : 1.0f;
    float most_pos = axis->pos[axis->npos - 1].step, most_neg = axis->neg[axis->nneg - 1].step;
    short v = 0;
    int i;
    for (i = 0; i < n; i++) {
        float step = (right ? t[i].step : -t[i].step) * first;
        float d = fabsf(e - step);
        if (d < best) {
            best = d;
            sent = step;
            v = t[i].value;
        }
    }
    e -= sent;
    if (e > MK_BACKLOG * most_pos) e = MK_BACKLOG * most_pos;
    if (e < -MK_BACKLOG * most_neg) e = -MK_BACKLOG * most_neg;
    *carry = e;
    *prev = v;
    return v;
}

static int window_focused(void)
{
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (!fg)
        return 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

static int key(int vk)
{
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static void press_analog(XBOX_INPUT_STATE *s, int button)
{
    s->Gamepad.bAnalogButtons[button] = 255;
}

/* Esc is Start (pause, skip) except in the menus that call mk_escape_backs(),
 * where Start chooses and Esc should go back (operator, 2026-12-05: the title
 * screen's Options left only with Backspace). Each press keeps the meaning it
 * had when it went down, so holding Esc while a list closes can't turn into a
 * Start press on the menu underneath. */
#define MK_ESCAPE_BACK_GRACE_MS 300
static volatile DWORD g_escape_backs_ms;
static int g_escape_latch = -1;     /* while Esc is down: 1 B, 0 Start */

void mk_escape_backs(void)
{
    g_escape_backs_ms = GetTickCount();
}

static int escape_backs_now(void)
{
    if (g_escape_latch < 0)
        g_escape_latch = GetTickCount() - g_escape_backs_ms < MK_ESCAPE_BACK_GRACE_MS;
    return g_escape_latch;
}

int mk_apply(XBOX_INPUT_STATE *state, int gameplay)
{
    static int trace = -1, captured, y_held, reads;
    static float carry_x, carry_y;
    static short prev_x, prev_y;
    XBOX_INPUT_STATE before = *state;
    const MkEvent *ev = NULL;
    int enabled, focused, take, held[MK_KEY_COUNT], buttons, wheel_notches = 0, i, script_index = -1;
    LONG dx, dy;
    float per_count;

    if (trace < 0) {
        const char *e = getenv("XBOXRECOMP_MK_TRACE");
        trace = e && *e == '1';
    }
    script_setup();
    enabled = d3d8_mods_get(D3D8_MOD_MOUSE_KEYBOARD) != 0;
    if (enabled != g_enabled) {
        InterlockedExchange(&g_enabled, enabled);
        xbox_InputSetKeyboardKeys(!enabled);
        fprintf(stderr, "[MK] mouse and keyboard %s\n", enabled ? "on" : "off");
    }
    InterlockedExchange(&g_gameplay, gameplay);

    if (g_script_count > 0) {
        ev = script_now(&script_index);
        focused = 1;
    } else {
        focused = window_focused();
        if (!focused)
            InterlockedExchange(&g_armed, 0);
    }
    take = enabled && (g_script_count > 0 || (g_armed && focused && gameplay));

    /* Take or give back the mouse on the window thread; re-clip now and then in
     * case the window moved. */
    if (g_hwnd && g_script_count == 0 && (take != captured || (take && ++reads % 30 == 0)))
        PostMessageW(g_hwnd, WM_MK_CAPTURE, (WPARAM)take, 0);
    if (take != captured)
        fprintf(stderr, "[MK] mouse %s\n", take ? "taken" : "given back");
    captured = take;

    dx = InterlockedExchange(&g_dx, 0);
    dy = InterlockedExchange(&g_dy, 0);
    buttons = (int)g_buttons;
    if (!(buttons & 1))
        InterlockedExchange(&g_swallow_left, 0);
    if (g_swallow_left)
        buttons &= ~1;
    {
        LONG w = g_wheel;
        if (w >= 120 || w <= -120) {
            wheel_notches = (int)(w / 120);
            InterlockedExchangeAdd(&g_wheel, -wheel_notches * 120);
        }
    }

    if (ev) {
        for (i = 0; i < MK_KEY_COUNT; i++)
            held[i] = (ev->keys >> i) & 1;
        buttons = ev->buttons;
        dx = ev->mx;
        dy = ev->my;
        wheel_notches = script_index != g_script_applied ? ev->wheel : 0;
        g_script_applied = script_index;
    } else {
        for (i = 0; i < MK_KEY_COUNT; i++)
            held[i] = focused && enabled && key(k_keys[i].vk);
    }
    if (!enabled)
        return 0;
    if (!take) {
        dx = dy = 0;
        buttons = 0;
        wheel_notches = 0;
        carry_x = carry_y = 0.0f;
        prev_x = prev_y = 0;
    }

    {
        /* Keys by name, so the table above stays the only list. */
        int w = 0, a = 0, s = 0, d = 0, walk = 0, esc = 0;
        for (i = 0; i < MK_KEY_COUNT; i++) {
            const char *n = k_keys[i].name;
            if (!held[i]) continue;
            if (!strcmp(n, "ESC")) esc = 1;
            if (!strcmp(n, "W")) w = 1;
            else if (!strcmp(n, "A")) a = 1;
            else if (!strcmp(n, "S")) s = 1;
            else if (!strcmp(n, "D")) d = 1;
            else if (!strcmp(n, "SHIFT")) walk = 1;
            else if (!strcmp(n, "Q")) press_analog(state, XBOX_BUTTON_A);
            else if (!strcmp(n, "Z")) press_analog(state, XBOX_BUTTON_B);
            else if (!strcmp(n, "E")) press_analog(state, XBOX_BUTTON_X);
            else if (!strcmp(n, "R")) press_analog(state, XBOX_BUTTON_LTRIGGER);
            else if (!strcmp(n, "SPACE")) press_analog(state, gameplay ? XBOX_BUTTON_BLACK : XBOX_BUTTON_A);
            else if (!strcmp(n, "G")) press_analog(state, XBOX_BUTTON_WHITE);
            else if (!strcmp(n, "F")) state->Gamepad.wButtons |= XBOX_GAMEPAD_LEFT_THUMB;
            else if (!strcmp(n, "C") || !strcmp(n, "LCTRL")) state->Gamepad.wButtons |= XBOX_GAMEPAD_RIGHT_THUMB;
            else if (!strcmp(n, "V")) state->Gamepad.wButtons |= XBOX_GAMEPAD_LEFT_THUMB | XBOX_GAMEPAD_RIGHT_THUMB;
            else if (!strcmp(n, "ESC")) {
                if (escape_backs_now())
                    press_analog(state, XBOX_BUTTON_B);
                else
                    state->Gamepad.wButtons |= XBOX_GAMEPAD_START;
            }
            else if (!strcmp(n, "ENTER")) {
                if (ev || !key(VK_MENU))   /* Alt+Enter is full screen, not A */
                    press_analog(state, XBOX_BUTTON_A);
            }
            else if (!strcmp(n, "BACKSPACE")) press_analog(state, XBOX_BUTTON_B);
            else if (!strcmp(n, "1") || !strcmp(n, "UP")) state->Gamepad.wButtons |= XBOX_GAMEPAD_DPAD_UP;
            else if (!strcmp(n, "2") || !strcmp(n, "RIGHT")) state->Gamepad.wButtons |= XBOX_GAMEPAD_DPAD_RIGHT;
            else if (!strcmp(n, "3") || !strcmp(n, "DOWN")) state->Gamepad.wButtons |= XBOX_GAMEPAD_DPAD_DOWN;
            else if (!strcmp(n, "4") || !strcmp(n, "LEFT")) state->Gamepad.wButtons |= XBOX_GAMEPAD_DPAD_LEFT;
        }
        if (!esc)
            g_escape_latch = -1;
        if (w || a || s || d) {
            short tilt = walk ? 16384 : 32767;
            state->Gamepad.sThumbLX = (short)((d - a) * tilt);
            state->Gamepad.sThumbLY = (short)((w - s) * tilt);
        }
    }

    if (buttons & 1) press_analog(state, XBOX_BUTTON_RTRIGGER);
    if (buttons & 2) press_analog(state, XBOX_BUTTON_LTRIGGER);

    /* The wheel taps Y once per notch: pressed for one read, let go for one. */
    {
        static int queued;
        queued += wheel_notches < 0 ? -wheel_notches : wheel_notches;
        if (queued > 4) queued = 4;
        if (y_held) {
            y_held = 0;
        } else if (queued > 0) {
            queued--;
            y_held = 1;
            press_analog(state, XBOX_BUTTON_Y);
        }
    }

    /* 0.11 degrees a count at 10: an 800-count-per-inch mouse turns 88 degrees
     * an inch. The first test build used 0.044 at 10, too slow even at 20. */
    per_count = 0.011f * (float)d3d8_mods_get(D3D8_MOD_MOUSE_SENSITIVITY);
    if (take) {
        float want_x = (float)dx * per_count;
        float want_y = (float)(d3d8_mods_get(D3D8_MOD_INVERT_MOUSE) ? dy : -dy) * per_count;
        short rx = diffuse(&carry_x, want_x, &prev_x, &k_yaw), ry = diffuse(&carry_y, want_y, &prev_y, &k_pitch);
        if (rx) state->Gamepad.sThumbRX = rx;
        if (ry) state->Gamepad.sThumbRY = ry;
        if (trace && (dx || dy || rx || ry))
            fprintf(stderr, "[MK] %lu mouse %ld %ld -> stick %d %d, carry %.2f %.2f\n",
                    (unsigned long)GetTickCount(), (long)dx, (long)dy, rx, ry, carry_x, carry_y);
    }
    return memcmp(&before, state, sizeof(before)) != 0;
}
