/* Quarantine natives that are not video (see src/rt/native_modex.c). */
#include <stdlib.h>
#include "rt.h"
#include "qaddr.h"

#define RET(n) (cpu.r[R_ESP] += 4 + (n))

/* 447f14: compare the typed copy-protection answer (manual: "flesh ratio
   factor").  QU_TESTPW=1 lets scripted test runs through; players answer
   from their manual as on DOS. */
void N_pw_check(void)
{
    static int test = -1;
    if (test < 0) test = getenv(ENV("TESTPW")) != NULL;
    if (test) { cpu.r[R_EAX] = 1; RET(0); return; }
    rt_wrap_orig("N_pw_check", NULL)();
}

/* 413250: typed text entry (copy-protection answer, passwords, save names).
   It walks the key-down flags the keyboard IRQ sets (491458 + scancode),
   consuming every one - including Enter, which its caller checks just before.
   Recompiled, the loop's back-edges were interrupt points, so a key press
   landing inside it got eaten (Enter "did nothing" now and then).  Natively
   the loop runs without interrupt points, as short as it was on DOS.
   eax = 1: digits only, edx = last cursor position. */
void N_text_input(void)
{
    extern void play_effect(int);
    int mode = (s16)cpu.r[R_EAX], maxpos = (s16)cpu.r[R_EDX];
    int si = (s16)RD16(QA(0x48e73eu));
    for (int d = 0; d < 0x40; d++) {
        if (!RD8(QA(0x491458u) + d)) continue;
        WR8(QA(0x491458u) + d, 0);
        int ch = (s8)RD8(QA(0x484150u) + d);
        if (ch < 0) {                       /* backspace */
            if (si <= 0) continue;
            if (mode == 1) { si -= 1; WR16(QA(0x48e73eu), (u16)si); play_effect(5); si = (s16)RD16(QA(0x48e73eu)); }
            else {
                WR8(QA(0x48e710u) + si, 0x20); si--;
                WR16(QA(0x48e73eu), (u16)si); play_effect(5); si = (s16)RD16(QA(0x48e73eu));
                WR8(QA(0x48e710u) + si, 0x20);
            }
        } else if (ch > 0 && (mode == 0 || (mode == 1 && ch >= '0' && ch <= '9'))) {
            WR8(QA(0x48e710u) + si, (u8)ch);
            WR16(QA(0x48e73eu), (u16)si); play_effect(5); si = (s16)RD16(QA(0x48e73eu));
            if (si <= maxpos) si++;
        }
    }
    WR16(QA(0x48e73eu), (u16)si);
    RET(0);
}

/* ---- the 3D view's texture span drawers ----
 * On DOS these four routines enter a fully unrolled loop at the code address
 * of the first pixel (tables of entry addresses per x / per y) and stop it by
 * writing a RET opcode over the instruction of the end pixel, restoring it
 * afterwards.  The same pixels, natively.  The 3D view buffer is in plane
 * order: pixel x of a row goes to (x & 3) * 16000 + (x >> 2), rows are 80
 * bytes apart. */
#define W16(a) ((u32)RD16(a))
static inline u32 tex_idx(u32 c) { return (((c >> 10) & 0x3f) << 6) | (c >> 26); }


/* ---- high-resolution pass (hires.c): the same drawing into hr_pix ----
   The game hands the drawers planar addresses in a scratch buffer at
   HR_GUEST: a span gets its row start (row * 80), a column gets
   (x >> 2) + (x & 3) * 16000.  x and y are recovered from those. */
#define HR_GUEST 0x20100000u
extern u8 *hr_pix;
extern int hr_w, hr_h;

