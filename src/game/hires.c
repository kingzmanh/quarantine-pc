/* Quarantine's 3D view at 2x / 4x / 8x resolution (Video > Internal Resolution).
 *
 * The game draws its 3D view in software at 320x200 (wall columns, floor
 * spans, scaled sprites, a sky panorama) into a planar buffer that it then
 * copies through the dashboard's window into video memory.  Here the frame
 * renderer (440e0c) runs a second time, right after the game's own pass,
 * with:
 *   - every game variable as it was before the game's pass (the data object
 *     is saved and restored around it, so animation, AI and timers see one
 *     pass), interrupts held;
 *   - the projection, floor maths, wall clip and sprite sizes scaled by N
 *     (constants listed in tools/subst_skipit.txt -> rt_hr_n / rt_hr_k), the
 *     clip window scaled by N and the floors' per-row table rebuilt for N;
 *   - output to a scratch buffer: the native span / column drawers
 *     (quarantine.c) work out x / y from the planar addresses the game
 *     computes and write the N x picture (hr_pix), the sky is drawn natively.
 * The presenter shows hr_pix where the game copied 3D pixels into the page
 * it displays (captured while it copies), the dashboard stays 320x200. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "rt.h"
#include <math.h>
#include "qaddr.h"

#define RET(n) (cpu.r[R_ESP] += 4 + (n))

#define DATA_LO   QA(0x480000u)     /* SKIPIT's data object */
#define DATA_HI   QA(0x4ac748u)
#define HR_ROWTAB 0x20000000u   /* guest scratch: floor row table for N */
#define HR_GUEST  0x20100000u   /* guest scratch: the pass's "3D buffer" */
#define HR_RTAB   0x20300000u   /* guest scratch: the walls' 0x20000/h table for N x heights */
#define HR_RTAB_N 0x20000
#define G_BUF     QA(0x493370u)     /* -> the game's 3D buffer */
extern int rt_irq_hold;

/* QU_PROF=1: where a frame's time goes, logged every 2 s (testing) */
enum { PF_PASS1, PF_PASSN, PF_DRAW, PF_COMPOSE, PF_PRESENT, PF_WAIT, PF_N };
extern u64 hr_prof[PF_N];
int hr_prof_on;                  /* QU_PROF: time the pixel drawing too */
static inline u64 pf_now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (u64)t.QuadPart; }
u64 hr_prof[PF_N];

u8 *hr_pix;                     /* N x picture of the 3D buffer (palette indices) */
int hr_w, hr_h, hr_n = 1;
static u8 *snap0, *snap1;
static u8 *cap;                 /* written plane bytes while the game copies its 3D view */
static u32 cap_page = 0xffffffffu;
static u32 frame_no, cap_frame, hr_frame;
static u8 *hr_mask;
/* the N x picture of the page the game last copied its 3D view into: kept
   apart from hr_pix, which the next frame's pass overwrites. On a slower
   PC the screen is often shown while that pass already ran, and comparing
   against hr_pix then never matched (8x looked like 320x200). */
/* One kept 3D picture per page: while the game copies the next frame into
   the hidden page, the page on screen keeps its own picture and marks, so a
   present in between never falls back to the 320x200 picture (flicker). */
static struct { u32 page; int n, valid; u32 age; u8 *cap, *capv, *pix; } sl[2];
static u32 sl_age;

static int want_scale(void)
{
    extern int opt_scale;
    return opt_scale >= 8 ? 8 : opt_scale >= 4 ? 4 : opt_scale >= 2 ? 2 : 1;
}

int hires3d_scales(void) { return (1 << 1) | (1 << 2) | (1 << 4) | (1 << 8); }   /* menu: 1x 2x 4x 8x (shifts: powers of two only) */

static void scale_window(int n)
{
    const u32 w[] = {QA(0x488cbeu), QA(0x488cc0u), QA(0x488cc2u), QA(0x488cc4u)};
    for (int i = 0; i < 4; i++) WR16(w[i], (u16)((s16)RD16(w[i]) * n));
    for (int v = 0; v < 4; v++) {       /* per-view windows (438f80 reloads them) */
        const u32 t[] = {QA(0x49d4b0u), QA(0x49d4c8u), QA(0x49d4c0u), QA(0x49d4b8u)};
        for (int i = 0; i < 4; i++) WR16(t[i] + v * 2, (u16)((s16)RD16(t[i] + v * 2) * n));
    }
}

static void build_rowtab(int n)
{
    /* 443ff0: tab[y] ~ y - 100 below the horizon, tab[201 - y] = -tab[y] */
    int H = 200 * n, c = 100 * n;
    for (int y = 0; y <= H + 1; y++) {
        s32 v = y > c ? y - c : y - c - 1;
        WR32(HR_ROWTAB + y * 4, (u32)v);
    }
}

