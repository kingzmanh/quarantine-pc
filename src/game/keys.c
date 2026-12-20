/* Key bindings, keyboard and controllers.
 *
 * Every control of the game can be put on two PC keys and two controller
 * inputs (buttons, sticks, triggers; any controller SDL2 knows).  The game
 * is unchanged: a bound key or controller input is handed to the game as
 * that control's original DOS key.  PC keys not bound to anything reach the
 * game as themselves (menus, typing, the copy-protection answer).
 *
 * Options -> Key bindings... opens a window with all controls: click a box,
 * then press the key / controller input for it (Esc cancels).  A key or
 * input that belonged to another box moves.  Saved in [keys] and
 * [controller] of quarantine_pc.ini. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <SDL2/SDL.h>
#include "rt.h"

extern void settings_get_str(const char *sec, const char *key, const char *def, char *out, int n);
extern void settings_put_str(const char *sec, const char *key, const char *v);
extern void kbd_game_key(int sdl_scancode, int down);
extern void *video_hwnd(void);

/* ---------------- the controls ---------------- */
enum { P_NONE = 0, P_AXIS = 100 };   /* pad input: 1 + button, or P_AXIS + axis*2 + (negative) */
#define PB(b) (1 + SDL_CONTROLLER_BUTTON_##b)
#define PA(a, neg) (P_AXIS + SDL_CONTROLLER_AXIS_##a * 2 + (neg))

static const struct { const char *ini, *label; SDL_Scancode game; int pad0, pad1; } act[] = {
    {"Accelerate",   "Accelerate",                    SDL_SCANCODE_UP,     PA(TRIGGERRIGHT, 0), PB(DPAD_UP)},
    {"Brake",        "Brake / reverse",               SDL_SCANCODE_DOWN,   PA(TRIGGERLEFT, 0),  PB(DPAD_DOWN)},
    {"TurnLeft",     "Turn left",                     SDL_SCANCODE_LEFT,   PA(LEFTX, 1),        PB(DPAD_LEFT)},
    {"TurnRight",    "Turn right",                    SDL_SCANCODE_RIGHT,  PA(LEFTX, 0),        PB(DPAD_RIGHT)},
    {"Jump",         "Hover coils (jump)",            SDL_SCANCODE_Z,      PB(A), 0},
    {"Turbo",        "Turbo",                         SDL_SCANCODE_N,      PB(B), 0},
    {"FrontGuns",    "Front guns (uzi in side view)", SDL_SCANCODE_SPACE,  PB(X), 0},
    {"FireSpecial",  "Fire special weapon",           SDL_SCANCODE_LCTRL,  PB(RIGHTSHOULDER), 0},
    {"CycleSpecial", "Cycle special weapons",         SDL_SCANCODE_LALT,   PB(LEFTSHOULDER), 0},
    {"Horn",         "Horn",                          SDL_SCANCODE_RETURN, PB(LEFTSTICK), 0},
    {"NextTarget",   "Next target",                   SDL_SCANCODE_T,      PB(Y), 0},
    {"Eject",        "Eject passenger / cancel fare", SDL_SCANCODE_E,      PB(RIGHTSTICK), 0},
    {"LookLeft",     "Look left",                     SDL_SCANCODE_F1,     PA(RIGHTX, 1), 0},
    {"LookForward",  "Look forward",                  SDL_SCANCODE_F2,     PA(RIGHTY, 1), 0},
    {"LookRight",    "Look right",                    SDL_SCANCODE_F3,     PA(RIGHTX, 0), 0},
    {"Map",          "Map",                           SDL_SCANCODE_M,      PB(BACK), 0},
    {"Pause",        "Pause",                         SDL_SCANCODE_P,      PB(START), 0},
    {"HighDetail",   "High detail",                   SDL_SCANCODE_Q,      0, 0},
    {"LowDetail",    "Low detail",                    SDL_SCANCODE_W,      0, 0},
};
#define NACT ((int)(sizeof act / sizeof act[0]))

static SDL_Scancode kb[NACT][2];   /* PC keys of each control */
static int pad[NACT][2];           /* controller inputs of each control */
static SDL_Scancode held[SDL_NUM_SCANCODES];   /* what a held PC key was sent as */
static int pad_on[NACT];           /* control held by the controller */
static int loaded;

