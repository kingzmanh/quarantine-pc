/* English -> French SKIPIT.EXE addresses for the natives (see qaddr.h). */
#include "rt.h"
#include "qaddr.h"

int rt_game_ver;

static const u32 tab[][2] = {
#include "addrmap.inc"
};

u32 qa_fr(u32 en)
{
    int lo = 0, hi = (int)(sizeof tab / sizeof tab[0]) - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (tab[m][0] == en) return tab[m][1];
        if (tab[m][0] < en) lo = m + 1; else hi = m - 1;
    }
    rt_fatal("French build: no address for %08x (tools/gen_maps.py)", en);
    return en;
}