/* Floor/ceiling polygons (444184 wrapped).  Their screen vertices are 16-bit
   (x word 4a86f8 + 4i, y word 4a86fa + 4i, depth 4a8680 + 4i).  A vertex
   close to the camera projects far off-screen; at N x its coordinate no
   longer fits in 16 bits and wraps, the polygon folds and most of it is not
   drawn (black floor).  The game's own pass records every polygon; in the
   N x pass the true coordinates are recovered from it (the wrapped value
   plus the multiple of 65536 nearest to N x the 1x value) and the polygon
   is clipped to +-FP_LIM before the game draws it. */
#define FP_MAX   1024           /* polygons per frame */
#define FP_V     16             /* vertices per polygon */
#define FP_LIM   16000
static int fp_mode, fp_n, fp_i;    /* 1 recording (1x pass), 2 fixing (N x pass) */
static struct { int n; s16 x[FP_V], y[FP_V]; } fp_rec[FP_MAX];

typedef struct { double x, y, d; } FPV;

static int fp_clip(FPV *in, int n, FPV *out, int axis, double lim, int keep_less)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        FPV a = in[i], b = in[(i + 1) % n];
        double va = axis ? a.y : a.x, vb = axis ? b.y : b.x;
        int ia = keep_less ? va <= lim : va >= lim, ib = keep_less ? vb <= lim : vb >= lim;
        if (ia) out[m++] = a;
        if (ia != ib) {
            double t = (lim - va) / (vb - va);
            out[m].x = a.x + (b.x - a.x) * t; out[m].y = a.y + (b.y - a.y) * t; out[m].d = a.d + (b.d - a.d) * t;
            if (axis) out[m].y = lim; else out[m].x = lim;
            m++;
        }
    }
    return m;
}

static s32 fp_true(s16 hr, s16 lo, int n)
{
    s32 want = (s32)lo * n;
    s32 k = (s32)((want - hr + (want >= hr ? 32768 : -32768)) / 65536);
    return hr + k * 65536;
}

/* The N x screen coordinate behind a 16-bit word: wrapped (fp_true) or held
   at +-32767 by the N x projection (N_proj).  0 if hr does not belong to lo. */
static int hr_coord(s16 hr, s16 lo, int n, s32 *out)
{
    s32 want = (s32)lo * n, t = fp_true(hr, lo, n), tol = 4 * n + 8;
    if (abs(t - want) <= tol) { *out = t; return 1; }
    if ((hr >= 32767 && want > 32767 - tol) || (hr <= -32767 && want < -32767 + tol)) { *out = want; return 1; }
    return 0;
}

void N_floorpoly(void)
{
    void (*orig)(void) = rt_wrap_orig("N_floorpoly", NULL);
    int n = (int)cpu.r[R_EBX];
    if (fp_mode == 1 && fp_n < FP_MAX) {
        fp_rec[fp_n].n = n;
        for (int i = 0; i < n && i < FP_V; i++) {
            fp_rec[fp_n].x[i] = (s16)RD16(QA(0x4a86f8u) + i * 4);
            fp_rec[fp_n].y[i] = (s16)RD16(QA(0x4a86fau) + i * 4);
        }
        fp_n++;
    } else if (fp_mode == 2 && fp_i < fp_n && n > 0 && n <= FP_V && fp_rec[fp_i].n == n) {
        int k = (int)rt_hr_n, big = 0, same = 1;
        FPV a[FP_V * 2 + 8], b[FP_V * 2 + 8];
        for (int i = 0; i < n; i++) {
            /* the N x vertex must sit within a few pixels of N x the 1x one,
               else this is not the polygon recorded (passes out of step) */
            s32 tx, ty;
            if (!hr_coord((s16)RD16(QA(0x4a86f8u) + i * 4), fp_rec[fp_i].x[i], k, &tx) ||
                !hr_coord((s16)RD16(QA(0x4a86fau) + i * 4), fp_rec[fp_i].y[i], k, &ty)) same = 0;
            a[i].x = tx; a[i].y = ty;
            a[i].d = (s32)RD32(QA(0x4a8680u) + i * 4);
            if (a[i].x < -FP_LIM || a[i].x > FP_LIM || a[i].y < -FP_LIM || a[i].y > FP_LIM) big = 1;
        }
        if (big && same) {
            int m = fp_clip(a, n, b, 0, FP_LIM, 1);
            m = fp_clip(b, m, a, 0, -FP_LIM, 0);
            m = fp_clip(a, m, b, 1, FP_LIM, 1);
            m = fp_clip(b, m, a, 1, -FP_LIM, 0);
            if (m > 30) m = 30;     /* 4a8680 holds 30 depths */
            for (int i = 0; i < m; i++) {
                WR16(QA(0x4a86f8u) + i * 4, (u16)(s16)lround(a[i].x));
                WR16(QA(0x4a86fau) + i * 4, (u16)(s16)lround(a[i].y));
                WR32(QA(0x4a8680u) + i * 4, (u32)(s32)lround(a[i].d));
            }
            cpu.r[R_EBX] = (u32)m;
            if (m < 3) { fp_i++; RET(0); return; }   /* nothing left on screen */
        }
    }
    if (fp_mode == 2) fp_i++;
    orig();
}