/* ---------------- names ---------------- */
static const char *kname(SDL_Scancode s)
{
    if (!s) return "";
    const char *n = SDL_GetScancodeName(s);
    return n && *n ? n : "?";
}

static const char *const btn_name[] = {
    "A", "B", "X", "Y", "Back", "Guide", "Start", "Left stick click", "Right stick click",
    "LB", "RB", "D-pad up", "D-pad down", "D-pad left", "D-pad right",
    "Misc", "Paddle 1", "Paddle 2", "Paddle 3", "Paddle 4", "Touchpad",
};
static const char *const axis_name[] = {
    "Left stick right", "Left stick left", "Left stick down", "Left stick up",
    "Right stick right", "Right stick left", "Right stick down", "Right stick up",
    "LT", "LT-", "RT", "RT-",
};
#define NBTN ((int)(sizeof btn_name / sizeof *btn_name))
#define NAXN ((int)(sizeof axis_name / sizeof *axis_name))

static const char *pname(int p)
{
    if (p <= 0) return "";
    if (p >= P_AXIS) return p - P_AXIS < NAXN ? axis_name[p - P_AXIS] : "?";
    return p - 1 < NBTN ? btn_name[p - 1] : "?";
}

/* what the player sees: PlayStation / Nintendo names when such a controller is plugged in */
static SDL_GameController *ctl_first(void);
static const char *pshow(int p)
{
    static const char *const ps_btn[] = {"Cross", "Circle", "Square", "Triangle", "Share / Create", "PS", "Options",
                                         "L3", "R3", "L1", "R1"};
    static const char *const nin_btn[] = {"B", "A", "Y", "X", "-", "Home", "+", "Left stick click", "Right stick click", "L", "R"};
    SDL_GameController *c = ctl_first();
    int ty = c ? SDL_GameControllerGetType(c) : 0;
    int ps = ty == SDL_CONTROLLER_TYPE_PS3 || ty == SDL_CONTROLLER_TYPE_PS4 || ty == SDL_CONTROLLER_TYPE_PS5;
    int nin = ty == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO;
    if (p >= 1 && p <= 11 && ps) return ps_btn[p - 1];
    if (p >= 1 && p <= 11 && nin) return nin_btn[p - 1];
    if (p == PA(TRIGGERLEFT, 0)) return ps ? "L2" : nin ? "ZL" : "LT";
    if (p == PA(TRIGGERRIGHT, 0)) return ps ? "R2" : nin ? "ZR" : "RT";
    return pname(p);
}

static int pfromname(const char *s)
{
    for (int i = 0; i < NBTN; i++) if (!_stricmp(s, btn_name[i])) return 1 + i;
    for (int i = 0; i < NAXN; i++) if (!_stricmp(s, axis_name[i])) return P_AXIS + i;
    return 0;
}

/* ---------------- ini ---------------- */
static void slotkey(char *o, int n, int i, int s) { snprintf(o, n, s ? "%s2" : "%s", act[i].ini); }

static void save(void)
{
    char k[64];
    for (int i = 0; i < NACT; i++)
        for (int s = 0; s < 2; s++) {
            slotkey(k, sizeof k, i, s);
            settings_put_str("keys", k, kb[i][s] ? kname(kb[i][s]) : "none");
            settings_put_str("controller", k, pad[i][s] ? pname(pad[i][s]) : "none");
        }
}

static void defaults(int keys, int pads)
{
    for (int i = 0; i < NACT; i++) {
        if (keys) { kb[i][0] = act[i].game; kb[i][1] = 0; }
        if (pads) { pad[i][0] = act[i].pad0; pad[i][1] = act[i].pad1; }
    }
}

