// t5_stats.cpp -- T5Jool 0.14: play statistics for the launcher's home.
//
// Kept in <fs_homepath>/stats.txt, one record per line:
//   playtime<TAB>seconds          time in a running map, every mode
//   kills<TAB>count               enemies killed by the local player (AI in Campaign and Zombies, players in MP)
//   map<TAB>name<TAB>seconds<TAB>best Zombies round (0 outside Zombies)
// Everything is counted on the server thread (G_RunFrame, Actor_Die, player_die) and written every 30 seconds
// of play and at each map change; the launcher only reads the file.
#include "t5_stats.h"

#include <clientscript/cscr_compiler.h>
#include <clientscript/cscr_main.h>
#include <clientscript/cscr_stringlist.h>
#include <clientscript/cscr_variable.h>
#include <clientscript/cscr_animtree.h>
#include <game_mp/g_main_mp.h>
#include <universal/com_files.h>
#include <universal/dvar.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

namespace
{
struct MapStats
{
    long long ms = 0;
    int bestRound = 0;
};

std::mutex g_lock;
bool g_loaded;
long long g_playMs;
long long g_kills;
std::map<std::string, MapStats> g_maps;
std::string g_map;
int g_lastLevelTime = -1;
int g_msSinceSave;
int g_msSinceRound;

std::string FilePath()
{
    const char *home = fs_homepath && fs_homepath->current.string ? fs_homepath->current.string : ".";
    return std::string(home) + "/stats.txt";
}

void Load()
{
    if (g_loaded)
        return;
    g_loaded = true;
    FILE *f = fopen(FilePath().c_str(), "r");
    if (!f)
        return;
    char line[512];
    while (fgets(line, sizeof(line), f))
    {
        char name[256] = "";
        long long a = 0;
        int b = 0;
        if (sscanf(line, "playtime\t%lld", &a) == 1)
            g_playMs = a * 1000;
        else if (sscanf(line, "kills\t%lld", &a) == 1)
            g_kills = a;
        else if (sscanf(line, "map\t%255[^\t]\t%lld\t%d", name, &a, &b) >= 2)
        {
            g_maps[name].ms = a * 1000;
            g_maps[name].bestRound = b;
        }
    }
    fclose(f);
}

void Save()
{
    const std::string path = FilePath(), tmp = path + ".tmp";
    FILE *f = fopen(tmp.c_str(), "w");
    if (!f)
        return;
    fprintf(f, "playtime\t%lld\n", g_playMs / 1000);
    fprintf(f, "kills\t%lld\n", g_kills);
    for (const auto &m : g_maps)
        fprintf(f, "map\t%s\t%lld\t%d\n", m.first.c_str(), m.second.ms / 1000, m.second.bestRound);
    fclose(f);
    rename(tmp.c_str(), path.c_str());
}

// level.round_number of the Zombies scripts, or 0
int ZombiesRound()
{
    // script object fields are named by canonical string, not by the string id
    const unsigned str = SL_FindString("round_number", SCRIPTINSTANCE_SERVER);
    const unsigned name = str ? gScrCompilePub[SCRIPTINSTANCE_SERVER].canonicalStrings[str] : 0;
    if (!name)
        return 0;
    const unsigned id = FindVariable(SCRIPTINSTANCE_SERVER, gScrVarPub[SCRIPTINSTANCE_SERVER].levelId, name);
    if (!id)
        return 0;
    VariableValue v = Scr_EvalVariable(SCRIPTINSTANCE_SERVER, id);
    return v.type == VAR_INTEGER && v.u.intValue > 0 && v.u.intValue < 10000 ? v.u.intValue : 0;
}
} // namespace

void T5_StatsServerFrame(int levelTime)
{
    std::lock_guard<std::mutex> lock(g_lock);
    Load();
    const char *mapname = sv_mapname && sv_mapname->current.string ? sv_mapname->current.string : "";
    if (!*mapname || !strcmp(mapname, "frontend"))
    {
        g_lastLevelTime = -1;
        return;
    }
    if (g_map != mapname)
    {
        if (!g_map.empty())
            Save();
        g_map = mapname;
        g_lastLevelTime = -1;
    }
    if (g_lastLevelTime >= 0 && levelTime > g_lastLevelTime && levelTime - g_lastLevelTime < 1000)
    {
        const int dt = levelTime - g_lastLevelTime;
        g_playMs += dt;
        g_maps[g_map].ms += dt;
        g_msSinceSave += dt;
        g_msSinceRound += dt;
    }
    g_lastLevelTime = levelTime;
    if (g_msSinceRound >= 2000 && !strncmp(mapname, "zombie_", 7))
    {
        g_msSinceRound = 0;
        const int round = ZombiesRound();
        if (round > g_maps[g_map].bestRound)
            g_maps[g_map].bestRound = round;
    }
    if (g_msSinceSave >= 30000)
    {
        g_msSinceSave = 0;
        Save();
    }
}

void T5_StatsKill()
{
    std::lock_guard<std::mutex> lock(g_lock);
    Load();
    ++g_kills;
}