/* The walls' texture step per column height, 0x20000 / h (43b970 fills it
   for h < 1200 only; at N x close walls are taller and read past it). */
static void build_rtab(void)
{
    static int done;
    if (done) return;
    done = 1;
    for (u32 h = 0; h < HR_RTAB_N; h++) WR16(HR_RTAB + h * 2, h < 3 ? 0xffffu : (u16)(0x20000u / h));
}

/* Walls (43c514, low detail 43c9c8, single-texture 43c0bc, wrapped).  Same 16-bit vertices as the
   floors: top edge = vertices 0..n-1 (ebx = n), bottom edge n..2n-1, light
   at the ends in 4a8680 / 4a8684.  A wall right beside the camera has a
   vertex far off-screen; at N x it wraps and the wall is not drawn (sky
   shows through).  The game's pass records the walls; in the N x pass a
   wall whose vertices wrapped is drawn here instead, the same steps as the
   game's routine with the true coordinates. */
#define WL_MAX 2048
#define WL_V   32
static int wl_n, wl_i;
static struct { int n; s16 x[WL_V], y[WL_V]; } wl_rec[WL_MAX];

static void wall_native_(const s32 *X, const s32 *Y, int n, int plain);
static void wall_native(const s32 *X, const s32 *Y, int n, int plain)
{
    if (!hr_prof_on) { wall_native_(X, Y, n, plain); return; }
    u64 t0 = pf_now();
    wall_native_(X, Y, n, plain);
    hr_prof[PF_DRAW] += pf_now() - t0;
}

static void wall_native_(const s32 *X, const s32 *Y, int n, int plain)
{
    /* plain (43c0bc): one texture (eax) and one holes flag (2nd argument);
       else (43c514): eax = a texture per tile, 2nd argument = holes flags */
    u32 table = cpu.r[R_EAX], sp = cpu.r[R_ESP];
    s32 texh = (s32)cpu.r[R_ECX];
    s32 esi = (s32)RD32(sp + 4) - 1;
    u32 flags = RD32(sp + 8);
    int holes = plain && flags != 0;
    s32 w = X[n - 1] - X[0];
    if (w <= 0) return;
    s32 d0 = (s32)RD32(QA(0x4a8680u)), d1 = (s32)RD32(QA(0x4a8684u));
    if (d0 > 0xfff) d0 = 0xfff; else if (d0 < 0) d0 = 0;
    if (d1 > 0xfff) d1 = 0xfff; else if (d1 < 0) d1 = 0;
    WR32(QA(0x4a8680u), (u32)d0); WR32(QA(0x4a8684u), (u32)d1);
    s32 light = d0, lstep = (d1 - d0) / w;
    int shift = texh < 0x3c ? 2 : texh < 0x78 ? 1 : 0;
    s64 top = ((s64)Y[0] << 10) + 0x200, tstep = (((s64)Y[n - 1] - Y[0]) << 10) / w;
    s64 bot = ((s64)Y[n] << 10) + 0x200, bstep = (((s64)Y[2 * n - 1] - Y[n]) << 10) / w;
    int ymin = (s16)RD16(QA(0x488cbeu)), ymax = (s16)RD16(QA(0x488cc0u));
    int seg = 0, texi = 0;
    s32 cnt = 0, frac = 0, cstep = 0, cfrac = 0;
    u32 tex = 0;
    s32 x = X[0];
    for (s32 i = 0; i < w; i++, x++) {
        if (--cnt <= 0) {           /* next texture tile */
            while (cnt <= 0 && seg <= n - 2) {
                if (!plain) holes = RD8(flags++) != 0;
                cnt = X[seg + 1] - X[seg];
                seg++;
                if (plain) break;       /* 43c0bc loads one tile at a time */
            }
            tex = plain ? table : RD32(table + (u32)texi * 4);
            texi++;
            if (cnt > 0) { cstep = (esi / cnt) * texh; cfrac = ((esi % cnt) << 10) / cnt; }
        }
        if (x >= hr_w) break;
        if (x >= 0) {
            int y0 = (int)(top >> 10), b4 = (int)(bot >> 10) + 1;
            if (ymax > y0 && ymin < b4 && b4 > y0) {
                u32 shade = RD32(QA(0x4929c0u) + (u32)(light >> 6) * 4) & ~0xffu;
                s32 h = b4 - y0;
                u32 dv = (h < 3 ? 0xffffu : h < 0x20000 ? (u16)(0x20000u / (u32)h) : 0u) >> shift, v = 0;
                if (ymax < b4) b4 = ymax;
                if (ymin > y0) { v = (u32)(ymin - y0) * dv; y0 = ymin; }
                for (int y = y0; y < b4; y++) {
                    u8 t = RD8(tex + (v >> 10));
                    if (!holes || t) hr_pix[y * hr_w + x] = RD8(shade | t);
                    v += dv;
                }
            }
        }
        light += lstep; top += tstep; bot += bstep;
        frac += cfrac;
        if (frac < 0x400) tex += (u32)cstep;
        else { tex += (u32)(cstep + texh); frac &= 0x3ff; }
    }
}