static void load(void)
{
    if (loaded) return;
    loaded = 1;
    defaults(1, 1);
    int missing = 0;
    char k[64], v[64];
    for (int i = 0; i < NACT; i++)
        for (int s = 0; s < 2; s++) {
            slotkey(k, sizeof k, i, s);
            settings_get_str("keys", k, "", v, sizeof v);
            if (!*v) missing = 1;
            else if (!_stricmp(v, "none")) kb[i][s] = 0;
            else { SDL_Scancode c = SDL_GetScancodeFromName(v); if (c && c != SDL_SCANCODE_ESCAPE) kb[i][s] = c; }
            settings_get_str("controller", k, "", v, sizeof v);
            if (!*v) missing = 1;
            else if (!_stricmp(v, "none")) pad[i][s] = 0;
            else { int p = pfromname(v); if (p) pad[i][s] = p; }
        }
    /* a key / input belongs to one box only */
    for (int i = 0; i < NACT; i++)
        for (int s = 0; s < 2; s++)
            for (int j = 0; j <= i; j++)
                for (int t = 0; t < 2; t++) {
                    if (j == i && t >= s) continue;
                    if (kb[i][s] && kb[j][t] == kb[i][s]) kb[i][s] = 0;
                    if (pad[i][s] && pad[j][t] == pad[i][s]) pad[i][s] = 0;
                }
    if (missing) save();
}

/* ---------------- keyboard: PC key -> the key the game is given ---------------- */
int keys_translate(int sc, int down)
{
    if (sc <= 0 || sc >= SDL_NUM_SCANCODES) return sc;
    if (!down) { SDL_Scancode h = held[sc]; held[sc] = 0; return h ? (int)h : sc; }
    load();
    SDL_Scancode out = (SDL_Scancode)sc;
    for (int i = 0; i < NACT; i++) if (kb[i][0] == (SDL_Scancode)sc || kb[i][1] == (SDL_Scancode)sc) { out = act[i].game; break; }
    held[sc] = out;
    if (out != (SDL_Scancode)sc) rt_log("keys: %s -> %s\n", kname((SDL_Scancode)sc), kname(out));
    return out;
}

int keys_translate_held(int sc)
{
    if (sc <= 0 || sc >= SDL_NUM_SCANCODES) return sc;
    return held[sc] ? (int)held[sc] : sc;
}

/* ---------------- controllers ---------------- */
static SDL_GameController *ctl[8];
static int axis_on[8][SDL_CONTROLLER_AXIS_MAX][2];
static int pad_inited;

static SDL_GameController *ctl_first(void)
{
    for (int i = 0; i < 8; i++) if (ctl[i]) return ctl[i];
    return NULL;
}

static void pad_open(int idx)
{
    if (!SDL_IsGameController(idx)) return;
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(idx);
    for (int i = 0; i < 8; i++)
        if (ctl[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(ctl[i])) == id) return;
    for (int i = 0; i < 8; i++)
        if (!ctl[i]) {
            ctl[i] = SDL_GameControllerOpen(idx);
            if (ctl[i]) rt_log("controller: %s\n", SDL_GameControllerName(ctl[i]));
            return;
        }
}

void keys_init(void)
{
    if (pad_inited) return;
    pad_inited = 1;
    load();
    /* SDL drops controller input while its game window isn't the active one,
       which the Key bindings window is a separate window of; take it always
       and decide here (pad_input) whether the game or the window gets it */
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) < 0) { rt_log("controller: %s\n", SDL_GetError()); return; }
    SDL_GameControllerEventState(SDL_ENABLE);
}

static void kwin_pad_captured(int p);
static int kwin_capturing_pad(void);
static void kwin_refresh_status(void);

static void pad_input(int p, int down)
{
    if (down && kwin_capturing_pad()) { kwin_pad_captured(p); return; }
    if (down && !getenv(ENV("HIDDEN"))) {
        /* presses go to the game only while it is the active window */
        extern int video_has_focus(void);
        if (!video_has_focus()) return;
    }
    for (int i = 0; i < NACT; i++)
        if (pad[i][0] == p || pad[i][1] == p) {
            if (pad_on[i] == down) return;
            pad_on[i] = down;
            if (down) rt_log("keys: controller %s -> %s\n", pname(p), kname(act[i].game));
            kbd_game_key(act[i].game, down);
            return;
        }
}

static int ctl_slot(SDL_JoystickID id)
{
    for (int i = 0; i < 8; i++)
        if (ctl[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(ctl[i])) == id) return i;
    return -1;
}