static void hr_span_(int half);
extern u64 hr_prof[];
#include <SDL2/SDL_timer.h>
static u64 pfq(void) { return SDL_GetPerformanceCounter(); }
extern int hr_prof_on;
static void hr_span(int half) { if (!hr_prof_on) { hr_span_(half); return; } u64 a = pfq(); hr_span_(half); hr_prof[2] += pfq() - a; }   /* PF_DRAW */
static void hr_span_(int half)
{
    int x0 = (s16)RD16(QA(0x488d74u)), x1 = (s16)RD16(QA(0x488d78u));
    u32 c = (W16(QA(0x488d7cu)) << 16) | W16(QA(0x488d80u));
    u32 d = (W16(QA(0x488d84u)) << 16) | W16(QA(0x488d88u));
    u32 tex = RD32(QA(0x488d8cu)), shade = RD32(QA(0x493b20u)) & ~0xffu;
    int row = (int)((RD32(QA(0x488d90u)) - HR_GUEST) / 80);
    if (row < 0 || row >= hr_h || !hr_pix) return;
    u8 *out = hr_pix + row * hr_w;
    u32 b = tex_idx(c);
    if (x0 < 0) x0 = 0;
    for (int x = x0; x < x1 && x < hr_w; x++) {
        if (half && (x & 1)) { c += d; continue; }
        u8 t = RD8(tex + b);
        b = tex_idx(c);
        u8 v = RD8(shade | t);
        c += d;
        out[x] = v;
        if (half && x + 1 < hr_w) out[x + 1] = v;
    }
}

static void hr_col_(int holes);
static void hr_col(int holes) { if (!hr_prof_on) { hr_col_(holes); return; } u64 a = pfq(); hr_col_(holes); hr_prof[2] += pfq() - a; }
static void hr_col_(int holes)
{
    int y0 = (s32)RD32(QA(0x4897b0u)), y1 = (s32)RD32(QA(0x4897b4u));
    u32 v = RD32(QA(0x4897b8u)), dv = RD32(QA(0x4897bcu));
    u32 tex = RD32(QA(0x488d8cu)), shade = RD32(QA(0x493b20u)) & ~0xffu;
    u32 off = RD32(QA(0x488d90u)) - HR_GUEST;
    if (off >= 4 * 16000u || !hr_pix) return;
    int x = (int)(off % 16000) * 4 + (int)(off / 16000);
    if (x >= hr_w) return;
    /* low detail (W key, 43d274 puts the half-detail drawers in): columns
       come only at even x and the copy to the screen doubles them - do the
       same here, or every other column stays see-through */
    int two = RD32(QA(0x4932dcu)) == QA(0x4361a6u) && !(x & 1) && x + 1 < hr_w;
    u32 b = v >> 10;
    for (int y = y0; y < y1 && y < hr_h; y++) {
        u8 t = RD8(tex + b);
        if (y >= 0 && (!holes || t)) {
            u8 *p = hr_pix + y * hr_w + x;
            p[0] = RD8(shade | t);
            if (two) p[1] = p[0];
        }
        v += dv;
        b = v >> 10;
    }
}

/* 436134: floor/ceiling span, full detail */
void N_span_full(void)
{
    if (rt_hr_n > 1) { hr_span(0); RET(0); return; }
    u32 x0 = RD32(QA(0x488d74u)), x1 = RD32(QA(0x488d78u));
    u32 c = (W16(QA(0x488d7cu)) << 16) | W16(QA(0x488d80u));
    u32 d = (W16(QA(0x488d84u)) << 16) | W16(QA(0x488d88u));
    u32 tex = RD32(QA(0x488d8cu)), dst = RD32(QA(0x488d90u)), shade = RD32(QA(0x493b20u)) & ~0xffu;
    u32 b = tex_idx(c);
    for (u32 x = x0; x < x1 && x < 320; x++) {
        u8 t = RD8(tex + b);
        b = tex_idx(c);
        u8 v = RD8(shade | t);
        c += d;
        WR8(dst + (x & 3) * 0x3e80 + (x >> 2), v);
    }
    RET(0);
}