static void wall(const char *name, int plain)
{
    void (*orig)(void) = rt_wrap_orig(name, NULL);
    int n = (int)cpu.r[R_EBX];
    int ok = n >= 2 && 2 * n <= WL_V;
    if (fp_mode == 1 && wl_n < WL_MAX) {
        wl_rec[wl_n].n = ok ? n : -1;
        for (int i = 0; ok && i < 2 * n; i++) {
            wl_rec[wl_n].x[i] = (s16)RD16(QA(0x4a86f8u) + i * 4);
            wl_rec[wl_n].y[i] = (s16)RD16(QA(0x4a86fau) + i * 4);
        }
        wl_n++;
    } else if (fp_mode == 2 && ok && hr_pix) {
        /* the passes do not draw the walls in quite the same order: take the
           recorded wall these vertices belong to (top edge x, the end y of
           the top and bottom edges - the other words are not read) */
        int k = (int)rt_hr_n;
        s16 hx[WL_V], hy[WL_V];
        for (int i = 0; i < 2 * n; i++) { hx[i] = (s16)RD16(QA(0x4a86f8u) + i * 4); hy[i] = (s16)RD16(QA(0x4a86fau) + i * 4); }
        for (int t = 0; t < wl_n; t++) {
            int r = (wl_i + t) % wl_n;
            if (wl_rec[r].n != n) continue;
            s32 X[WL_V], Y[WL_V];
            int wrapped = 0, same = 1;
            for (int i = 0; i < 2 * n && same; i++) {
                if (i == 0 || i == n - 1 || i == n || i == 2 * n - 1) {    /* the only y words read */
                    if (!hr_coord(hy[i], wl_rec[r].y[i], k, &Y[i])) same = 0;
                    else if (Y[i] != hy[i]) wrapped = 1;
                } else Y[i] = hy[i];
                if (i < n) {
                    if (!hr_coord(hx[i], wl_rec[r].x[i], k, &X[i])) same = 0;
                    else if (X[i] != hx[i]) wrapped = 1;
                }
            }
            if (!same) continue;
            wl_rec[r].n = -1;           /* used */
            wl_i = r + 1;
            if (wrapped) { wall_native(X, Y, n, plain); RET(plain ? 8 : 12); return; }
            goto drawn;
        }
    }
drawn:
    orig();
}
void N_wall(void) { wall("N_wall", 0); }
void N_wall_half(void) { wall("N_wall_half", 0); }
void N_wall_plain(void) { wall("N_wall_plain", 1); }

/* Projection (430dc8: x and y, 430e3c: y only; wrapped): x = X << (8+k) / z
   + 160 n, y = h << (8+k) / z + 100 n into 16-bit words.  A point right
   beside the camera lands far off-screen; at N x it no longer fits and
   wrapped to the other side - a wall then looked back-facing and was
   dropped (sky through near walls).  The N x pass keeps it at +-32767; the
   wall and floor code above takes the real value from the game's pass. */
static s16 clamp16(s32 v) { return (s16)(v > 32767 ? 32767 : v < -32767 ? -32767 : v); }
static void proj(const char *name, int xy)
{
    if (rt_hr_n <= 1) { rt_wrap_orig(name, NULL)(); return; }
    u32 src = cpu.r[R_EAX], dst = cpu.r[R_EBX], cam = RD32(cpu.r[R_ESP] + 4);
    int sh = 8 + (int)rt_hr_k, n = (int)rt_hr_n;
    s32 h = (s32)((u32)((s32)(s16)cpu.r[R_EDX] - (s32)RD32(cam + 8)) << sh);
    u32 c = cpu.r[R_ECX];
    for (;;) {
        u32 a = c;
        c--;
        if ((s16)a <= 0) break;
        s32 z = (s16)RD16(src + 2);
        if (z < 12) z = 12;
        if (xy) WR16(dst, (u16)clamp16((s32)((u32)(s32)(s16)RD16(src) << sh) / z + 160 * n));
        WR16(dst + 2, (u16)clamp16(h / z + 100 * n));
        src += 4; dst += 4;
    }
    cpu.r[R_EAX] = c + 1; cpu.r[R_ECX] = c;
    RET(4);
}
void N_proj_xy(void) { proj("N_proj_xy", 1); }
void N_proj_y(void) { proj("N_proj_y", 0); }