void keys_pad_event(const SDL_Event *ev)
{
    switch (ev->type) {
    case SDL_CONTROLLERDEVICEADDED: pad_open(ev->cdevice.which); kwin_refresh_status(); break;
    case SDL_CONTROLLERDEVICEREMOVED: {
        int s = ctl_slot(ev->cdevice.which);
        if (s >= 0) { SDL_GameControllerClose(ctl[s]); ctl[s] = NULL; memset(axis_on[s], 0, sizeof axis_on[s]); }
        for (int i = 0; i < NACT; i++) if (pad_on[i]) { pad_on[i] = 0; kbd_game_key(act[i].game, 0); }
        kwin_refresh_status();
        break;
    }
    case SDL_CONTROLLERBUTTONDOWN: case SDL_CONTROLLERBUTTONUP:
        pad_input(1 + ev->cbutton.button, ev->type == SDL_CONTROLLERBUTTONDOWN);
        break;
    case SDL_CONTROLLERAXISMOTION: {
        int s = ctl_slot(ev->caxis.which), a = ev->caxis.axis, v = ev->caxis.value;
        if (s < 0) s = 0;
        if (a < 0 || a >= SDL_CONTROLLER_AXIS_MAX) break;
        /* a stick direction counts as pressed past half way, released under a
           third; while picking an input for a box it has to go most of the way */
        int press = kwin_capturing_pad() ? 26000 : 16000;
        for (int neg = 0; neg < 2; neg++) {
            int mag = neg ? -v : v, *on = &axis_on[s][a][neg];
            if (!*on && mag > press) { *on = 1; pad_input(P_AXIS + a * 2 + neg, 1); }
            else if (*on && mag < 11000) { *on = 0; pad_input(P_AXIS + a * 2 + neg, 0); }
        }
        break;
    }
    }
}

/* ---------------- the Key bindings window ---------------- */
enum { IDC_LIST = 100, IDC_CLEAR, IDC_RESETKEYS, IDC_RESETPAD, IDC_CLOSE, IDC_STATUS, IDC_PADS };
static HWND kw, kw_list, kw_status, kw_pads;
static HFONT kw_font;
static int cap_row = -1, cap_col, sel_row = -1, sel_col;

static const char *cell_text(int r, int c)
{
    switch (c) {
    case 0: return act[r].label;
    case 1: case 2: return kname(kb[r][c - 1]);
    default: return pshow(pad[r][c - 3]);
    }
}

static void kw_fill(void)
{
    if (!kw) return;
    for (int r = 0; r < NACT; r++)
        for (int c = 1; c < 5; c++) {
            const char *t = (r == cap_row && c == cap_col) ? (c < 3 ? ">> press a key <<" : ">> press on the controller <<") : cell_text(r, c);
            ListView_SetItemText(kw_list, r, c, (char *)t);
        }
}

static void kw_say(const char *t) { if (kw) SetWindowTextA(kw_status, t); }

static void kwin_refresh_status(void)
{
    if (!kw) return;
    char t[256] = "";
    int n = 0;
    for (int i = 0; i < 8; i++)
        if (ctl[i]) n += snprintf(t + n, sizeof t - n, "%s%s", n ? ", " : "Controller: ", SDL_GameControllerName(ctl[i]));
    if (!n) snprintf(t, sizeof t, "No controller found - plug one in (Xbox, PlayStation, Switch and most others work).");
    SetWindowTextA(kw_pads, t);
}

static void cap_end(const char *msg)
{
    cap_row = -1;
    kw_fill();
    kw_say(msg);
}

static void assign_key(SDL_Scancode s)
{
    int r = cap_row, k = cap_col - 1;
    char t[200];
    for (int i = 0; i < NACT; i++) for (int j = 0; j < 2; j++) if (kb[i][j] == s) kb[i][j] = 0;
    kb[r][k] = s;
    save();
    snprintf(t, sizeof t, "%s  =  %s", act[r].label, kname(s));
    rt_log("keys: %s key %d = %s\n", act[r].ini, k + 1, kname(s));
    cap_end(t);
}

static void kwin_pad_captured(int p)
{
    int r = cap_row, k = cap_col - 3;
    char t[200];
    for (int i = 0; i < NACT; i++) for (int j = 0; j < 2; j++) if (pad[i][j] == p) pad[i][j] = 0;
    pad[r][k] = p;
    save();
    snprintf(t, sizeof t, "%s  =  %s", act[r].label, pshow(p));
    rt_log("keys: %s controller %d = %s\n", act[r].ini, k + 1, pname(p));
    cap_end(t);
}

