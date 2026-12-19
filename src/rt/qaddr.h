/* Quarantine ships in two builds of its game program (SKIPIT.EXE): the
 * English and the French CD.  Same code, relinked, so every address moves.
 * The natives are written with the English addresses; QA() gives the
 * running build's one (tools/gen_maps.py -> src/game/addrmap.inc, verified
 * against the French program's bytes and its references). */
#pragma once
#include "rt.h"

extern int rt_game_ver;          /* 0 English SKIPIT, 1 French SKIPITFR */
u32 qa_fr(u32 en);
#define QA(en) (rt_game_ver ? qa_fr(en) : (u32)(en))