/* 440e0c (wrapped): the 3D frame */
void N_render3d(void)
{
    void (*orig)(void) = rt_wrap_orig("N_render3d", NULL);
    int n = want_scale();
    if (n <= 1) { orig(); return; }
    if (!snap0) { snap0 = malloc(DATA_HI - DATA_LO); snap1 = malloc(DATA_HI - DATA_LO); }
    u32 pre[8];
    memcpy(pre, cpu.r, sizeof pre);
    u32 ret = RD32(cpu.r[R_ESP]);
    memcpy(snap0, MEM + DATA_LO, DATA_HI - DATA_LO);
    fp_mode = 1; fp_n = 0; wl_n = 0;
    u64 pf0 = pf_now();
    orig();                                         /* the game's own pass */
    u64 pf1 = pf_now();
    hr_prof[PF_PASS1] += pf1 - pf0;
    fp_mode = 0;
    u32 post[8];
    memcpy(post, cpu.r, sizeof post);
    memcpy(snap1, MEM + DATA_LO, DATA_HI - DATA_LO);

    if (hr_n != n || !hr_pix) {
        hr_n = n; hr_w = 320 * n; hr_h = 200 * n;
        free(hr_pix); hr_pix = calloc((size_t)hr_w * hr_h, 1);
        free(hr_mask); hr_mask = calloc((size_t)hr_w * hr_h, 1);
    }
    memcpy(MEM + DATA_LO, snap0, DATA_HI - DATA_LO);  /* as before the game's pass */
    memcpy(cpu.r, pre, sizeof pre);
    WR32(cpu.r[R_ESP], ret);
    rt_hr_n = (u32)n; rt_hr_k = n == 8 ? 3 : n == 4 ? 2 : 1; rt_hr_rowtab = HR_ROWTAB; rt_hr_rtab = HR_RTAB;
    build_rowtab(n);
    build_rtab();
    scale_window(n);
    WR32(G_BUF, HR_GUEST);
    rt_irq_hold++;
    fp_mode = 2; fp_i = 0; wl_i = 0;
    orig();                                         /* the N x pass */
    fp_mode = 0;
    {   /* QU_HRSLOW=<ms>: make the N x pass that much slower (testing: a slow CPU) */
        static int slow = -1;
        if (slow < 0) { const char *e = getenv(ENV("HRSLOW")); slow = e ? atoi(e) : 0; }
        if (slow > 0) { u64 t = pf_now() + ({ LARGE_INTEGER q; QueryPerformanceFrequency(&q); (u64)q.QuadPart; }) * slow / 1000; while (pf_now() < t) {} }
    }
    {
        u64 pf2 = pf_now();
        static u64 last, frames, freq;
        static int on = -1;
        if (on < 0) { on = hr_prof_on = getenv(ENV("PROF")) != NULL; LARGE_INTEGER f; QueryPerformanceFrequency(&f); freq = (u64)f.QuadPart; }
        hr_prof[PF_PASSN] += pf2 - pf1;
        frames++;
        if (!last) { last = pf2; memset(hr_prof, 0, sizeof hr_prof); frames = 0; }
        else if (on && pf2 - last >= 2 * freq) {
            double k = 1000.0 / (double)freq / (double)frames, tot = (double)(pf2 - last) * k;
            double p1 = hr_prof[PF_PASS1] * k, pn = hr_prof[PF_PASSN] * k, dr = hr_prof[PF_DRAW] * k,
                   co = hr_prof[PF_COMPOSE] * k, pr = hr_prof[PF_PRESENT] * k, wa = hr_prof[PF_WAIT] * k;
            rt_log("prof %dx: %.1f fps, frame %.2f ms = 1x pass %.2f + %dx pass %.2f (pixel drawing %.2f, game code %.2f) + compose %.2f + present %.2f + cap wait %.2f + other %.2f\n",
                   n, 1000.0 / tot, tot, p1, n, pn, dr, pn - dr, co, pr - co, wa, tot - p1 - pn - pr - wa);
            memset(hr_prof, 0, sizeof hr_prof); frames = 0; last = pf2;
        }
    }
    rt_irq_hold--;
    rt_hr_n = 1; rt_hr_k = 0; rt_hr_rowtab = QA(0x4a87e8u); rt_hr_rtab = QA(0x49d500u);
    memcpy(MEM + DATA_LO, snap1, DATA_HI - DATA_LO);  /* back to after the game's pass */
    memcpy(cpu.r, post, sizeof post);
    hr_frame = ++frame_no;
    {   /* QU_HRSHOT=<ms>: save the N x layer to shots/hr_NNNN.bmp (testing) */
        static int ms = -1; static u32 next, k;
        if (ms < 0) { const char *e = getenv(ENV("HRSHOT")); ms = e ? atoi(e) : 0; }
        if (ms > 0 && GetTickCount() >= next) {
            extern u8 vga_pal[768];
            char fn[64];
            next = GetTickCount() + ms;
            CreateDirectoryA("shots", NULL);
            snprintf(fn, sizeof fn, "shots/hr_%04u.bmp", k++);
            FILE *f = fopen(fn, "wb");
            if (f) {
                int rs = (hr_w * 3 + 3) & ~3;
                u32 sz = 54 + (u32)rs * hr_h;
                u8 hd[54] = {'B', 'M'};
                memcpy(hd + 2, &sz, 4); hd[10] = 54; hd[14] = 40;
                memcpy(hd + 18, &hr_w, 4); memcpy(hd + 22, &hr_h, 4);
                hd[26] = 1; hd[28] = 24;
                fwrite(hd, 1, 54, f);
                u8 *row = calloc(rs, 1);
                for (int y = hr_h - 1; y >= 0; y--) {
                    for (int x = 0; x < hr_w; x++) {
                        const u8 *c = vga_pal + hr_pix[y * hr_w + x] * 3;
                        row[x * 3] = (u8)(c[2] << 2); row[x * 3 + 1] = (u8)(c[1] << 2); row[x * 3 + 2] = (u8)(c[0] << 2);
                    }
                    fwrite(row, 1, rs, f);
                }
                free(row);
                fclose(f);
            }
            /* the game's own 320x200 3D buffer of the same frame (planar) */
            snprintf(fn, sizeof fn, "shots/lo_%04u.bmp", k - 1);
            f = fopen(fn, "wb");
            if (f) {
                int w = 320, h = 200, rs = w * 3;
                u32 sz = 54 + (u32)rs * h, buf = RD32(G_BUF);
                u8 hd[54] = {'B', 'M'};
                memcpy(hd + 2, &sz, 4); hd[10] = 54; hd[14] = 40;
                memcpy(hd + 18, &w, 4); memcpy(hd + 22, &h, 4);
                hd[26] = 1; hd[28] = 24;
                fwrite(hd, 1, 54, f);
                u8 row[960];
                for (int y = h - 1; y >= 0; y--) {
                    for (int x = 0; x < w; x++) {
                        const u8 *c = vga_pal + RD8(buf + (x & 3) * 16000 + y * 80 + (x >> 2)) * 3;
                        row[x * 3] = (u8)(c[2] << 2); row[x * 3 + 1] = (u8)(c[1] << 2); row[x * 3 + 2] = (u8)(c[0] << 2);
                    }
                    fwrite(row, 1, rs, f);
                }
                fclose(f);
            }
        }
    }
}