static int kwin_capturing_pad(void) { return kw && cap_row >= 0 && cap_col >= 3; }

/* Windows key message -> SDL scancode (scan code set 1, E0 = extended) */
static SDL_Scancode win_key(LPARAM lp, WPARAM vk)
{
    static const SDL_Scancode base[0x59] = {
        0, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5,
        SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0, SDL_SCANCODE_MINUS,
        SDL_SCANCODE_EQUALS, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_TAB, SDL_SCANCODE_Q, SDL_SCANCODE_W,
        SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_T, SDL_SCANCODE_Y, SDL_SCANCODE_U, SDL_SCANCODE_I,
        SDL_SCANCODE_O, SDL_SCANCODE_P, SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_RETURN,
        SDL_SCANCODE_LCTRL, SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G,
        SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_SEMICOLON,
        SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_GRAVE, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_BACKSLASH, SDL_SCANCODE_Z,
        SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_M,
        SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_KP_MULTIPLY,
        SDL_SCANCODE_LALT, SDL_SCANCODE_SPACE, SDL_SCANCODE_CAPSLOCK, SDL_SCANCODE_F1, SDL_SCANCODE_F2,
        SDL_SCANCODE_F3, SDL_SCANCODE_F4, SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8,
        SDL_SCANCODE_F9, SDL_SCANCODE_F10, SDL_SCANCODE_NUMLOCKCLEAR, SDL_SCANCODE_SCROLLLOCK, SDL_SCANCODE_KP_7,
        SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9, SDL_SCANCODE_KP_MINUS, SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5,
        SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_PLUS, SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3,
        SDL_SCANCODE_KP_0, SDL_SCANCODE_KP_PERIOD, 0, 0, SDL_SCANCODE_NONUSBACKSLASH, SDL_SCANCODE_F11,
        SDL_SCANCODE_F12,
    };
    int sc = (int)((lp >> 16) & 0xff), ext = (int)((lp >> 24) & 1);
    if (vk == VK_PAUSE) return SDL_SCANCODE_PAUSE;
    if (vk == VK_SNAPSHOT) return SDL_SCANCODE_PRINTSCREEN;
    if (ext)
        switch (sc) {
        case 0x1c: return SDL_SCANCODE_KP_ENTER;   case 0x1d: return SDL_SCANCODE_RCTRL;
        case 0x35: return SDL_SCANCODE_KP_DIVIDE;  case 0x38: return SDL_SCANCODE_RALT;
        case 0x47: return SDL_SCANCODE_HOME;       case 0x48: return SDL_SCANCODE_UP;
        case 0x49: return SDL_SCANCODE_PAGEUP;     case 0x4b: return SDL_SCANCODE_LEFT;
        case 0x4d: return SDL_SCANCODE_RIGHT;      case 0x4f: return SDL_SCANCODE_END;
        case 0x50: return SDL_SCANCODE_DOWN;       case 0x51: return SDL_SCANCODE_PAGEDOWN;
        case 0x52: return SDL_SCANCODE_INSERT;     case 0x53: return SDL_SCANCODE_DELETE;
        case 0x5b: return SDL_SCANCODE_LGUI;       case 0x5c: return SDL_SCANCODE_RGUI;
        case 0x5d: return SDL_SCANCODE_APPLICATION;
        default: return SDL_SCANCODE_UNKNOWN;
        }
    return sc < 0x59 ? base[sc] : SDL_SCANCODE_UNKNOWN;
}

static void cap_start(int r, int c)
{
    char t[200];
    if (r < 0 || r >= NACT || c < 1 || c > 4) return;
    sel_row = r; sel_col = c;
    cap_row = r; cap_col = c;
    kw_fill();
    if (c < 3) snprintf(t, sizeof t, "Press the new key for \"%s\"   (Esc cancels)", act[r].label);
    else snprintf(t, sizeof t, "Press a button, or push a stick / trigger, for \"%s\"   (Esc cancels)", act[r].label);
    kw_say(t);
    SetFocus(kw);   /* key presses now come to the window itself, with their scan codes */
}

