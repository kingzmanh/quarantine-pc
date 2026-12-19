/* What is particular to this game.  The runtime (src/rt) calls these hooks.
 *
 * game_main is the launcher.  A game that is one DOS program just runs it;
 * a game with a DOS launcher (a menu program, a batch file, MCP.EXE in
 * Alien Odyssey) gets that launcher rewritten here: rt_run_program(name,
 * args) runs one program on fresh guest memory and returns its exit code. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "rt.h"

/* QVIDAUD.BAT, the CD install's "game with intro sequences":
 *     D:  DUKDOS BQUAR1DK.AVI     (intro)
 *     C:  skipit %1               (the game)
 *     D:  DUKDOS BQUAR2DK.AVI     (after the game)
 * The videos run on DUKDOSNA (the Duck player without sound card drivers);
 * movie.c paces them and plays their soundtrack.
 * --state: 1 all (default), 2 no intro, 3 game only, 4 the videos only.
 * Settings: Intro=0 skips the videos (Esc skips one while it plays). */
static void movie(const char *avi)
{
    extern void movie_start(const char *), movie_stop(void);
    char g[64];
    snprintf(g, sizeof g, "D:\\%s", avi);
    movie_start(g);
    rt_run_program("DUKDOSNA", avi);
    movie_stop();
}

/* which build of the game is installed: the French CD's SKIPIT.EXE is a
   different (relinked) program, converted separately as SKIPITFR */
static const char *game_program(void)
{
    char p[700];
    WIN32_FILE_ATTRIBUTE_DATA a;
    snprintf(p, sizeof p, "%s\\cd\\SKIPIT.EXE", rt_root);
    if (GetFileAttributesExA(p, GetFileExInfoStandard, &a) && a.nFileSizeLow == 576505) return "SKIPITFR";
    return "SKIPIT";
}

void game_main(int state)
{
    extern int opt_intro;
    int videos = opt_intro || state == 4;
    if (videos && state != 2 && state != 3) movie("BQUAR1DK.AVI");
    if (state != 4) rt_run_program(game_program(), "");
    if (videos && state != 3) movie("BQUAR2DK.AVI");
}

/* a program is about to start on fresh memory: reset library state */
void game_program_start(const char *name)
{
    extern int rt_game_ver;
    rt_game_ver = !strcmp(name, "SKIPITFR");     /* before anything uses QA() */
    { extern void modex_reset(void); modex_reset(); }
#if HAVE_AIL || HAVE_SOS
    sound_reset();
#endif
#if HAVE_HIRES3D
    { extern void hires3d_reset(void); hires3d_reset(); }
#endif
#if HAVE_HDTEXT
    hdtext_reset();
#endif
}

const char *game_controls_text(void)
{
    return "Quarantine - controls (as on DOS, from the reference card)\n\n"
           "Up / Down\taccelerate / brake\n"
           "Left / Right\tturn\n"
           "Z\tboost hover coils (jump)\n"
           "N\tturbo speed boost\n"
           "Space\tfire forward guns (uzi in side view)\n"
           "Ctrl\tfire special weapon\n"
           "Alt\tcycle special weapons\n"
           "Enter\thorn\n"
           "T\tnext target (multiple-target missions)\n"
           "E\teject passenger / package, cancel fare\n"
           "F1 / F2 / F3\tlook left / forward / right\n"
           "M\tmap\n"
           "P\tpause      F10  curse words\n\n"
           "PC: Alt+Enter switches fullscreen; in a window the menu bar has the video options.\n"
           "Esc skips the intro video.  Copy protection: the answer is in the manual's table.";
}

const char *game_about_text(void)
{
    return GAME_TITLE " - PC Native\n\n"
           "The DOS game's code (GameTek / Imagexcel 1994) converted to native Windows code,\n"
           "running on a PC runtime that replaces DOS, the DOS extender, VGA Mode X,\n"
           "the HMI sound system and the CD drive (music tracks) with PC code.\n"
           "Intro videos: the Duck TrueMotion player's own decoder, sound by the PC.\n\n"
           "Fan preservation project - you need your own copy of the game.";
}

/* game items in the Input menu (ids from 2000) */
void game_menu_build(void *input_menu) { (void)input_menu; }
void game_menu_update(void *menu) { (void)menu; }
int game_menu_command(int id) { (void)id; return 0; }