/* 43932c (wrapped): the sky panorama (eax = 1: half detail, edx = buffer).
   N x: drawn natively, the panorama picture scaled up. */
void N_sky(void)
{
    {   static int nl;
        if (getenv(ENV("SKYLOG")) && nl++ < 6)
            rt_log("sky n=%u eax=%x edx=%08x ymin=%d ymax=%d 493488=%08x level=%d on=%d ang=%08x\n", rt_hr_n, cpu.r[R_EAX], cpu.r[R_EDX],
                   (s16)RD16(QA(0x488cbeu)), (s16)RD16(QA(0x488cc0u)), RD32(QA(0x493488u)), (s16)RD16(QA(0x49391au)), RD8(QA(0x4897aau) + (s16)RD16(QA(0x49391au))), RD32(QA(0x49387au)));
    }
    if (rt_hr_n <= 1) { rt_wrap_orig("N_sky", NULL)(); return; }
    u64 pf0 = pf_now();
    int n = (int)rt_hr_n;
    int ymin = (s16)RD16(QA(0x488cbeu)), ymax = (s16)RD16(QA(0x488cc0u));   /* already N x */
    u8 color = RD8(QA(0x493953u));
    int level = (s16)RD16(QA(0x49391au));
    if (ymin < 0) ymin = 0;
    if (ymax > hr_h) ymax = hr_h;
    if (!RD8(QA(0x4897aau) + level)) {
        for (int y = ymin; y < ymax; y++) memset(hr_pix + y * hr_w, color, hr_w);
        hr_prof[PF_DRAW] += pf_now() - pf0;
        RET(0);
        return;
    }
    u32 sky = RD32(QA(0x493358u));
    int sh = (s32)RD32(QA(0x493488u)) >> 2;
    if (sh < 0) sh = 0;
    int ang = ((s32)RD32(QA(0x49387au)) >> 16) & 0xfff0;
    int s = (6000 - ang / 18) % 80;
    if (s < 0) s += 80;
    int ymin1 = ymin / n;
    int horizon = 100 * n;
    for (int y = ymin; y < ymax; y++) {
        u8 *d = hr_pix + y * hr_w;
        int i = y / n - ymin1;
        if (y < horizon && i < (100 - ymin1) - sh) {
            u32 row = sky + (u32)(ymin1 + sh + i) * 80;
            for (int x = 0; x < hr_w; x++) {
                int xs = (x / n + 4 * s) % 320;
                d[x] = RD8(row + (xs & 3) * 8000 + (xs >> 2));   /* the panorama: 100 rows, planes 8000 apart */
            }
        } else memset(d, color, hr_w);
    }
    hr_prof[PF_DRAW] += pf_now() - pf0;
    RET(0);
}

/* 4390f0 / 4391f4 (wrapped): the 3D buffer through the dashboard window into
   the page being drawn - note which page bytes are 3D */