static void layout(int w, int h)
{
    int m = 12, bh = 30, bw = 150;
    MoveWindow(kw_pads, m, m, w - 2 * m, 22, TRUE);
    MoveWindow(kw_list, m, m + 28, w - 2 * m, h - (m + 28) - (bh + 2 * m + 30), TRUE);
    MoveWindow(kw_status, m, h - bh - m - 28, w - 2 * m, 22, TRUE);
    int y = h - m - bh;
    MoveWindow(GetDlgItem(kw, IDC_CLEAR), m, y, bw, bh, TRUE);
    MoveWindow(GetDlgItem(kw, IDC_RESETKEYS), m + (bw + 8), y, bw, bh, TRUE);
    MoveWindow(GetDlgItem(kw, IDC_RESETPAD), m + 2 * (bw + 8), y, bw, bh, TRUE);
    MoveWindow(GetDlgItem(kw, IDC_CLOSE), w - m - 110, y, 110, bh, TRUE);
}

static LRESULT CALLBACK kw_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE: layout(LOWORD(lp), HIWORD(lp)); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO *)lp)->ptMinTrackSize.x = 760; ((MINMAXINFO *)lp)->ptMinTrackSize.y = 420; return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (cap_row >= 0) {
            if (wp == VK_ESCAPE) { cap_end("Cancelled."); return 0; }
            if (cap_col < 3) {
                SDL_Scancode s = win_key(lp, wp);
                if (s) assign_key(s);
            }
            return 0;
        }
        if (wp == VK_ESCAPE) { DestroyWindow(h); return 0; }
        break;
    case WM_SYSCHAR: case WM_CHAR: case WM_SYSKEYUP: if (cap_row >= 0) return 0; break;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)lp;
        if (n->idFrom == IDC_LIST && (n->code == NM_CLICK || n->code == NM_DBLCLK)) {
            LVHITTESTINFO hi = {0};
            hi.pt = ((NMITEMACTIVATE *)lp)->ptAction;
            if (ListView_SubItemHitTest(kw_list, &hi) >= 0 && hi.iItem >= 0) {
                if (hi.iSubItem >= 1) cap_start(hi.iItem, hi.iSubItem);
                else { sel_row = hi.iItem; sel_col = 0; if (cap_row >= 0) cap_end("Cancelled."); }
            }
            return 0;
        }
        if (n->idFrom == IDC_LIST && n->code == LVN_KEYDOWN && ((NMLVKEYDOWN *)lp)->wVKey == VK_ESCAPE) { DestroyWindow(h); return 0; }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_CLEAR:
            if (cap_row >= 0) { sel_row = cap_row; sel_col = cap_col; }
            if (sel_row >= 0 && sel_col >= 1) {
                char t[160];
                if (sel_col < 3) kb[sel_row][sel_col - 1] = 0; else pad[sel_row][sel_col - 3] = 0;
                save();
                snprintf(t, sizeof t, "Cleared: %s, %s", act[sel_row].label, sel_col < 3 ? "key" : "controller");
                cap_end(t);
            } else kw_say("Click a box first, then Clear box.");
            return 0;
        case IDC_RESETKEYS: defaults(1, 0); save(); cap_end("Keyboard set back to the original keys."); return 0;
        case IDC_RESETPAD: defaults(0, 1); save(); cap_end("Controller set back to the standard layout."); return 0;
        case IDC_CLOSE: DestroyWindow(h); return 0;
        }
        break;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE && cap_row >= 0 && cap_col < 3) cap_end("Cancelled."); break;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
        kw = NULL; cap_row = -1;
        { HWND g = (HWND)video_hwnd(); if (g && !getenv(ENV("HIDDEN"))) SetForegroundWindow(g); }
        rt_log("keys: window closed\n");
        return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

static HWND mk(const char *cls, const char *text, DWORD style, int id)
{
    HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, kw, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)kw_font, TRUE);
    return c;
}