/* 4361a6: the same at half horizontal detail (every other pixel, planes 0/2) */
void N_span_half(void)
{
    if (rt_hr_n > 1) { hr_span(1); RET(0); return; }
    u32 x0 = RD32(QA(0x488d74u)), x1 = RD32(QA(0x488d78u));
    u32 c = (W16(QA(0x488d7cu)) << 16) | W16(QA(0x488d80u));
    u32 d = (W16(QA(0x488d84u)) << 16) | W16(QA(0x488d88u));
    u32 tex = RD32(QA(0x488d8cu)), dst = RD32(QA(0x488d90u)), shade = RD32(QA(0x493b20u)) & ~0xffu;
    u32 b = tex_idx(c);
    for (u32 x = x0; x < x1 && x < 320; x++) {
        if (x & 1) { c += d; continue; }
        u8 t = RD8(tex + b);
        b = tex_idx(c);
        u8 v = RD8(shade | t);
        c += d;
        WR8(dst + ((x >> 1) & 1) * 0x7d00 + (x >> 2), v);
    }
    RET(0);
}

/* 4397e0: wall column, opaque */
void N_col_opaque(void)
{
    if (rt_hr_n > 1) { hr_col(0); RET(0); return; }
    u32 y0 = RD32(QA(0x4897b0u)), y1 = RD32(QA(0x4897b4u));
    u32 v = RD32(QA(0x4897b8u)), dv = RD32(QA(0x4897bcu));
    u32 tex = RD32(QA(0x488d8cu)), dst = RD32(QA(0x488d90u)), shade = RD32(QA(0x493b20u)) & ~0xffu;
    u32 b = v >> 10;
    for (u32 y = y0; y < y1 && y < 200; y++) {
        u8 t = RD8(tex + b);
        v += dv;
        WR8(dst + y * 0x50, RD8(shade | t));
        b = v >> 10;
    }
    RET(0);
}

/* 439843: wall column with holes (texel 0 = transparent) */
void N_col_holes(void)
{
    if (rt_hr_n > 1) { hr_col(1); RET(0); return; }
    u32 y0 = RD32(QA(0x4897b0u)), y1 = RD32(QA(0x4897b4u));
    u32 v = RD32(QA(0x4897b8u)), dv = RD32(QA(0x4897bcu));
    u32 tex = RD32(QA(0x488d8cu)), dst = RD32(QA(0x488d90u)), shade = RD32(QA(0x493b20u)) & ~0xffu;
    u32 b = v >> 10;
    for (u32 y = y0; y < y1 && y < 200; y++) {
        u8 t = RD8(tex + b);
        if (t) WR8(dst + y * 0x50, RD8(shade | t));
        v += dv;
        b = v >> 10;
    }
    RET(0);
}

/* 42caf8: "was any key pressed?" - takes the first set key-down flag, clears
   it, eax = 1 (else 0).  Same race as 413250: recompiled, an IRQ landing
   inside its scan loop set a flag behind the scan position that it then
   consumed (menu Enter lost with the frame cap on).  Native: no interrupt
   points inside. */
void N_any_key(void)
{
    u32 r = 0;
    for (u32 i = 0; i < 0x80; i++)
        if (RD8(QA(0x491458u) + i)) { WR8(QA(0x491458u) + i, 0); r = 1; break; }
    cpu.r[R_EAX] = r;
    RET(0);
}

/* 42cb38: count the keys held down -> 48e9c6 */
void N_keys_down(void)
{
    u32 n = 0;
    for (u32 i = 0; i < 0x80; i++) if (RD8(QA(0x491458u) + i)) n++;
    WR16(QA(0x48e9c6u), (u16)n);
    RET(0);
}

/* 447c44 (wrapped): the copy-protection screen ("flesh ratio factor" from the
   manual's table).  Asked until it is answered right once; the PC remembers
   that ([game] CopyCheckPassed=1 in quarantine_pc.ini) and goes straight on
   afterwards.  eax = 1: passed (the game quits on 0). */
void N_protection(void)
{
    extern int settings_get_int(const char *, const char *, int);
    extern void settings_put_int(const char *, const char *, int);
    if (settings_get_int("game", "CopyCheckPassed", 0)) {
        cpu.r[R_EAX] = 1;
        RET(0);
        return;
    }
    rt_wrap_orig("N_protection", NULL)();
    if (cpu.r[R_EAX] && !getenv(ENV("TESTPW"))) settings_put_int("game", "CopyCheckPassed", 1);
}