static void vcopy(const char *name)
{
    if (!cap) cap = malloc(4 * 65536);
    memset(cap, 0, 4 * 65536);
    vga_capture = cap;
    rt_wrap_orig(name, NULL)();
    vga_capture = NULL;
    /* what the copy wrote: the N x picture is shown only where the page
       still holds it (a menu or message drawn over the page later hides it) */
    cap_page = RD32(QA(0x48a040u)) - 0xa0000u;
    cap_frame = frame_no;
    int k = sl[0].valid && sl[0].page == cap_page ? 0 : sl[1].valid && sl[1].page == cap_page ? 1
          : !sl[0].valid ? 0 : !sl[1].valid ? 1 : sl[0].age < sl[1].age ? 0 : 1;
    sl[k].valid = 0;
    if (hr_pix && hr_n > 1 && hr_n == want_scale() && cap_frame == hr_frame) {
        if (!sl[k].cap) { sl[k].cap = malloc(4 * 65536); sl[k].capv = malloc(4 * 65536); }
        if (sl[k].n != hr_n || !sl[k].pix) { free(sl[k].pix); sl[k].pix = malloc((size_t)hr_w * hr_h); sl[k].n = hr_n; }
        memcpy(sl[k].cap, cap, 4 * 65536);
        for (int p = 0; p < 4; p++) memcpy(sl[k].capv + p * 65536, vga_planes[p], 65536);
        memcpy(sl[k].pix, hr_pix, (size_t)hr_w * hr_h);
        sl[k].page = cap_page; sl[k].age = ++sl_age; sl[k].valid = 1;
    }
    if (getenv(ENV("CAPLOG"))) {
        static int nl;
        int c = 0;
        for (int i = 0; i < 4 * 65536; i++) c += cap[i];
        if (nl++ < 8) rt_log("vcopy %s: %d bytes, page %05x, frame %u\n", name, c, cap_page, frame_no);
    }
}
void N_vcopy_full(void) { vcopy("N_vcopy_full"); }
void N_vcopy_half(void) { vcopy("N_vcopy_half"); }

/* presenter: the N x layer and where it shows (video.c) */
static int hires3d_frame_(const u8 **pix, const u8 **mask, int *w, int *h);
int hires3d_frame(const u8 **pix, const u8 **mask, int *w, int *h)
{
    u64 t0 = pf_now();
    int r = hires3d_frame_(pix, mask, w, h);
    hr_prof[PF_COMPOSE] += pf_now() - t0;
    return r;
}

static int hires3d_frame_(const u8 **pix, const u8 **mask, int *w, int *h)
{
    extern int modex_display(u32 *start, int *split);
    u32 start;
    int split;
    static u32 st[4], st_t;
    static int stat_on = -1;
    if (stat_on < 0) stat_on = getenv(ENV("HRSTAT")) != NULL;
    if (stat_on && GetTickCount() - st_t >= 2000) {
        rt_log("hrstat: shown %u, no capture or covered %u, other frame %u, other page %u\n", st[0], st[1], st[2], st[3]);
        memset(st, 0, sizeof st); st_t = GetTickCount();
    }
    if (want_scale() <= 1 || !hr_pix || hr_n != want_scale()) return 0;
    if (!modex_display(&start, &split)) { if (stat_on) rt_log("hrstat: no display\n"); st[1]++; return 0; }
    int k = sl[0].valid && (sl[0].page & 0xffff) == start ? 0 : sl[1].valid && (sl[1].page & 0xffff) == start ? 1 : -1;
    if (k < 0 || sl[k].n != hr_n) {
        st[!sl[0].valid && !sl[1].valid ? 2 : 3]++;
        return 0;
    }
    const u8 *cap = sl[k].cap, *capv = sl[k].capv, *hr_show = sl[k].pix;
    int rows = split >= 0 ? split : 200;
    int n = hr_n;
    {   /* the page must still show the copied 3D view: a menu or another
           screen drawn on it since then means the N x picture is stale */
        u32 marked = 0, kept = 0;
        for (int y = 0; y < rows; y++)
            for (int x = 0; x < 320; x++) {
                u32 i = (u32)(x & 3) * 65536 + ((start + (u32)y * 80 + (x >> 2)) & 0xffff);
                if (cap[i]) { marked++; kept += vga_planes[x & 3][i & 0xffff] == capv[i]; }
            }
        if (!marked || kept * 2 < marked) {
            if (stat_on) rt_log("hrstat: covered: marked %u kept %u start %05x\n", marked, kept, start);
            st[1]++; return 0; }
    }
    st[0]++;
    memset(hr_mask, 0, (size_t)hr_w * hr_h);
    for (int y = 0; y < rows; y++) {
        u8 m[320];
        int any = 0;
        for (int x = 0; x < 320; x++) {
            u32 o = (start + (u32)y * 80 + (x >> 2)) & 0xffff;
            u32 i = (u32)(x & 3) * 65536 + o;
            m[x] = cap[i] && vga_planes[x & 3][o] == capv[i];
            any |= m[x];
        }
        if (!any) continue;
        for (int yy = 0; yy < n; yy++) {
            u8 *d = hr_mask + (y * n + yy) * hr_w;
            for (int x = 0; x < 320; x++) if (m[x]) memset(d + x * n, 1, n);
        }
    }
    *pix = hr_show; *mask = hr_mask; *w = hr_w; *h = hr_h;
    {   /* QU_HRCOMP=<ms>: save the composite (N x 3D in the window, the rest
           the 320x200 picture) to shots/comp_NNNN.bmp (testing) */
        static int ms = -1; static u32 next, k;
        if (ms < 0) { const char *e = getenv(ENV("HRCOMP")); ms = e ? atoi(e) : 0; }
        if (ms > 0 && GetTickCount() >= next) {
            extern u8 vga_pal[768];
            extern const u8 *modex_picture(void);
            const u8 *lo = modex_picture();
            char fn[64];
            next = GetTickCount() + ms;
            CreateDirectoryA("shots", NULL);
            snprintf(fn, sizeof fn, "shots/comp_%04u.bmp", k++);
            FILE *f = fopen(fn, "wb");
            if (f && lo) {
                int rs = hr_w * 3;
                u32 sz = 54 + (u32)rs * hr_h;
                u8 hd[54] = {'B', 'M'};
                memcpy(hd + 2, &sz, 4); hd[10] = 54; hd[14] = 40;
                memcpy(hd + 18, &hr_w, 4); memcpy(hd + 22, &hr_h, 4);
                hd[26] = 1; hd[28] = 24;
                fwrite(hd, 1, 54, f);
                u8 *row = malloc(rs);
                for (int y = hr_h - 1; y >= 0; y--) {
                    for (int x = 0; x < hr_w; x++) {
                        u8 i = hr_mask[y * hr_w + x] ? hr_show[y * hr_w + x] : lo[(y / n) * 320 + x / n];
                        const u8 *c = vga_pal + i * 3;
                        row[x * 3] = (u8)(c[2] << 2); row[x * 3 + 1] = (u8)(c[1] << 2); row[x * 3 + 2] = (u8)(c[0] << 2);
                    }
                    fwrite(row, 1, rs, f);
                }
                free(row);
            }
            if (f) fclose(f);
        }
    }
    return 1;
}