void keys_window_open(void)
{
    if (kw) { SetForegroundWindow(kw); return; }
    keys_init();
    /* the modern look of the Windows controls (common controls 6) without a
       manifest in the exe: shell32's own manifest, active while creating */
    static HANDLE actx = INVALID_HANDLE_VALUE;
    static int actx_tried;
    if (!actx_tried) {
        char sys[MAX_PATH];
        ACTCTXA ac = {sizeof ac};
        actx_tried = 1;
        GetSystemDirectoryA(sys, MAX_PATH);
        strncat(sys, "\\shell32.dll", MAX_PATH - strlen(sys) - 1);
        ac.lpSource = sys;
        ac.lpResourceName = MAKEINTRESOURCEA(124);
        ac.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
        actx = CreateActCtxA(&ac);
    }
    ULONG_PTR cookie = 0;
    int act_on = actx != INVALID_HANDLE_VALUE && ActivateActCtx(actx, &cookie);
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    static int reg;
    if (!reg) {
        WNDCLASSA wc = {0};
        wc.lpfnWndProc = kw_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = "QuarantineKeys";
        wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));
        RegisterClassA(&wc);
        reg = 1;
    }
    if (!kw_font) {
        NONCLIENTMETRICSA nm = {sizeof nm};
        SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0);
        nm.lfMessageFont.lfHeight = nm.lfMessageFont.lfHeight * 11 / 10;
        kw_font = CreateFontIndirectA(&nm.lfMessageFont);
    }
    HWND owner = (HWND)video_hwnd();
    int test = getenv(ENV("HIDDEN")) != NULL;
    RECT o = {0, 0, 1024, 768};
    if (owner && !test) GetWindowRect(owner, &o);
    int w = 860, hgt = 640;
    int x = test ? -4000 : (o.left + o.right - w) / 2, y = test ? 0 : (o.top + o.bottom - hgt) / 2;
    if (!test && x < 0) x = 0;
    if (!test && y < 0) y = 0;
    kw = CreateWindowExA(test ? WS_EX_TOOLWINDOW : 0, "QuarantineKeys", GAME_TITLE " - Key bindings",
                         WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
                         x, y, w, hgt, owner, NULL, GetModuleHandleA(NULL), NULL);
    kw_pads = mk("STATIC", "", SS_LEFT | SS_NOPREFIX, IDC_PADS);
    kw_list = mk(WC_LISTVIEWA, "", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP, IDC_LIST);
    ListView_SetExtendedListViewStyle(kw_list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    static const char *const cols[] = {"Control", "Key", "Key 2", "Controller", "Controller 2"};
    static const int cw[] = {232, 120, 120, 165, 165};
    for (int c = 0; c < 5; c++) {
        LVCOLUMNA lc = {LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM};
        lc.pszText = (char *)cols[c]; lc.cx = cw[c]; lc.iSubItem = c;
        ListView_InsertColumn(kw_list, c, &lc);
    }
    for (int r = 0; r < NACT; r++) {
        LVITEMA it = {LVIF_TEXT};
        it.iItem = r; it.pszText = (char *)act[r].label;
        ListView_InsertItem(kw_list, &it);
    }
    kw_status = mk("STATIC", "Click a box, then press the new key, or the button / stick on the controller.", SS_LEFT | SS_NOPREFIX, IDC_STATUS);
    mk("BUTTON", "Clear box", BS_PUSHBUTTON | WS_TABSTOP, IDC_CLEAR);
    mk("BUTTON", "Reset keyboard", BS_PUSHBUTTON | WS_TABSTOP, IDC_RESETKEYS);
    mk("BUTTON", "Reset controller", BS_PUSHBUTTON | WS_TABSTOP, IDC_RESETPAD);
    mk("BUTTON", "Close", BS_PUSHBUTTON | WS_TABSTOP, IDC_CLOSE);
    if (act_on) DeactivateActCtx(0, cookie);
    { RECT cr; GetClientRect(kw, &cr); layout(cr.right, cr.bottom); }
    kw_fill();
    kwin_refresh_status();
    ShowWindow(kw, test ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (!test) SetForegroundWindow(kw);
    rt_log("keys: window open\n");
}

/* tests: AO_KEYWIN=ms:row:col:vk:scan[:ext][;...] clicks a box and sends a
   key (vk 0 = controller: scan is the pad input code, hex); AO_KEYWINSHOT=
   path saves the window as a picture once the script is done */
void keys_test_tick(void)
{
    static char sc_[512];
    static int init, idx;
    if (!init) { const char *e = getenv(ENV("KEYWIN")); if (e) snprintf(sc_, sizeof sc_, "%s", e); init = 1; }
    if (!kw) return;
    const char *p = sc_;
    for (int k = 0; k < idx && p; k++) { p = strchr(p, ';'); if (p) p++; }
    int t, r, c, vk, scan, ext = 0;
    if (!p || !*p || sscanf(p, "%d:%d:%d:%d:%x:%d", &t, &r, &c, &vk, &scan, &ext) < 5) {
        static int shot;
        const char *path = getenv(ENV("KEYWINSHOT"));
        if (!shot && path) {
            shot = 1;
            RECT wr; GetWindowRect(kw, &wr);
            int w = wr.right - wr.left, h = wr.bottom - wr.top;
            HDC sd = GetDC(NULL), md = CreateCompatibleDC(sd);
            HBITMAP bm = CreateCompatibleBitmap(sd, w, h);
            HGDIOBJ old = SelectObject(md, bm);
            PrintWindow(kw, md, 2 /* PW_RENDERFULLCONTENT */);
            SelectObject(md, old);
            BITMAPINFOHEADER bi = {sizeof bi, w, h, 1, 24, BI_RGB};
            int stride = (w * 3 + 3) & ~3;
            u8 *px = malloc((size_t)stride * h);
            GetDIBits(md, bm, 0, h, px, (BITMAPINFO *)&bi, DIB_RGB_COLORS);
            FILE *f = fopen(path, "wb");
            if (f) {
                BITMAPFILEHEADER fh = {0x4d42, (DWORD)(sizeof fh + sizeof bi + stride * h), 0, 0, sizeof fh + sizeof bi};
                bi.biSizeImage = stride * h;
                fwrite(&fh, sizeof fh, 1, f); fwrite(&bi, sizeof bi, 1, f); fwrite(px, stride, h, f); fclose(f);
            }
            free(px); DeleteObject(bm); DeleteDC(md); ReleaseDC(NULL, sd);
            rt_log("keys: window picture saved\n");
        }
        return;
    }
    if (SDL_GetTicks64() < (u64)t) return;
    idx++;
    cap_start(r, c);
    if (vk == 1) { cap_end("Cancelled."); return; }   /* just select */
    if (vk) SendMessageA(kw, vk == VK_MENU ? WM_SYSKEYDOWN : WM_KEYDOWN, (WPARAM)vk, (LPARAM)(1 | (scan << 16) | (ext << 24)));
    else { pad_input(scan, 1); pad_input(scan, 0); }
}

/* ---------------- menu + Help text ---------------- */
enum { ID_KEYWIN = 2000 };

void game_menu_build(void *input_menu)
{
    load();
    AppendMenuW((HMENU)input_menu, MF_STRING, ID_KEYWIN, L"&Key bindings  (keyboard and controller)...");
    AppendMenuW((HMENU)input_menu, MF_SEPARATOR, 0, NULL);
}

void game_menu_update(void *menu) { (void)menu; }

int game_menu_command(int id)
{
    if (id == ID_KEYWIN) { keys_window_open(); return 1; }
    return 0;
}

const char *game_controls_text(void)
{
    static char t[3072];
    load();
    int n = snprintf(t, sizeof t, "Quarantine - controls (change them in Options -> Key bindings)\n\n");
    for (int i = 0; i < NACT && n < (int)sizeof t - 160; i++) {
        char k[64], p[80] = "";
        snprintf(k, sizeof k, "%s%s%s", kname(kb[i][0]), kb[i][0] && kb[i][1] ? " / " : "", kname(kb[i][1]));
        if (pad[i][0] || pad[i][1])
            snprintf(p, sizeof p, "   [controller: %s%s%s]", pshow(pad[i][0]), pad[i][0] && pad[i][1] ? " / " : "", pshow(pad[i][1]));
        n += snprintf(t + n, sizeof t - n, "%s\t%s%s\n", *k ? k : "-", act[i].label, p);
    }
    snprintf(t + n, sizeof t - n,
             "F10\tcurse words\n\n"
             "PC: Alt+Enter switches fullscreen; in a window the menu bar has the options.\n"
             "Esc skips the intro video.  Copy protection: the answer is in the manual's table.");
    return t;
}