/* Scaled objects (43d0a0 -> [4932c0], with holes 43cfdc -> [4932e4],
   wrapped): fences, building fronts, posts.  Their screen size is
   scale * texture size >> 8, kept in a 16-bit word; right beside the camera
   it passes 32767 at N x, wraps negative and the object is not drawn (or
   only partly).  In the N x pass such an object is set up here with 32-bit
   sizes and handed to the same column routine. */
static void obj(const char *name, u32 drawer)
{
    if (fp_mode == 2) {
        u32 sp = cpu.r[R_ESP];
        s32 y = (s32)RD32(sp + 4), scale = (s32)RD32(sp + 8), row = (s32)RD32(sp + 12);
        u32 base = cpu.r[R_EAX], e = base + 1 + cpu.r[R_EBX] * 4;
        s32 da = RD8(e + 1), db = RD8(e);
        s32 wa = (s32)((u32)scale * (u32)da) >> 8, wb = (s32)((u32)scale * (u32)db) >> 8;
        if (wa > 32767 || wb > 32767 || wa < -32768 || wb < -32768) {
            u32 shade = (s8)RD8(QA(0x493954u)) < 0 ? RD32(QA(0x493ae0u))
                      : RD32(QA(0x4929a0u) + (u32)((s32)RD32(QA(0x493951u)) >> 24) * 4);
            WR32(QA(0x493b20u), shade + ((u32)row << 8));
            u32 tex = base + RD16(e + 2);
            s32 x = (s32)cpu.r[R_ECX] - (wa >> 1);
            y -= wb >> 1;
            u32 keep[3] = {cpu.r[R_ESI], cpu.r[R_EDI], cpu.r[R_EBP]};
            cpu.r[R_ESP] -= 16;
            WR32(cpu.r[R_ESP], (u32)x); WR32(cpu.r[R_ESP] + 4, (u32)y);
            WR32(cpu.r[R_ESP] + 8, (u32)wa); WR32(cpu.r[R_ESP] + 12, (u32)wb);
            cpu.r[R_ESP] -= 4;
            WR32(cpu.r[R_ESP], 0);                  /* return address (the callee pops it and its 4 arguments) */
            cpu.r[R_EAX] = tex; cpu.r[R_EBX] = (u32)db; cpu.r[R_ECX] = (u32)da;
            rt_call(RD32(drawer), 0);
            cpu.r[R_ESI] = keep[0]; cpu.r[R_EDI] = keep[1]; cpu.r[R_EBP] = keep[2];
            RET(12);
            return;
        }
    }
    rt_wrap_orig(name, NULL)();
}
void N_obj_a(void) { obj("N_obj_a", QA(0x4932c0u)); }
void N_obj_b(void) { obj("N_obj_b", QA(0x4932e4u)); }
