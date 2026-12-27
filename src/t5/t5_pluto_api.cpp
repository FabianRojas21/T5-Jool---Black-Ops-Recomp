// T5Jool: Plutonium T5 script functions and methods that the game itself does not have (see t5_pluto.h).
// Signatures and behaviour follow Plutonium's reference (plutonium.pw/docs/game-features/scripting/).
//
// Bots: addTestClient (the game's), isBot, botMovement, botAngles, botAction, botStop, botMeleeParams,
// botRemoteAngles and the *Override methods. A bot under custom control plays the usercmd those set, every
// server frame (SV_UpdateBots calls T5_Pluto_BotCmd).
// Pathfinding: generatePath, setIgnoredLinks, getNodeByNumber, and the pathnode methods getNodeNumber and
// getLinkedNodes.
// Scripting: typeOf, getStructKeys, structGet, structRemove, getField / setField / getFieldKeys, invokeBuiltin,
// builtinFunctionExists / builtinMethodExists, replaceBuiltinFunction / Method, getCallStack, getIdentifier.
// Dvars and players: enable / disable(All)DvarChangedNotify, getClientDvar, notifyOnPlayerCommand (and the "say"
// event), getShortVersion, getReportedMaxFps, cmdExec, say.
// Files under scriptdata/: fs_fopen, fs_fclose, fs_fcloseall, fs_read, fs_readline, fs_write, fs_writeline,
// fs_seek, fs_getseek, fs_length, fs_testfile, fs_remove, fs_listfiles.
// Random systems: registerRandomSystem, randomInt/IntRange/Float/FloatRangeSystem, randomSystemCurrent /
// Initial / Exists, randomSystems.
// No-ops, as on a server without them: cylinder, playRumbleOnPosition, playRumbleLoopOnPosition,
// stopAllRumbles.
#include "t5_pluto.h"

#include <bgame/bg_local.h>
#include <bgame/bg_mantle.h>
#include <bgame/bg_weapons_def.h>
#include <bgame/bg_weapons_ammo.h>
#include <bgame/bg_misc.h>
#include <client_mp/g_client_mp.h>
#include <client_mp/sv_client_mp.h>
#include <qcommon/cm_trace.h>
#include <server/sv_world.h>
#include <universal/com_math.h>
#include <clientscript/cscr_animtree.h>
#include <clientscript/cscr_compiler.h>
#include <clientscript/cscr_parser.h>
#include <clientscript/cscr_debugger.h>
#include <clientscript/cscr_main.h>
#include <clientscript/cscr_stringlist.h>
#include <clientscript/cscr_variable.h>
#include <clientscript/cscr_vm.h>
#include <game/g_bsp.h>
#include <game/pathnode.h>
#include <game_mp/g_cmds_mp.h>
#include <game_mp/g_main_mp.h>
#include <win32/win_shared.h>
#include <game_mp/g_spawn_mp.h>
#include <qcommon/common.h>
#include <server/server.h>
#include <server_mp/sv_main_mp.h>
#include <server/sv_game.h>
#include <qcommon/cmd.h>
#include <universal/dvar.h>
#include <t5jool_version.h>

#include <dirent.h>
#include <mutex>
#include <sys/stat.h>
#include <cstdio>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <queue>
#include <set>
#include <string>
#include <vector>
#include <unordered_map>

void __cdecl IncInParam(scriptInstance_t inst);
void T5_Scr_RunReplacement(scriptInstance_t inst, const char *pos, unsigned int selfObj);
void T5_Scr_NotifyObject(scriptInstance_t inst, unsigned int id, unsigned int stringValue, unsigned int paramcount);
extern void (*g_t5DvarChanged)(const char *name, const char *newValue, const char *oldValue, int latched);
int g_t5PlutoBuiltinReplaced;

namespace {
const scriptInstance_t kInst = SCRIPTINSTANCE_SERVER;

// ---------------------------------------------------------------------------------------------------------- bots
enum : unsigned {
    OV_MOVE = 1, OV_ANGLES = 2, OV_MELEE = 4, OV_REMOTE = 8, OV_WEAPON = 16, OV_AIM_FREEZE = 32, OV_MANTLE = 64,
};

struct BotState {
    bool custom;                 // botMovement & co: the script drives the bot entirely
    unsigned overrides;          // the *Override methods: they patch the bot AI's usercmd
    int forward, right;
    float angles[3];
    bool hasAngles;
    unsigned buttons[2];         // the buttons held (custom), or forced down (override)
    unsigned buttonsUp[2];       // override: forced up
    float meleeYaw;
    int meleeDist;
    int remotePitch, remoteYaw;
    int weapon;                  // override: 0 none, -1 current, else a weapon index
    float lastAngles[3];
};
BotState s_bots[64];

// T5Jool's own Zombies bot (Jool Menu > Zombies > Add bot): the engine plays it, no script needed.
struct NativeBot {
    bool on = false;
    std::vector<int> path;       // path nodes to the goal
    size_t step = 0;
    float pathGoal[3] = {};
    int repathAt = 0;
    int target = -1;             // the zombie it shoots at
    int nextScan = 0;
    int lastSeen = 0;            // last time it had a target
    float aim[2] = {};           // pitch, yaw: turned toward the target a little each frame
    bool aimInit = false;
    float checkPos[3] = {};      // stuck check
    int checkAt = 0;
    int unstickUntil = 0, strafe = 1;
    int lastTime = 0;
    unsigned frame = 0;
    int meleeAt = 0, reloadAt = 0;
    const char *doing = "idle";
    float hostDist = 0.0f;       // distance to the player it follows
    int fireSince = 0;           // first fire press without a shot since, for the weapon report
    int fireClip = -1;
    int reportAt = 0;
    // buying (wall weapons, perks, the box)
    int buyEnt = -1, buyKind = 0, buyCost = 0;
    int buyStart = 0, buyScore = 0, boxTakeUntil = 0;
    int buyPickedAt = 0;                // when it set off for the purchase (gives up if it never gets there)
    int nextBuyScan = 0;
    std::map<int, int> buyTriedUntil;   // trigger -> no new try before this time
    std::set<std::string> perks;        // perks it bought
    float targetDist = 0.0f, aimErr = 0.0f;
};
NativeBot s_native[64];

int Clamp8(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }

client_t *BotClient(scr_entref_t entref)
{
    if (entref.classnum != 0 || entref.entnum >= (unsigned)com_maxclients->current.integer)
        Scr_ObjectError("not a player", kInst);
    client_t *cl = &svs.clients[entref.entnum];
    if (cl->header.state < CS_CONNECTED || !g_entities[entref.entnum].client)
        Scr_ObjectError("not a player", kInst);
    if (!cl->bIsTestClient)
        Scr_ObjectError("player is not a bot", kInst);
    return cl;
}

BotState &Bot(scr_entref_t entref)
{
    BotClient(entref);
    return s_bots[entref.entnum];
}

// The usercmd button bit of each input name botAction knows (cl_input_mp.cpp: CL_UpdateCmdButton and the stance
// and sprint code). -1: no bit of its own (stand: lets go of crouch and prone).
struct Input { const char *name; int bit, bit2, count; };
const Input kInputs[] = {
    { "attack", 0 }, { "sprint", 1 }, { "melee", 2 }, { "activate", 3 }, { "reload", 4 }, { "usereload", 5 },
    { "leanleft", 6 }, { "leanright", 7 }, { "prone", 8 }, { "crouch", 9 }, { "gostand", 10 }, { "ads", 11 },
    { "holdbreath", 13 }, { "frag", 14 }, { "smoke", 15 }, { "gas", 19, -1, 3 }, { "reverse", 22 },
    { "handbreak", 23 }, { "throw", 24 }, { "speed_throw", 11, 24 }, { "switchseat", 28 },
    { "actionslot 1", 30 }, { "actionslot 2", 31 }, { "actionslot 3", 32 }, { "actionslot 4", 33 },
    { "vehicleattack", 34 }, { "vehicleattacksecond", 35 }, { "vehiclemoveup", 36 }, { "vehiclemovedown", 37 },
    { "jam", 38 }, { "vehiclespecialability", 39 }, { "vehiclefirepickup", 40 }, { "vehicleswappickup", 41 },
    { "vehicledropdeployable", 42 }, { "vehicleboost", 43 }, { "dtp", 44 }, { "stand", -1 }, { "all", -2 },
    // other names scripts use for the same inputs
    { "fire", 0 }, { "use", 3 }, { "gocrouch", 9 }, { "goprone", 8 }, { "remote", 11 }, { "breath_sprint", 1 },
};

void SetBits(unsigned *b, const Input &in, bool on)
{
    auto set = [&](int bit) {
        if (bit < 0) return;
        // usercmd button bits count from the top bit of each word (bitarray::setBit: 0x80000000 >> pos);
        // 1u << pos pressed other buttons, so a script bot's "fire" never fired
        if (on) b[bit >> 5] |= 0x80000000u >> (bit & 31); else b[bit >> 5] &= ~(0x80000000u >> (bit & 31));
    };
    if (in.bit == -2) {
        b[0] = b[1] = on ? ~0u : 0u;
        return;
    }
    if (in.bit == -1) {                       // stand: up from crouch and prone
        b[0] &= ~((0x80000000u >> 8) | (0x80000000u >> 9));
        return;
    }
    for (int i = 0; i < (in.count ? in.count : 1); ++i)
        set(in.bit + i);
    set(in.bit2 ? in.bit2 : -1);
}

// "+attack" / "-attack" (and "~attack" for the overrides): the input and its prefix.
const Input *ParseAction(char *prefix, bool allowTilde)
{
    if (Scr_GetNumParam(kInst) < 1 || Scr_GetType(0, kInst) != VAR_STRING)
        Scr_ParamError(0, "an action string is required", kInst);
    const char *s = Scr_GetString(0, kInst);
    *prefix = s[0];
    if (!(s[0] == '+' || s[0] == '-' || (allowTilde && s[0] == '~')))
        Scr_ParamError(0, va("action \"%s\" must start with + or -", s), kInst);
    for (const Input &in : kInputs)
        if (!I_stricmp(s + 1, in.name))
            return &in;
    // Unknown names are ignored, as on Plutonium: bot scripts try several names per input ("+unk9"...)
    static std::set<std::string> s_warned;
    if (s_warned.size() < 64 && s_warned.insert(s + 1).second)
        Com_Printf(23, "[t5] botAction: \"%s\" is not an input T5Jool knows, ignored\n", s + 1);
    return nullptr;
}

void ScrIsBot(scr_entref_t entref)
{
    if (entref.classnum != 0 || entref.entnum >= (unsigned)com_maxclients->current.integer ||
        !g_entities[entref.entnum].client)
        Scr_ObjectError("not a player", kInst);
    Scr_AddInt(svs.clients[entref.entnum].bIsTestClient ? 1 : 0, kInst);
}

void ScrBotMovement(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    b.custom = true;
    b.forward = Clamp8(Scr_GetInt(0, kInst));
    b.right = Clamp8(Scr_GetInt(1, kInst));
}

void ScrBotAngles(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    b.custom = true;
    Scr_GetVector(0, b.angles, kInst);
    b.hasAngles = true;
    if (T5_Pluto_DebugSample(2))
        Com_Printf(23, "[t5] botAngles %.0f %.0f\n", b.angles[0], b.angles[1]);
}

void ScrBotAction(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    char prefix;
    if (Scr_GetNumParam(kInst) >= 1 && Scr_GetType(0, kInst) == VAR_STRING) {
        const char *name = Scr_GetString(0, kInst);
        if ((strstr(name, "fire") || strstr(name, "attack")) && name[0] == '+' && T5_Pluto_DebugSample(3))
            Com_Printf(23, "[t5] botAction %s\n", name);
    }
    const Input *in = ParseAction(&prefix, false);
    b.custom = true;
    if (in)
        SetBits(b.buttons, *in, prefix == '+');
}

void ScrBotStop(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    b.custom = true;
    b.forward = b.right = 0;
    b.buttons[0] = b.buttons[1] = 0;
    b.meleeYaw = 0.0f;
    b.meleeDist = 0;
    b.remotePitch = b.remoteYaw = 0;
}

void ScrBotMeleeParams(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    b.custom = true;
    b.meleeYaw = Scr_GetFloat(0, kInst);
    const int d = (int)Scr_GetFloat(1, kInst);
    b.meleeDist = d < 0 ? 0 : d > 255 ? 255 : d;
}

void ScrBotRemoteAngles(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    b.custom = true;
    b.remotePitch = Clamp8(Scr_GetInt(0, kInst));
    b.remoteYaw = Clamp8(Scr_GetInt(1, kInst));
}

// The *Override methods: fewer than two arguments, or an undefined second one, clears the override.
bool TwoArgs() { return Scr_GetNumParam(kInst) >= 2 && Scr_GetType(1, kInst) != VAR_UNDEFINED; }

void ScrBotMovementOverride(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    if (!TwoArgs()) { b.overrides &= ~OV_MOVE; return; }
    b.overrides |= OV_MOVE;
    b.forward = Clamp8(Scr_GetInt(0, kInst));
    b.right = Clamp8(Scr_GetInt(1, kInst));
}

void ScrBotRemoteAnglesOverride(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    if (!TwoArgs()) { b.overrides &= ~OV_REMOTE; return; }
    b.overrides |= OV_REMOTE;
    b.remotePitch = Clamp8(Scr_GetInt(0, kInst));
    b.remoteYaw = Clamp8(Scr_GetInt(1, kInst));
}

void ScrBotMeleeParamsOverride(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    if (!TwoArgs()) { b.overrides &= ~OV_MELEE; return; }
    b.overrides |= OV_MELEE;
    b.meleeYaw = Scr_GetFloat(0, kInst);
    const int d = (int)Scr_GetFloat(1, kInst);
    b.meleeDist = d < 0 ? 0 : d > 255 ? 255 : d;
}

void ScrBotButtonOverride(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    char prefix;
    const Input *in = ParseAction(&prefix, true);
    if (!in)
        return;
    SetBits(b.buttons, *in, prefix == '+');
    SetBits(b.buttonsUp, *in, prefix == '-');
}

void ScrBotAimOverride(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    b.overrides &= ~(OV_ANGLES | OV_AIM_FREEZE);
    if (Scr_GetNumParam(kInst) < 1)
        return;
    const int t = Scr_GetType(0, kInst);
    if (t == VAR_VECTOR) {
        Scr_GetVector(0, b.angles, kInst);
        b.overrides |= OV_ANGLES;
    } else if (t == VAR_INTEGER) {
        if (Scr_GetInt(0, kInst))
            b.overrides |= OV_AIM_FREEZE;
    } else if (t != VAR_UNDEFINED) {
        Scr_ParamError(0, "botaimoverride takes an integer or a vector", kInst);
    }
}

void ScrBotWeaponOverride(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    b.overrides &= ~OV_WEAPON;
    if (Scr_GetNumParam(kInst) < 1)
        return;
    const int t = Scr_GetType(0, kInst);
    if (t == VAR_INTEGER && Scr_GetInt(0, kInst)) {
        b.weapon = -1;
        b.overrides |= OV_WEAPON;
    } else if (t == VAR_STRING) {
        const int w = BG_GetWeaponIndexForName(Scr_GetString(0, kInst));
        if (w > 0) {
            b.weapon = w;
            b.overrides |= OV_WEAPON;
        }
    }
}

void ScrBotMantleOverride(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    const bool on = Scr_GetNumParam(kInst) >= 1 && Scr_GetType(0, kInst) == VAR_INTEGER && Scr_GetInt(0, kInst);
    if (on) b.overrides |= OV_MANTLE; else b.overrides &= ~OV_MANTLE;
}

void ScrBotClearOverride(scr_entref_t entref)
{
    BotState &b = Bot(entref);
    const bool freeze = Scr_GetNumParam(kInst) >= 1 && Scr_GetType(0, kInst) == VAR_INTEGER && Scr_GetInt(0, kInst);
    b.custom = false;
    b.overrides = 0;
    b.buttons[0] = b.buttons[1] = b.buttonsUp[0] = b.buttonsUp[1] = 0;
    if (freeze) {
        // keep the weapon and the last aim, nothing else moves
        b.overrides = OV_MOVE | OV_AIM_FREEZE | OV_REMOTE | OV_MELEE;
        b.buttonsUp[0] = b.buttonsUp[1] = ~0u;
        b.forward = b.right = 0;
        b.remotePitch = b.remoteYaw = 0;
        b.meleeYaw = 0.0f;
        b.meleeDist = 0;
    }
}

short AngleToShort(float a) { return (short)((int)(a * 65536.0f / 360.0f) & 0xFFFF); }

void SetCmdAngles(usercmd_s *cmd, const gclient_s *client, const float *angles)
{
    for (int i = 0; i < 3; ++i)
        cmd->angles[i] = AngleToShort(angles[i] - client->ps.delta_angles[i]);
}

// ----------------------------------------------------------------------------------------------------- pathnodes
std::map<int, std::set<int>> s_ignoredLinks;   // node -> destinations generatePath may not take

pathnode_t *Nodes() { return gameWorldCurrent ? gameWorldCurrent->path.nodes : nullptr; }
unsigned NodeCount() { return Nodes() ? g_path.actualNodeCount : 0; }

int NearestNode(const float *pos, float radius)
{
    const pathnode_t *nodes = Nodes();
    int best = -1;
    float bestD = radius * radius;
    for (unsigned i = 0; i < NodeCount(); ++i) {
        const float *o = nodes[i].constant.vOrigin;
        const float dx = o[0] - pos[0], dy = o[1] - pos[1], dz = o[2] - pos[2];
        if (std::fabs(dz) > 128.0f)              // another floor
            continue;
        const float d = dx * dx + dy * dy + dz * dz * 4.0f;
        if (d < bestD) {
            bestD = d;
            best = (int)i;
        }
    }
    return best;
}

int TeamIndex(const char *team)
{
    if (team && !I_stricmp(team, "axis")) return TEAM_AXIS;
    if (team && !I_stricmp(team, "allies")) return TEAM_ALLIES;
    return TEAM_FREE;
}

// A* over the node links: closed links (disconnectCount, doors and debris), the team's bad places and the
// ignored links are skipped.
std::vector<int> FindPath(int from, int to, int team)
{
    const pathnode_t *nodes = Nodes();
    const unsigned n = NodeCount();
    std::vector<float> g(n, 1e30f);
    std::vector<int> parent(n, -1);
    std::vector<char> closed(n, 0);
    typedef std::pair<float, int> Item;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    const float *goal = nodes[to].constant.vOrigin;
    auto h = [&](int i) {
        const float *o = nodes[i].constant.vOrigin;
        const float dx = o[0] - goal[0], dy = o[1] - goal[1], dz = o[2] - goal[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    g[from] = 0.0f;
    open.push(Item(h(from), from));
    while (!open.empty()) {
        const int cur = open.top().second;
        open.pop();
        if (closed[cur])
            continue;
        if (cur == to)
            break;
        closed[cur] = 1;
        const pathnode_t &node = nodes[cur];
        const auto ign = s_ignoredLinks.find(cur);
        const int links = node.dynamic.wLinkCount;
        for (int l = 0; l < links; ++l) {
            const pathlink_s &link = node.constant.Links[l];
            const int next = link.nodeNum;
            if (next >= (int)n || closed[next] || link.disconnectCount)
                continue;
            if (team > 0 && team < 4 && link.ubBadPlaceCount[team])
                continue;
            if (ign != s_ignoredLinks.end() && ign->second.count(next))
                continue;
            const float cost = g[cur] + link.fDist;
            if (cost < g[next]) {
                g[next] = cost;
                parent[next] = cur;
                open.push(Item(cost + h(next), next));
            }
        }
    }
    std::vector<int> path;
    if (from != to && parent[to] < 0)
        return path;
    for (int i = to; i != -1; i = parent[i])
        path.push_back(i);
    std::reverse(path.begin(), path.end());
    return path;
}

void ScrGeneratePath()
{
    if (!NodeCount()) {
        Scr_AddUndefined(kInst);
        return;
    }
    float start[3], goal[3];
    Scr_GetVector(0, start, kInst);
    Scr_GetVector(1, goal, kInst);
    const int params = Scr_GetNumParam(kInst);
    const int team = params > 2 && Scr_GetType(2, kInst) == VAR_STRING ? TeamIndex(Scr_GetString(2, kInst)) : TEAM_FREE;
    float bestEffort = -1.0f;
    if (params > 3 && (Scr_GetType(3, kInst) == VAR_FLOAT || Scr_GetType(3, kInst) == VAR_INTEGER))
        bestEffort = Scr_GetFloat(3, kInst);
    int from = NearestNode(start, 192.0f), to = NearestNode(goal, 192.0f);
    if (bestEffort > 0.0f) {
        if (from < 0) from = NearestNode(start, bestEffort);
        if (to < 0) to = NearestNode(goal, bestEffort);
    }
    if (from < 0 || to < 0) {
        static int s_noNode;
        if (s_noNode < 12) {
            ++s_noNode;
            Com_Printf(23, "[t5] generatePath: no path node near the %s (%.0f %.0f %.0f), %u nodes in the map\n",
                       from < 0 ? "start" : "goal", from < 0 ? start[0] : goal[0], from < 0 ? start[1] : goal[1],
                       from < 0 ? start[2] : goal[2], NodeCount());
        }
        Scr_AddUndefined(kInst);
        return;
    }
    const std::vector<int> path = FindPath(from, to, team);
    static int s_logged;
    if (s_logged < 12) {
        ++s_logged;
        Com_Printf(23, "[t5] generatePath %.0f %.0f %.0f -> %.0f %.0f %.0f: nodes %d -> %d, %d steps\n", start[0], start[1],
                   start[2], goal[0], goal[1], goal[2], from, to, (int)path.size());
    }
    if (path.empty()) {
        Scr_AddUndefined(kInst);
        return;
    }
    Scr_MakeArray(kInst);
    for (int i : path) {
        Scr_AddPathnode(&Nodes()[i]);
        Scr_AddArray(kInst);
    }
}

int ArrayKeyInt(unsigned id)
{
    const VariableValue key = Scr_GetArrayIndexValue(kInst, GetVariableName(kInst, id));
    if (key.type == VAR_INTEGER)
        return key.u.intValue;
    if (key.type == VAR_STRING)
        return atoi(SL_ConvertToString(key.u.stringValue, kInst));
    return -1;
}

void ScrSetIgnoredLinks()
{
    s_ignoredLinks.clear();
    if (Scr_GetNumParam(kInst) < 1 || Scr_GetPointerType(0, kInst) != VAR_ARRAY)
        Scr_ParamError(0, "setignoredlinks takes an array of node number arrays", kInst);
    const unsigned arr = Scr_GetObject(0, kInst);
    for (unsigned id = FindFirstSibling(kInst, arr); id; id = FindNextSibling(kInst, id)) {
        const int from = ArrayKeyInt(id);
        const VariableValue v = Scr_EvalVariable(kInst, id);
        if (from < 0 || v.type != VAR_POINTER || GetObjectType(kInst, v.u.pointerValue) != VAR_ARRAY) {
            RemoveRefToValue(kInst, v.type, v.u);
            continue;
        }
        for (unsigned e = FindFirstSibling(kInst, v.u.pointerValue); e; e = FindNextSibling(kInst, e)) {
            const VariableValue to = Scr_EvalVariable(kInst, e);
            if (to.type == VAR_INTEGER)
                s_ignoredLinks[from].insert(to.u.intValue);
            else if (to.type == VAR_FLOAT)
                s_ignoredLinks[from].insert((int)to.u.floatValue);
            RemoveRefToValue(kInst, to.type, to.u);
        }
        RemoveRefToValue(kInst, v.type, v.u);
    }
}

void ScrGetNodeByNumber()
{
    const int i = Scr_GetInt(0, kInst);
    if (i < 0 || i > (int)NodeCount())
        Scr_ParamError(0, va("node number %d out of range (0 to %u)", i, NodeCount()), kInst);
    if (i == (int)NodeCount())
        Scr_AddUndefined(kInst);
    else
        Scr_AddPathnode(&Nodes()[i]);
}

pathnode_t *NodeRef(scr_entref_t entref)
{
    if (entref.classnum != 2 || entref.entnum >= NodeCount())
        Scr_ObjectError("not a pathnode", kInst);
    return &Nodes()[entref.entnum];
}

void ScrGetNodeNumber(scr_entref_t entref)
{
    NodeRef(entref);
    Scr_AddInt((int)entref.entnum, kInst);
}

void ScrGetLinkedNodes(scr_entref_t entref)
{
    const pathnode_t *node = NodeRef(entref);
    Scr_MakeArray(kInst);
    for (int l = 0; l < node->dynamic.wLinkCount; ++l) {
        const unsigned next = node->constant.Links[l].nodeNum;
        if (next < NodeCount()) {
            Scr_AddPathnode(&Nodes()[next]);
            Scr_AddArray(kInst);
        }
    }
}


// ------------------------------------------------------------------------------------------------ script helpers
void PushValue(const VariableValue &v)   // the builtin's return value; the reference is the caller's
{
    IncInParam(kInst);
    gScrVmPub[kInst].top->type = v.type;
    gScrVmPub[kInst].top->u = v.u;
}

// Drops argument 0, so the rest are numbered from 0 for the builtin called next (invokeBuiltin, setField).
void PopFirstParam()
{
    VariableValue *top = gScrVmPub[kInst].top;
    RemoveRefToValue(kInst, top->type, top->u);
    top->type = VAR_UNDEFINED;
    --gScrVmPub[kInst].top;
    --gScrVmPub[kInst].outparamcount;
}

std::string LowerStr(std::string s)
{
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// Fields of script objects (level, structs) are named by canonical string, not by the plain string id.
// The canonical field names of the server scripts, taken when they finish loading. Right after that the
// engine frees their strings (SL_ShutdownSystem user 2): the numbers stay in the compiled scripts but
// canonicalStrings[] then points at whatever string reused the slot, so "round_number" was not found at all.
std::unordered_map<std::string, unsigned> s_canonByName;
std::vector<std::string> s_canonNames;   // canonical -> name

std::string LowerName(const char *name)
{
    std::string l(name ? name : "");
    for (char &c : l)
        c = (char)tolower((unsigned char)c);
    return l;
}

unsigned Canonical(const char *name)
{
    if (!s_canonByName.empty()) {
        const auto it = s_canonByName.find(LowerName(name));
        if (it != s_canonByName.end())
            return it->second;
    }
    const unsigned str = SL_FindLowercaseString(name, kInst);
    return str ? gScrCompilePub[kInst].canonicalStrings[str] : 0;
}

const char *CanonicalName(unsigned canonical)
{
    if (canonical < s_canonNames.size())   // names added after loading still come from the table below
        return s_canonNames[canonical].empty() ? nullptr : s_canonNames[canonical].c_str();
    static std::vector<unsigned> s_reverse;   // canonical -> string id
    static unsigned s_count = ~0u;
    if (s_count != gScrVarPub[kInst].canonicalStrCount) {
        s_count = gScrVarPub[kInst].canonicalStrCount;
        s_reverse.assign(s_count + 1, 0);
        for (unsigned str = 1; str < 0x10000; ++str) {
            const unsigned c = gScrCompilePub[kInst].canonicalStrings[str];
            if (c && c <= s_count)
                s_reverse[c] = str;
        }
    }
    return canonical < s_reverse.size() && s_reverse[canonical] ? SL_ConvertToString(s_reverse[canonical], kInst) : nullptr;
}

unsigned ObjectParam(unsigned index)
{
    if (Scr_GetType(index, kInst) != VAR_POINTER)
        Scr_ParamError(index, "an object (struct or array) is required", kInst);
    return Scr_GetObject(index, kInst);
}

void ScrTypeOf()
{
    static const char *const kNames[] = { "undefined", "object", "string", "localized string", "vector", "float",
        "int", "codepos", "precodepos", "function", "stack", "animation", "developer codepos", "thread", "thread",
        "thread", "thread", "struct", "removed entity", "entity", "array", "removed thread", "<free>", "thread list",
        "ent list" };
    const int t = Scr_GetType(0, kInst);
    if (t == VAR_POINTER) {
        const unsigned pt = Scr_GetPointerType(0, kInst);
        if (pt == VAR_ENTITY) {
            const scr_entref_t ref = Scr_GetEntityRef(0, kInst);
            const scr_classStruct_t *cls = gScrClassMap[kInst];
            Scr_AddString(cls && ref.classnum < 6 && cls[ref.classnum].name ? cls[ref.classnum].name : "entity", kInst);
            return;
        }
        Scr_AddString(pt < sizeof(kNames) / sizeof(kNames[0]) ? kNames[pt] : "object", kInst);
        return;
    }
    Scr_AddString(t >= 0 && t < (int)(sizeof(kNames) / sizeof(kNames[0])) ? kNames[t] : "undefined", kInst);
}

void ScrGetStructKeys()
{
    const unsigned obj = ObjectParam(0);
    Scr_MakeArray(kInst);
    for (unsigned id = FindFirstSibling(kInst, obj); id; id = FindNextSibling(kInst, id)) {
        const char *name = CanonicalName(GetVariableName(kInst, id));
        if (!name)
            continue;
        Scr_AddString(name, kInst);
        Scr_AddArray(kInst);
    }
}

unsigned MemberId(unsigned obj, unsigned nameIndex)
{
    const unsigned name = Canonical(Scr_GetString(nameIndex, kInst));
    return name ? FindVariable(kInst, obj, name) : 0;
}

void ScrStructGet()
{
    const unsigned id = MemberId(ObjectParam(0), 1);
    if (!id) {
        Scr_AddUndefined(kInst);
        return;
    }
    PushValue(Scr_EvalVariable(kInst, id));
}

void ScrStructRemove()
{
    const unsigned obj = ObjectParam(0);
    const unsigned name = Canonical(Scr_GetString(1, kInst));
    if (name && FindVariable(kInst, obj, name))
        RemoveVariable(kInst, obj, name);
}

// The engine field of an entity class (gScrClassMap): its offset, or -1.
int FieldOffset(unsigned classnum, const char *name)
{
    if (classnum >= 6 || !gScrClassMap[kInst] || !SL_FindLowercaseString(name, kInst))
        return -1;
    std::string lower = LowerStr(name);
    return Scr_GetOffset(classnum, (char *)lower.c_str(), kInst);
}

void ScrGetField(scr_entref_t entref)
{
    const char *name = Scr_GetString(0, kInst);
    const int offset = FieldOffset(entref.classnum, name);
    if (offset < 0)
        Scr_Error(va("entity has no field %s", name), false);
    Scr_GetObjectField(entref.classnum, entref.entnum, (unsigned)offset);
}

void ScrSetField(scr_entref_t entref)
{
    const char *name = Scr_GetString(0, kInst);
    const int offset = FieldOffset(entref.classnum, name);
    if (offset < 0)
        Scr_Error(va("entity has no field %s", name), false);
    PopFirstParam();   // the value becomes argument 0, as the engine's own field setter reads it
    Scr_SetObjectField(entref.classnum, entref.entnum, (unsigned)offset);
}

void ScrGetFieldKeys(scr_entref_t entref)
{
    Scr_MakeArray(kInst);
    if (entref.classnum >= 6 || !gScrClassMap[kInst])
        return;
    // each field is in the class map twice, by canonical string and by string: list the plain ones
    const unsigned map = gScrClassMap[kInst][entref.classnum].id;
    std::set<std::string> names;
    for (unsigned id = FindFirstSibling(kInst, map); id; id = FindNextSibling(kInst, id)) {
        const unsigned name = GetVariableName(kInst, id);
        if (name && name < 0x10000)
            names.insert(SL_ConvertToString(name, kInst));
    }
    for (const std::string &n : names) {
        Scr_AddString(n.c_str(), kInst);
        Scr_AddArray(kInst);
    }
}

void (*Builtin(const char *name))()
{
    std::string n = LowerStr(name);
    const char *p = n.c_str();
    int type = 0;
    return GetFunction(kInst, &p, &type);
}

void (*BuiltinMethod(const char *name))(scr_entref_t)
{
    std::string n = LowerStr(name);
    const char *p = n.c_str();
    int type = 0;
    return GetMethod(kInst, &p, &type);
}

void ScrBuiltinFunctionExists() { Scr_AddBool(Builtin(Scr_GetString(0, kInst)) != nullptr, kInst); }
void ScrBuiltinMethodExists() { Scr_AddBool(BuiltinMethod(Scr_GetString(0, kInst)) != nullptr, kInst); }

void ScrInvokeBuiltin()
{
    void (*fn)() = Builtin(Scr_GetString(0, kInst));
    if (!fn)
        Scr_Error("builtin does not exist", false);
    PopFirstParam();
    fn();
}

void ScrInvokeBuiltinMethod(scr_entref_t entref)
{
    void (*fn)(scr_entref_t) = BuiltinMethod(Scr_GetString(0, kInst));
    if (!fn)
        Scr_Error("builtin does not exist", false);
    PopFirstParam();
    fn(entref);
}

struct Replacement { const char *pos; int priority; };
std::map<const void *, Replacement> s_replaced;

void Replace(const void *fn)
{
    if (!fn)
        Scr_Error("builtin does not exist", false);
    if (Scr_GetType(1, kInst) != VAR_FUNCTION)
        Scr_ParamError(1, "the replacement must be a script function", kInst);
    const char *pos = gScrVmPub[kInst].top[-1].u.codePosValue;
    const int priority = Scr_GetNumParam(kInst) > 2 ? Scr_GetInt(2, kInst) : 0;
    const auto it = s_replaced.find(fn);
    if (it != s_replaced.end() && it->second.priority > priority)
        return;
    s_replaced[fn] = Replacement{ pos, priority };
    g_t5PlutoBuiltinReplaced = (int)s_replaced.size();
}

void ScrReplaceBuiltinFunction() { Replace((const void *)Builtin(Scr_GetString(0, kInst))); }
void ScrReplaceBuiltinMethod() { Replace((const void *)BuiltinMethod(Scr_GetString(0, kInst))); }

void ScrGetCallStack()
{
    Scr_MakeArray(kInst);
    const scrVmPub_t &vm = gScrVmPub[kInst];
    for (int i = vm.function_count; i >= 1; --i) {
        const char *pos = vm.function_frame_start[i].fs.pos;
        if (!pos || !Scr_IsInOpcodeMemory(kInst, pos))
            continue;
        const char *fn = T5_Pluto_FunctionAt(pos);
        Scr_AddString(fn ? fn : "?", kInst);
        Scr_AddArray(kInst);
    }
}

void ScrGetIdentifier()
{
    static char id[32];
    if (!id[0])
        snprintf(id, sizeof(id), "t5jool-%08x", (unsigned)(Sys_Milliseconds() * 2654435761u));
    Scr_AddString(id, kInst);
}

// ------------------------------------------------------------------------------------------------------- dvars
std::set<std::string> s_dvarWatchLevel;
std::map<int, std::set<std::string>> s_dvarWatchPlayer;
struct DvarEvent { std::string name, newValue, oldValue; int latched; };
std::mutex s_eventMutex;
std::vector<DvarEvent> s_dvarEvents;
struct ClientDvarReply { int client; std::vector<std::pair<std::string, std::string>> values; };
std::vector<ClientDvarReply> s_clientDvarReplies;

bool ClientDvarAllowed(const std::string &n)
{
    static const std::set<std::string> kAllowed = { "sv_cheats", "cg_fov", "cg_fovscale", "cg_fovmin", "com_maxfps",
        "cg_debuginfocorneroffset", "cg_drawidentifier", "r_mode", "loc_language", "developer", "developer_script",
        "cg_drawvelocity", "shortversion" };
    return n.compare(0, 4, "scr_") == 0 || kAllowed.count(n);
}

void DvarChanged(const char *name, const char *newValue, const char *oldValue, int latched)
{
    std::lock_guard<std::mutex> g(s_eventMutex);
    if (s_dvarEvents.size() < 512)
        s_dvarEvents.push_back(DvarEvent{ LowerStr(name), newValue ? newValue : "", oldValue ? oldValue : "", latched });
}

void UpdateDvarHook()
{
    bool any = !s_dvarWatchLevel.empty();
    for (const auto &p : s_dvarWatchPlayer)
        any |= !p.second.empty();
    g_t5DvarChanged = any ? DvarChanged : nullptr;
}

void DvarNames(std::set<std::string> &set, bool add)
{
    const int n = Scr_GetNumParam(kInst);
    if (n < 1)
        Scr_Error("at least one dvar name is required", false);
    for (int i = 0; i < n; ++i) {
        const std::string name = LowerStr(Scr_GetString(i, kInst));
        if (add) set.insert(name); else set.erase(name);
    }
    UpdateDvarHook();
}

int PlayerNum(scr_entref_t entref)
{
    if (entref.classnum != 0 || entref.entnum >= (unsigned)com_maxclients->current.integer ||
        !g_entities[entref.entnum].client)
        Scr_ObjectError("not a player", kInst);
    return entref.entnum;
}

void ScrEnableDvarChangedNotify() { DvarNames(s_dvarWatchLevel, true); }
void ScrDisableDvarChangedNotify() { DvarNames(s_dvarWatchLevel, false); }
void ScrDisableAllDvarChangedNotify() { s_dvarWatchLevel.clear(); UpdateDvarHook(); }
void ScrEnableDvarChangedNotifyPlayer(scr_entref_t e) { DvarNames(s_dvarWatchPlayer[PlayerNum(e)], true); }
void ScrDisableDvarChangedNotifyPlayer(scr_entref_t e) { DvarNames(s_dvarWatchPlayer[PlayerNum(e)], false); }
void ScrDisableAllDvarChangedNotifyPlayer(scr_entref_t e) { s_dvarWatchPlayer[PlayerNum(e)].clear(); UpdateDvarHook(); }

// The players are on this device: their client dvars are the local ones.
void ScrGetClientDvar(scr_entref_t entref)
{
    const int client = PlayerNum(entref);
    const int n = Scr_GetNumParam(kInst);
    if (n < 1)
        Scr_Error("at least one dvar name is required", false);
    ClientDvarReply reply{ client, {} };
    for (int i = 0; i < n && reply.values.size() < 10; ++i) {
        const std::string name = LowerStr(Scr_GetString(i, kInst));
        if (!ClientDvarAllowed(name))
            continue;
        std::string value;
        if (name == "shortversion")
            value = T5JOOL_VERSION;
        else if (const dvar_s *d = Dvar_FindVar(name.c_str()))
            value = Dvar_DisplayableValue(d);
        reply.values.emplace_back(name, value);
    }
    if (!reply.values.empty())
        s_clientDvarReplies.push_back(reply);
}

void ScrGetShortVersion(scr_entref_t entref) { PlayerNum(entref); Scr_AddString(T5JOOL_VERSION, kInst); }
void ScrGetReportedMaxFps(scr_entref_t entref)
{
    PlayerNum(entref);
    const dvar_s *d = Dvar_FindVar("com_maxfps");
    Scr_AddInt(d ? d->current.integer : 0, kInst);
}

void ScrCmdExec()
{
    std::string text = Scr_GetString(0, kInst);
    if (text.empty())
        return;
    if (text.back() != '\n')
        text += '\n';
    Cbuf_AddText(0, text.c_str());
}

void ScrSay()
{
    SV_GameSendServerCommand(-1, SV_CMD_CAN_IGNORE, va("%c \"%s\"", 102, Scr_GetString(0, kInst)));
}

// --------------------------------------------------------------------------------------------- player commands
struct CommandSub { std::string notify, command; };
std::map<int, std::vector<CommandSub>> s_commandSubs;
struct PlayerEvent { int client; std::string notify; std::vector<std::string> args; };
std::vector<PlayerEvent> s_playerEvents;
struct PrevInput { unsigned buttons[2]; int forward, right; bool valid; };
PrevInput s_prevInput[64];

void ScrNotifyOnPlayerCommand(scr_entref_t entref)
{
    const int client = PlayerNum(entref);
    if (Scr_GetType(0, kInst) != VAR_STRING || Scr_GetType(1, kInst) != VAR_STRING)
        Scr_Error("notifyonplayercommand( notify, command ) takes two strings", false);
    CommandSub sub{ Scr_GetString(0, kInst), LowerStr(Scr_GetString(1, kInst)) };
    for (const CommandSub &c : s_commandSubs[client])
        if (c.notify == sub.notify && c.command == sub.command)
            return;
    s_commandSubs[client].push_back(sub);
}

void Fire(int client, const std::string &command, std::vector<std::string> args = {})
{
    const auto it = s_commandSubs.find(client);
    if (it == s_commandSubs.end())
        return;
    for (const CommandSub &c : it->second)
        if (c.command == command)
            s_playerEvents.push_back(PlayerEvent{ client, c.notify, args });
}

// Buttons and stick directions as notifyOnPlayerCommand names them, with the usercmd bit they read.
struct WatchedInput { const char *name; int bit; };
const WatchedInput kWatched[] = {
    { "attack", 0 }, { "melee", 2 }, { "activate", 3 }, { "reload", 4 }, { "usereload", 5 }, { "frag", 14 },
    { "smoke", 15 }, { "gostand", 10 }, { "stance", 12 }, { "breath_sprint", 1 }, { "speed_throw", 11 },
    { "actionslot 1", 30 }, { "actionslot 2", 31 }, { "actionslot 3", 32 }, { "actionslot 4", 33 },
};

// -------------------------------------------------------------------------------------------------------- files
struct ScriptFile { bool open; bool write; std::string path, data; size_t pos; FILE *out; };
ScriptFile s_files[11];   // handles 1 to 10

void CheckFileIo()
{
    const dvar_s *d = Dvar_FindVar("scr_allowFileIo");
    if (d && !d->current.enabled)
        Scr_Error("file IO is disabled (scr_allowFileIo)", false);
}

std::string ScriptDataPath(unsigned index)
{
    std::string p = Scr_GetString(index, kInst);
    std::replace(p.begin(), p.end(), '\\', '/');
    if (p.find(':') != std::string::npos)
        Scr_ParamError(index, "invalid path", kInst);
    size_t at = 0;
    while (at <= p.size()) {
        const size_t e = p.find('/', at);
        const std::string part = p.substr(at, e == std::string::npos ? std::string::npos : e - at);
        if (part == "." || part == "..")
            Scr_ParamError(index, "invalid path", kInst);
        if (e == std::string::npos) break;
        at = e + 1;
    }
    if (LowerStr(p).compare(0, 11, "scriptdata/") != 0)
        p = "scriptdata/" + p;
    return p;
}

std::string HomeDir()
{
    const dvar_s *d = Dvar_FindVar("fs_homepath");
    std::string h = d && d->current.string && d->current.string[0] ? d->current.string : ".";
    const dvar_s *mod = Dvar_FindVar("fs_game");
    if (mod && mod->current.string && mod->current.string[0])
        h += std::string("/") + mod->current.string;
    else
        h += "/raw";
    return h;
}

std::vector<std::string> ReadDirs()
{
    std::vector<std::string> dirs = { HomeDir() };
    const dvar_s *home = Dvar_FindVar("fs_homepath"), *base = Dvar_FindVar("fs_basepath");
    if (home && home->current.string) { dirs.push_back(std::string(home->current.string) + "/raw"); dirs.push_back(home->current.string); }
    if (base && base->current.string) { dirs.push_back(std::string(base->current.string) + "/raw"); dirs.push_back(base->current.string); }
    return dirs;
}

void MakeDirs(const std::string &file)
{
    for (size_t at = file.find('/', 1); at != std::string::npos; at = file.find('/', at + 1))
        mkdir(file.substr(0, at).c_str(), 0755);
}

ScriptFile &FileHandle(unsigned index, bool forWrite)
{
    const int h = Scr_GetInt(index, kInst);
    if (h < 1 || h > 10 || !s_files[h].open)
        Scr_ParamError(index, "invalid file handle", kInst);
    if (s_files[h].write != forWrite)
        Scr_ParamError(index, forWrite ? "file is not open for writing" : "file is not open for reading", kInst);
    return s_files[h];
}

void CloseFile(ScriptFile &f)
{
    if (f.out) fclose(f.out);
    f = ScriptFile();
}

void ScrFsFopen()
{
    CheckFileIo();
    const std::string rel = ScriptDataPath(0);
    const std::string mode = LowerStr(Scr_GetString(1, kInst));
    const bool global = Scr_GetNumParam(kInst) > 2 && Scr_GetType(2, kInst) == VAR_INTEGER && Scr_GetInt(2, kInst);
    if (mode != "read" && mode != "write" && mode != "append")
        Scr_ParamError(1, "mode must be read, write or append", kInst);
    for (int h = 1; h <= 10; ++h)
        if (s_files[h].open && s_files[h].path == rel)
            Scr_ParamError(0, "file is already open", kInst);
    int h = 1;
    while (h <= 10 && s_files[h].open) ++h;
    if (h > 10)
        Scr_ParamError(0, "too many open files", kInst);
    ScriptFile f{};
    f.path = rel;
    if (mode == "read") {
        bool found = false;
        for (const std::string &dir : ReadDirs()) {
            if (FILE *in = fopen((dir + "/" + rel).c_str(), "rb")) {
                char buf[16384];
                size_t n;
                while ((n = fread(buf, 1, sizeof(buf), in)) > 0) f.data.append(buf, n);
                fclose(in);
                found = true;
                break;
            }
        }
        if (!found) { Scr_AddInt(0, kInst); return; }
    } else {
        const dvar_s *home = Dvar_FindVar("fs_homepath");
        const std::string path = (global && home && home->current.string ? std::string(home->current.string) + "/raw" : HomeDir()) + "/" + rel;
        MakeDirs(path);
        f.out = fopen(path.c_str(), mode == "write" ? "wb" : "ab");
        if (!f.out) { Scr_AddInt(0, kInst); return; }
        f.write = true;
    }
    f.open = true;
    s_files[h] = f;
    Scr_AddInt(h, kInst);
}

void ScrFsFclose() { CheckFileIo(); const int h = Scr_GetInt(0, kInst); if (h >= 1 && h <= 10 && s_files[h].open) CloseFile(s_files[h]); else Scr_ParamError(0, "invalid file handle", kInst); }
void ScrFsFcloseAll() { CheckFileIo(); for (int h = 1; h <= 10; ++h) if (s_files[h].open) CloseFile(s_files[h]); }

void ScrFsRead()
{
    CheckFileIo();
    ScriptFile &f = FileHandle(0, false);
    const size_t left = f.data.size() - f.pos;
    size_t n = left;
    if (Scr_GetNumParam(kInst) > 1 && Scr_GetType(1, kInst) != VAR_UNDEFINED) {
        const int want = Scr_GetInt(1, kInst);
        n = want < 0 ? 0 : std::min<size_t>((size_t)want, left);
        if (n < 1)
            Scr_Error("Trying to read <1 bytes", false);
    }
    n = std::min<size_t>(n, 65535);
    if (!n) { Scr_AddUndefined(kInst); return; }
    Scr_AddString(f.data.substr(f.pos, n).c_str(), kInst);
    f.pos += n;
}

void ScrFsReadLine()
{
    CheckFileIo();
    ScriptFile &f = FileHandle(0, false);
    if (f.pos >= f.data.size()) { Scr_AddUndefined(kInst); return; }
    size_t e = f.data.find('\n', f.pos);
    size_t next = e == std::string::npos ? f.data.size() : e + 1;
    if (e == std::string::npos) e = f.data.size();
    if (e - f.pos > 65535) { e = f.pos + 65535; next = e; Com_PrintWarning(23, "fs_readline: line longer than 65535 bytes\n"); }
    std::string line = f.data.substr(f.pos, e - f.pos);
    line.erase(std::remove(line.begin(), line.end(), '\r'), line.end());
    f.pos = next;
    Scr_AddString(line.c_str(), kInst);
}

void ScrFsWrite() { CheckFileIo(); ScriptFile &f = FileHandle(0, true); const char *t = Scr_GetString(1, kInst); fputs(t, f.out); fflush(f.out); }
void ScrFsWriteLine() { CheckFileIo(); ScriptFile &f = FileHandle(0, true); const char *t = Scr_GetString(1, kInst); fputs(t, f.out); fputc('\n', f.out); fflush(f.out); }
void ScrFsSeek() { CheckFileIo(); ScriptFile &f = FileHandle(0, false); const int o = Scr_GetInt(1, kInst); f.pos = o < 0 ? 0 : std::min<size_t>((size_t)o, f.data.size()); Scr_AddInt(1, kInst); }
void ScrFsGetSeek() { CheckFileIo(); Scr_AddInt((int)FileHandle(0, false).pos, kInst); }
void ScrFsLength() { CheckFileIo(); ScriptFile &f = FileHandle(0, false); Scr_AddInt((int)f.data.size(), kInst); }

void ScrFsTestFile()
{
    CheckFileIo();
    const std::string rel = ScriptDataPath(0);
    for (const std::string &dir : ReadDirs())
        if (FILE *in = fopen((dir + "/" + rel).c_str(), "rb")) { fclose(in); Scr_AddBool(1, kInst); return; }
    Scr_AddBool(0, kInst);
}

void ScrFsRemove()
{
    CheckFileIo();
    const std::string rel = ScriptDataPath(0);
    const bool global = Scr_GetNumParam(kInst) > 1 && Scr_GetType(1, kInst) == VAR_INTEGER && Scr_GetInt(1, kInst);
    const dvar_s *home = Dvar_FindVar("fs_homepath");
    const std::string path = (global && home && home->current.string ? std::string(home->current.string) + "/raw" : HomeDir()) + "/" + rel;
    Scr_AddBool(remove(path.c_str()) == 0, kInst);
}

void ScrFsListFiles()
{
    CheckFileIo();
    const std::string rel = ScriptDataPath(0);
    std::set<std::string> names;
    for (const std::string &dir : ReadDirs())
        if (DIR *d = opendir((dir + "/" + rel).c_str())) {
            while (dirent *e = readdir(d))
                if (e->d_name[0] != '.')
                    names.insert(e->d_name);
            closedir(d);
        }
    Scr_MakeArray(kInst);
    for (const std::string &n : names) {
        Scr_AddString(n.c_str(), kInst);
        Scr_AddArray(kInst);
    }
}

// ---------------------------------------------------------------------------------------------- random systems
struct RandomSystem { unsigned initial, current; };
std::map<std::string, RandomSystem> s_random;

RandomSystem &RandomParam(unsigned index)
{
    const auto it = s_random.find(LowerStr(Scr_GetString(index, kInst)));
    if (it == s_random.end())
        Scr_Error("System is not registered", false);
    return it->second;
}

unsigned NextRandom(RandomSystem &r)   // the C runtime's own LCG, 15 bits a step
{
    r.current = r.current * 214013u + 2531011u;
    return (r.current >> 16) & 0x7FFF;
}

float RandomUnit(RandomSystem &r) { return (float)NextRandom(r) / 32768.0f; }

void ScrRegisterRandomSystem()
{
    const std::string name = LowerStr(Scr_GetString(0, kInst));
    unsigned seed = Scr_GetNumParam(kInst) > 1 && Scr_GetType(1, kInst) == VAR_INTEGER
        ? (unsigned)Scr_GetInt(1, kInst) : (unsigned)(Sys_Milliseconds() * 2654435761u) ^ (unsigned)s_random.size();
    s_random[name] = RandomSystem{ seed, seed };
    Scr_AddInt((int)seed, kInst);
}

void ScrRandomIntSystem()
{
    RandomSystem &r = RandomParam(0);
    const int max = Scr_GetInt(1, kInst);
    if (max <= 0) Scr_ParamError(1, "max must be above 0", kInst);
    Scr_AddInt((int)(((unsigned)NextRandom(r) << 15 | NextRandom(r)) % (unsigned)max), kInst);
}

void ScrRandomIntRangeSystem()
{
    RandomSystem &r = RandomParam(0);
    const int min = Scr_GetInt(1, kInst), max = Scr_GetInt(2, kInst);
    if (max <= min) Scr_ParamError(2, "max must be greater than min", kInst);
    Scr_AddInt(min + (int)(((unsigned)NextRandom(r) << 15 | NextRandom(r)) % (unsigned)(max - min)), kInst);
}

void ScrRandomFloatSystem() { RandomSystem &r = RandomParam(0); Scr_AddFloat(RandomUnit(r) * Scr_GetFloat(1, kInst), kInst); }
void ScrRandomFloatRangeSystem()
{
    RandomSystem &r = RandomParam(0);
    const float min = Scr_GetFloat(1, kInst), max = Scr_GetFloat(2, kInst);
    Scr_AddFloat(min + RandomUnit(r) * (max - min), kInst);
}
void ScrRandomSystemCurrent() { Scr_AddInt((int)RandomParam(0).current, kInst); }
void ScrRandomSystemInitial() { Scr_AddInt((int)RandomParam(0).initial, kInst); }
void ScrRandomSystemExists() { Scr_AddBool(s_random.count(LowerStr(Scr_GetString(0, kInst))) != 0, kInst); }
void ScrRandomSystems()
{
    Scr_MakeArray(kInst);
    for (const auto &r : s_random) {
        Scr_AddString(r.first.c_str(), kInst);
        Scr_AddArray(kInst);
    }
}

void ScrNothing() {}

struct FuncEntry { const char *name; void (*fn)(); };
struct MethodEntry { const char *name; void (*fn)(scr_entref_t); };

const FuncEntry kFunctions[] = {
    { "generatepath", ScrGeneratePath },
    { "setignoredlinks", ScrSetIgnoredLinks },
    { "getnodebynumber", ScrGetNodeByNumber },
    { "typeof", ScrTypeOf },
    { "getstructkeys", ScrGetStructKeys },
    { "structget", ScrStructGet },
    { "structremove", ScrStructRemove },
    { "builtinfunctionexists", ScrBuiltinFunctionExists },
    { "builtinmethodexists", ScrBuiltinMethodExists },
    { "invokebuiltin", ScrInvokeBuiltin },
    { "replacebuiltinfunction", ScrReplaceBuiltinFunction },
    { "replacebuiltinmethod", ScrReplaceBuiltinMethod },
    { "getcallstack", ScrGetCallStack },
    { "getidentifier", ScrGetIdentifier },
    { "enabledvarchangednotify", ScrEnableDvarChangedNotify },
    { "disabledvarchangednotify", ScrDisableDvarChangedNotify },
    { "disablealldvarchangednotify", ScrDisableAllDvarChangedNotify },
    { "cmdexec", ScrCmdExec },
    { "say", ScrSay },
    { "fs_fopen", ScrFsFopen },
    { "fs_fclose", ScrFsFclose },
    { "fs_fcloseall", ScrFsFcloseAll },
    { "fs_read", ScrFsRead },
    { "fs_readline", ScrFsReadLine },
    { "fs_write", ScrFsWrite },
    { "fs_writeline", ScrFsWriteLine },
    { "fs_seek", ScrFsSeek },
    { "fs_getseek", ScrFsGetSeek },
    { "fs_length", ScrFsLength },
    { "fs_testfile", ScrFsTestFile },
    { "fs_remove", ScrFsRemove },
    { "fs_listfiles", ScrFsListFiles },
    { "registerrandomsystem", ScrRegisterRandomSystem },
    { "randomintsystem", ScrRandomIntSystem },
    { "randomintrangesystem", ScrRandomIntRangeSystem },
    { "randomfloatsystem", ScrRandomFloatSystem },
    { "randomfloatrangesystem", ScrRandomFloatRangeSystem },
    { "randomsystemcurrent", ScrRandomSystemCurrent },
    { "randomsysteminitial", ScrRandomSystemInitial },
    { "randomsystemexists", ScrRandomSystemExists },
    { "randomsystems", ScrRandomSystems },
    { "cylinder", ScrNothing },
    { "playrumbleonposition", ScrNothing },
    { "playrumblelooponposition", ScrNothing },
    { "stopallrumbles", ScrNothing },
};

const MethodEntry kMethods[] = {
    { "isbot", ScrIsBot },
    { "botmovement", ScrBotMovement },
    { "botangles", ScrBotAngles },
    { "botaction", ScrBotAction },
    { "botstop", ScrBotStop },
    { "botmeleeparams", ScrBotMeleeParams },
    { "botremoteangles", ScrBotRemoteAngles },
    { "botmovementoverride", ScrBotMovementOverride },
    { "botremoteanglesoverride", ScrBotRemoteAnglesOverride },
    { "botmeleeparamsoverride", ScrBotMeleeParamsOverride },
    { "botbuttonoverride", ScrBotButtonOverride },
    { "botaimoverride", ScrBotAimOverride },
    { "botweaponoverride", ScrBotWeaponOverride },
    { "botmantleoverride", ScrBotMantleOverride },
    { "botclearoverride", ScrBotClearOverride },
    { "getnodenumber", ScrGetNodeNumber },
    { "getlinkednodes", ScrGetLinkedNodes },
    { "getfield", ScrGetField },
    { "setfield", ScrSetField },
    { "getfieldkeys", ScrGetFieldKeys },
    { "invokebuiltin", ScrInvokeBuiltinMethod },
    { "enabledvarchangednotify", ScrEnableDvarChangedNotifyPlayer },
    { "disabledvarchangednotify", ScrDisableDvarChangedNotifyPlayer },
    { "disablealldvarchangednotify", ScrDisableAllDvarChangedNotifyPlayer },
    { "getclientdvar", ScrGetClientDvar },
    { "getshortversion", ScrGetShortVersion },
    { "getreportedmaxfps", ScrGetReportedMaxFps },
    { "notifyonplayercommand", ScrNotifyOnPlayerCommand },
};
} // namespace

void (*T5_Pluto_ApiFunction(const char *name))()
{
    for (const FuncEntry &f : kFunctions)
        if (!strcmp(name, f.name))
            return f.fn;
    return nullptr;
}

void (*T5_Pluto_ApiMethod(const char *name))(scr_entref_t)
{
    for (const MethodEntry &m : kMethods)
        if (!strcmp(name, m.name))
            return m.fn;
    return nullptr;
}

// Bot script debugging (bo1_bots_debug or t5_scriptDebug set): a sample of what some builtins answered, the first
// 20 calls of each kind and then one in 200
bool T5_Pluto_DebugSample(int kind)
{
    static int s_lastCheck, s_on;
    static unsigned s_calls[8];
    const int now = Sys_Milliseconds();
    if (now - s_lastCheck > 1000 || !s_lastCheck) {
        s_lastCheck = now;
        const dvar_s *a = Dvar_FindVar("bo1_bots_debug"), *b = Dvar_FindVar("t5_scriptDebug");
        s_on = (a && atoi(Dvar_DisplayableValue(a)) != 0) || (b && atoi(Dvar_DisplayableValue(b)) != 0);
    }
    if (!s_on || kind < 0 || kind >= 8)
        return false;
    const unsigned n = s_calls[kind]++;
    return n < 20 || n % 200 == 0;
}

// A weapon change is the client's to make: the server asks with a reliable command ('a' weapon, 'C' offhand,
// G_SelectWeaponIndex) and the client puts it in its next usercmd. A bot has no client, so it kept the weapon it
// spawned with -- none -- and pressing fire did nothing. Answer for it.
static int s_botWeapon[64] = { -1 }, s_botOffhand[64] = { -1 };
static bool s_botSelInit;

static void BotSelInit(void)
{
    if (s_botSelInit)
        return;
    s_botSelInit = true;
    for (int i = 0; i < 64; ++i)
        s_botWeapon[i] = s_botOffhand[i] = -1;
}

void T5_Pluto_BotServerCommand(int clientNum, const char *text)
{
    if (clientNum < 0 || clientNum >= 64 || !text || (text[0] != 'a' && text[0] != 'C') || text[1] != ' ')
        return;
    BotSelInit();
    char *end = nullptr;
    const long v = strtol(text + 2, &end, 10);
    if (end == text + 2 || v < 0 || v > 0xFFFF)
        return;
    if (text[0] == 'a') {
        if (s_botWeapon[clientNum] != (int)v)
            Com_Printf(23, "[t5] bot %d: weapon %ld selected by the game\n", clientNum, v);
        s_botWeapon[clientNum] = (int)v;
    } else {
        s_botOffhand[clientNum] = (int)v;
    }
}

// SwitchToWeapon on a test client goes to SV_BotSwitchWeapon (multiplayer bot AI) instead of a server command
// Per bot, since its last debug line: usercmds with fire held, and shots the game fired
static unsigned s_botFireCmds[64], s_botShots[64], s_botMeleeCmds[64];

void T5_Pluto_BotFired(int entNum)
{
    if (entNum >= 0 && entNum < 64)
        ++s_botShots[entNum];
}

void T5_Pluto_BotSelectWeapon(int clientNum, int weapon)
{
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "a %d", weapon);
    T5_Pluto_BotServerCommand(clientNum, cmd);
}

void T5_Pluto_BotConnect(int clientNum)
{
    if (clientNum >= 0 && clientNum < 64) {
        s_bots[clientNum] = BotState();
        s_native[clientNum] = NativeBot();
        BotSelInit();
        s_botWeapon[clientNum] = s_botOffhand[clientNum] = -1;
    }
}

// ------------------------------------------------------------------------------------- T5Jool Zombies bot
// The bot the Jool Menu adds (Zombies > Add bot): the engine plays it each server frame, no script needed.
// It follows the host along the map's path nodes, shoots the nearest zombie it can see, reloads, knifes
// zombies that reach it, switches to a weapon with ammo, and revives players who are down.
extern int g_t5FireTrace[64];
namespace {
// usercmd button bits, counted from the top bit of the word as bitarray::setBit does
const unsigned kBtnFire = 0x80000000u >> 0, kBtnMelee = 0x80000000u >> 2, kBtnUse = 0x80000000u >> 3,
               kBtnReload = 0x80000000u >> 4, kBtnJump = 0x80000000u >> 10, kBtnAds = 0x80000000u >> 11;

float Dist2D(const float *a, const float *b)
{
    const float dx = a[0] - b[0], dy = a[1] - b[1];
    return std::sqrt(dx * dx + dy * dy);
}
float Dist3D(const float *a, const float *b)
{
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// A bullet would get there: the bullets' own trace and mask (the sight mask let it see, and shoot, through the
// walls that are models), the target itself counts as clear
bool ClearShot(const float *from, const float *to, int self, int target)
{
    trace_t tr;
    G_LocationalTrace(&tr, from, to, self, 0x280E833, nullptr, nullptr);
    return tr.fraction >= 0.995f || (target >= 0 && Trace_GetEntityHitId(&tr) == (unsigned)target);
}

// Nothing solid between the two points (characters don't block it)
bool ClearLine(const float *from, const float *to, int self, int other)
{
    col_context_t ctx(0x801803);
    ctx.passEntityNum0 = self;
    ctx.passEntityNum1 = other;
    int hit = 0;
    SV_SightTracePoint(&hit, from, to, &ctx);
    return hit == 0;
}

void BotEye(const gclient_s *client, float *eye)
{
    eye[0] = client->ps.origin[0];
    eye[1] = client->ps.origin[1];
    eye[2] = client->ps.origin[2] + (client->ps.viewHeightCurrent > 8.0f ? client->ps.viewHeightCurrent : 60.0f);
}

// Chest of a zombie (crawlers are low, so from its own box)
void ZombieAimPoint(const gentity_s *z, float *p)
{
    p[0] = z->r.currentOrigin[0];
    p[1] = z->r.currentOrigin[1];
    p[2] = z->r.currentOrigin[2] + (z->r.maxs[2] > 8.0f ? z->r.maxs[2] * 0.72f : 40.0f);
}

bool IsZombie(const gentity_s *e)
{
    return e->r.inuse && e->s.eType == ET_ACTOR && e->health > 0;
}

bool IsPlayingPlayer(int n)
{
    if (n < 0 || n >= com_maxclients->current.integer || svs.clients[n].header.state != CS_ACTIVE)
        return false;
    const gentity_s *e = &g_entities[n];
    return e->r.inuse && e->client && e->client->sess.sessionState == SESS_STATE_PLAYING && e->health > 0;
}

bool HasWeapon(const playerState_s *ps, int w)
{
    return w > 0 && w < (int)BG_GetNumWeapons() && BG_PlayerHasWeapon(ps, (unsigned)w);
}

// The weapon to hold: the one the game selected for it, else the one in its hands; one with no ammo left
// gives way to another primary that has some.
int BotWeapon(int clientNum, const playerState_s *ps, int selected)
{
    int w = HasWeapon(ps, selected) ? selected : (HasWeapon(ps, ps->weapon) ? (int)ps->weapon : 0);
    if (w && BG_WeaponAmmo(ps, (unsigned)w) > 0)
        return w;
    const int n = (int)BG_GetNumWeapons();
    for (int i = 1; i < n; ++i) {
        if (i == w || !BG_PlayerHasWeapon(ps, (unsigned)i))
            continue;
        const WeaponDef *d = BG_GetWeaponDef((unsigned)i);
        if (d && d->inventoryType == WEAPINVENTORY_PRIMARY && BG_WeaponAmmo(ps, (unsigned)i) > 0)
            return i;
    }
    (void)clientNum;
    return w;
}

// The nearest zombie in sight, within 2000 units: up to eight nearest are traced, every 150 ms
int FindTarget(int self, const float *eye)
{
    std::vector<std::pair<float, int>> near;
    for (int i = 0; i < level.num_entities; ++i) {
        const gentity_s *e = &g_entities[i];
        if (!IsZombie(e))
            continue;
        const float d = Dist3D(eye, e->r.currentOrigin);
        if (d < 2000.0f)
            near.push_back(std::make_pair(d, i));
    }
    std::sort(near.begin(), near.end());
    for (size_t k = 0; k < near.size() && k < 8; ++k) {
        float p[3];
        ZombieAimPoint(&g_entities[near[k].second], p);
        if (ClearLine(eye, p, self, near[k].second) && ClearShot(eye, p, self, near[k].second))
            return near[k].second;
    }
    return -1;
}

// Moves the aim toward the wanted angles: fast when far off, slowing near the target, as a player's thumb
void TurnToward(NativeBot &nb, float pitch, float yaw, int dt)
{
    const float maxStep = 540.0f * (float)dt / 1000.0f;   // degrees a second
    const float want[2] = { pitch, yaw };
    for (int i = 0; i < 2; ++i) {
        float d = AngleNormalize180(want[i] - nb.aim[i]);
        float step = d * 0.45f;
        if (step > maxStep) step = maxStep;
        if (step < -maxStep) step = -maxStep;
        if (std::fabs(d) < 1.5f) step = d;
        nb.aim[i] = AngleNormalize180(nb.aim[i] + step);
    }
}

// Where to go next on the way to goal: the next path node, or the goal itself when the way is clear
bool NextWaypoint(NativeBot &nb, int self, const float *origin, const float *eye, const float *goal, float *wp)
{
    float goalEye[3] = { goal[0], goal[1], goal[2] + 48.0f };
    if (std::fabs(goal[2] - origin[2]) < 40.0f && Dist2D(origin, goal) < 700.0f && ClearLine(eye, goalEye, self, ENTITYNUM_NONE)) {
        nb.path.clear();
        wp[0] = goal[0]; wp[1] = goal[1]; wp[2] = goal[2];
        return true;
    }
    if (nb.path.empty() || svs.time >= nb.repathAt || Dist3D(goal, nb.pathGoal) > 160.0f) {
        nb.repathAt = svs.time + 2000;
        nb.pathGoal[0] = goal[0]; nb.pathGoal[1] = goal[1]; nb.pathGoal[2] = goal[2];
        nb.path.clear();
        nb.step = 0;
        const int from = NearestNode(origin, 384.0f), to = NearestNode(goal, 384.0f);
        if (from >= 0 && to >= 0)
            nb.path = FindPath(from, to, TEAM_FREE);
        // start at the node nearest on the way, not one behind
        if (nb.path.size() > 1) {
            const float *n1 = Nodes()[nb.path[1]].constant.vOrigin;
            const float *n0 = Nodes()[nb.path[0]].constant.vOrigin;
            if (Dist2D(origin, n1) < Dist2D(n0, n1))
                nb.step = 1;
        }
    }
    while (nb.step < nb.path.size()) {
        const float *n = Nodes()[nb.path[nb.step]].constant.vOrigin;
        if (Dist2D(origin, n) < 36.0f && std::fabs(n[2] - origin[2]) < 72.0f) {
            ++nb.step;
            continue;
        }
        wp[0] = n[0]; wp[1] = n[1]; wp[2] = n[2];
        return true;
    }
    if (!nb.path.empty()) {   // past the last node: the goal
        wp[0] = goal[0]; wp[1] = goal[1]; wp[2] = goal[2];
        return true;
    }
    return false;
}

// ---- buying: the map's own trigger_use entities and their script fields
enum { BUY_WALL = 1, BUY_PERK, BUY_BOX };

bool s_zmLookupLogged;   // the lookup lines are logged once per map

// A field of a script object by name. The canonical lookup first; when it misses (seen on Zombies maps:
// level.round_number and the wall weapons' zombie_cost were never found), the object's fields by name.
unsigned FieldByName(unsigned obj, const char *name)
{
    if (!obj)
        return 0;
    const unsigned field = Canonical(name);
    unsigned id = field ? FindVariable(kInst, obj, field) : 0;
    if (id)
        return id;
    for (unsigned c = FindFirstSibling(kInst, obj); c; c = FindNextSibling(kInst, c)) {
        const char *n = CanonicalName(GetVariableName(kInst, c));
        if (n && !I_stricmp(n, name))
            return c;
    }
    return 0;
}

// Once per map: what the field lookups see, for the log
void LogFieldLookup(const char *what, unsigned obj, const char *name)
{
    const unsigned str = SL_FindString(name, kInst), lower = SL_FindLowercaseString(name, kInst);
    const unsigned canonical = Canonical(name);
    std::string fields;
    int n = 0;
    for (unsigned c = obj ? FindFirstSibling(kInst, obj) : 0; c && n < 40; c = FindNextSibling(kInst, c), ++n) {
        const unsigned vn = GetVariableName(kInst, c);
        const char *t = CanonicalName(vn);
        fields += t ? t : ("#" + std::to_string(vn));
        fields += ' ';
    }
    Com_Printf(15, "[t5] zombies bot lookup %s.%s: string %u/%u, canonical %u (count %u), direct %u, by name %u; fields: %s\n",
        what, name, str, lower, canonical, gScrVarPub[kInst].canonicalStrCount,
        canonical && obj ? FindVariable(kInst, obj, canonical) : 0, FieldByName(obj, name), fields.c_str());
}

// A script field of an entity (a map key such as zombie_cost, or one the scripts set): int or string
bool EntFieldValue(int entnum, const char *name, int *asInt, std::string *asStr)
{
    const unsigned obj = Scr_GetEntityId(kInst, entnum, 0, 0);
    const unsigned id = FieldByName(obj, name);
    if (!id)
        return false;
    VariableValue v = Scr_EvalVariable(kInst, id);
    bool ok = false;
    if (v.type == VAR_INTEGER) {
        if (asInt) *asInt = v.u.intValue;
        if (asStr) *asStr = std::to_string(v.u.intValue);
        ok = true;
    } else if (v.type == VAR_FLOAT) {
        if (asInt) *asInt = (int)v.u.floatValue;
        ok = true;
    } else if (v.type == VAR_STRING) {
        const char *t = SL_ConvertToString(v.u.stringValue, kInst);
        if (asStr) *asStr = t ? t : "";
        if (asInt) *asInt = t ? atoi(t) : 0;
        ok = true;
        SL_RemoveRefToString(kInst, v.u.stringValue);
    }
    return ok;
}

// What a wall weapon costs. The trigger has no zombie_cost of its own on the stock maps: the scripts keep the
// price in level.zombie_weapons[ <weapon name> ].cost (the table get_weapon_cost reads).
int WallWeaponCost(int entnum, const std::string &weap)
{
    int cost = 0;
    if (EntFieldValue(entnum, "zombie_cost", &cost, nullptr) && cost > 0)
        return cost;
    const unsigned tableVar = FieldByName(gScrVarPub[kInst].levelId, "zombie_weapons");
    if (!tableVar || GetValueType(kInst, tableVar) != VAR_POINTER)
        return 0;
    const unsigned table = GetVariableValueAddress(kInst, tableVar)->u.pointerValue;
    const unsigned key = SL_FindString(weap.c_str(), kInst);
    const unsigned entryVar = table && key ? FindVariable(kInst, table, key) : 0;
    if (!entryVar || GetValueType(kInst, entryVar) != VAR_POINTER)
        return 0;
    const unsigned entry = GetVariableValueAddress(kInst, entryVar)->u.pointerValue;
    const unsigned costVar = FieldByName(entry, "cost");
    if (!costVar)
        return 0;
    if (GetValueType(kInst, costVar) == VAR_INTEGER)
        return GetVariableValueAddress(kInst, costVar)->u.intValue;
    if (GetValueType(kInst, costVar) == VAR_FLOAT)
        return (int)GetVariableValueAddress(kInst, costVar)->u.floatValue;
    return 0;
}

const char *EntString(unsigned short str)
{
    return str ? SL_ConvertToString(str, kInst) : "";
}

void EntCenter(const gentity_s *e, float *c)
{
    for (int k = 0; k < 3; ++k)
        c[k] = (e->r.absmin[k] + e->r.absmax[k]) * 0.5f;
}

bool InsideBox(const gentity_s *e, const float *p, float pad)
{
    return p[0] >= e->r.absmin[0] - pad && p[0] <= e->r.absmax[0] + pad && p[1] >= e->r.absmin[1] - pad
        && p[1] <= e->r.absmax[1] + pad && p[2] >= e->r.absmin[2] - 72.0f && p[2] <= e->r.absmax[2] + pad;
}

// What the perks cost in the stock maps (the scripts set it in code, not on the machine)
int PerkCost(const std::string &perk)
{
    if (perk == "specialty_armorvest") return 2500;
    if (perk == "specialty_fastreload") return 3000;
    if (perk == "specialty_rof") return 2000;
    if (perk == "specialty_quickrevive") return 1500;
    if (perk == "specialty_longersprint") return 2000;
    if (perk == "specialty_flakjacket") return 2000;
    if (perk == "specialty_deadshot") return 1500;
    if (perk == "specialty_additionalprimaryweapon") return 4000;
    return 0;
}

int PerkRank(const std::string &perk)
{
    if (perk == "specialty_armorvest") return 50;     // Juggernog first
    if (perk == "specialty_quickrevive") return 40;
    if (perk == "specialty_fastreload") return 35;
    if (perk == "specialty_rof") return 30;
    return 10;
}

// Number of primary weapons it holds, and whether one is better than a pistol
int PrimaryCount(const playerState_s *ps, bool *nonPistol)
{
    int n = 0;
    *nonPistol = false;
    const int count = (int)BG_GetNumWeapons();
    for (int i = 1; i < count; ++i) {
        if (!BG_PlayerHasWeapon(ps, (unsigned)i))
            continue;
        const WeaponDef *d = BG_GetWeaponDef((unsigned)i);
        if (!d || d->inventoryType != WEAPINVENTORY_PRIMARY)
            continue;
        ++n;
        if (d->weapClass != WEAPCLASS_PISTOL)
            *nonPistol = true;
    }
    return n;
}

// Ammo running out: a gun with under two clips left in all
bool LowOnAmmo(const playerState_s *ps, unsigned w)
{
    const WeaponVariantDef *v = BG_GetWeaponVariantDef(w);
    const int clipSize = v && v->iClipSize > 0 ? v->iClipSize : 8;
    return BG_WeaponAmmo(ps, w) < clipSize * 2;
}

// All its guns low on ammo (or none at all)
bool AllGunsLow(const playerState_s *ps)
{
    const int count = (int)BG_GetNumWeapons();
    for (int i = 1; i < count; ++i) {
        if (!BG_PlayerHasWeapon(ps, (unsigned)i))
            continue;
        const WeaponDef *d = BG_GetWeaponDef((unsigned)i);
        if (d && d->inventoryType == WEAPINVENTORY_PRIMARY && !LowOnAmmo(ps, (unsigned)i))
            return false;
    }
    return true;
}

// level.round_number of the Zombies scripts (0 when it isn't set), read at most every 2 s
int ZombiesRound()
{
    static int s_round, s_readAt = -1000000;
    if (svs.time - s_readAt < 2000 && svs.time >= s_readAt)
        return s_round;
    s_readAt = svs.time;
    s_round = 0;
    const unsigned id = FieldByName(gScrVarPub[kInst].levelId, "round_number");
    if (id) {
        const VariableValue v = Scr_EvalVariable(kInst, id);
        if (v.type == VAR_INTEGER)
            s_round = v.u.intValue;
    }
    return s_round;
}

// Something worth buying with its points, near the player: wall weapon (while it has only pistols or one gun),
// perks (Juggernog first), the box (with points to spare). Picks the best affordable, then the nearest.
void PickPurchase(NativeBot &nb, int clientNum, const gclient_s *client, const float *hostOrigin)
{
    const playerState_s *ps = &client->ps;
    const int score = client->sess.cs.score.score;
    bool nonPistol = false;
    const int primaries = PrimaryCount(ps, &nonPistol);
    const bool allLow = AllGunsLow(ps);
    int best = -1, bestKind = 0, bestCost = 0;
    float bestValue = -1e9f;
    for (int i = com_maxclients->current.integer; i < level.num_entities; ++i) {
        const gentity_s *e = &g_entities[i];
        if (!e->r.inuse || !e->targetname || !e->r.linked)
            continue;
        const char *tn = EntString(e->targetname);
        int kind = 0;
        if (!strcmp(tn, "weapon_upgrade")) kind = BUY_WALL;
        else if (!strcmp(tn, "zombie_vending")) kind = BUY_PERK;
        else if (!strcmp(tn, "treasure_chest_use")) kind = BUY_BOX;
        else continue;
        auto tried = nb.buyTriedUntil.find(i);
        if (tried != nb.buyTriedUntil.end() && svs.time < tried->second)
            continue;
        float c[3];
        EntCenter(e, c);
        const float dBot = Dist3D(ps->origin, c), dHost = Dist3D(hostOrigin, c);
        if (dBot > 1400.0f || dHost > 900.0f)
            continue;
        int cost = 0;
        float value = 0.0f;
        if (kind == BUY_WALL) {
            std::string weap;
            if (!EntFieldValue(i, "zombie_weapon_upgrade", nullptr, &weap) || weap.empty())
                continue;
            const int w = BG_FindWeaponIndexForName(weap.c_str());
            if (w <= 0)
                continue;
            cost = WallWeaponCost(i, weap);
            if (BG_PlayerHasWeapon(ps, (unsigned)w)) {
                if (!LowOnAmmo(ps, (unsigned)w))
                    continue;
                cost = cost / 2;                           // ammo for a gun it has: half the price
                value = allLow ? 200.0f : 90.0f;
            } else {
                if (nonPistol && primaries >= 2 && !allLow)
                    continue;                              // it has its guns, with ammo: no wall buys
                value = (allLow ? 180.0f : 100.0f) + (float)cost * 0.02f;   // the dearer wall gun is the better one
            }
        } else if (kind == BUY_PERK) {
            const std::string perk = EntString(e->script_noteworthy);
            cost = PerkCost(perk);
            if (!cost || nb.perks.count(perk))
                continue;
            if (!nonPistol)
                continue;                                  // a gun first
            value = 60.0f + (float)PerkRank(perk);
        } else {
            cost = 950;
            int fieldCost = 0;
            if (EntFieldValue(i, "zombie_cost", &fieldCost, nullptr) && fieldCost > 0)
                cost = fieldCost;
            if (score < cost + 1000)
                continue;                                  // keeps points for the rest
            value = 40.0f;
        }
        if (cost <= 0 || score < cost)
            continue;
        value -= dBot * 0.02f;
        if (value > bestValue) {
            bestValue = value;
            best = i;
            bestKind = kind;
            bestCost = cost;
        }
    }
    static int s_scanLogAt;
    if (best < 0 && svs.time >= s_scanLogAt) {
        s_scanLogAt = svs.time + 15000;
        int wall = 0, perk = 0, box = 0;
        for (int i = com_maxclients->current.integer; i < level.num_entities; ++i) {
            const gentity_s *e = &g_entities[i];
            if (!e->r.inuse || !e->targetname)
                continue;
            const char *tn = EntString(e->targetname);
            wall += !strcmp(tn, "weapon_upgrade");
            perk += !strcmp(tn, "zombie_vending");
            box += !strcmp(tn, "treasure_chest_use");
        }
        int firstCost = -1;
        std::string firstWeap = "-";
        for (int i = com_maxclients->current.integer; i < level.num_entities; ++i)
            if (g_entities[i].r.inuse && g_entities[i].targetname && !strcmp(EntString(g_entities[i].targetname), "weapon_upgrade")) {
                EntFieldValue(i, "zombie_weapon_upgrade", nullptr, &firstWeap);
                firstCost = WallWeaponCost(i, firstWeap);
                if (!s_zmLookupLogged) {
                    s_zmLookupLogged = true;
                    LogFieldLookup("level", gScrVarPub[kInst].levelId, "round_number");
                    LogFieldLookup("wall weapon", Scr_GetEntityId(kInst, i, 0, 0), "zombie_cost");
                }
                break;
            }
        Com_Printf(15, "[t5] zombies bot %d: nothing to buy: %d points, map has %d wall weapons (first: %s for %d), %d perks, %d boxes\n",
                   clientNum, score, wall, firstWeap.c_str(), firstCost, perk, box);
    }
    if (best >= 0 && best != nb.buyEnt) {
        nb.buyEnt = best;
        nb.buyKind = bestKind;
        nb.buyCost = bestCost;
        nb.buyStart = 0;
        nb.buyPickedAt = svs.time;
        Com_Printf(15, "[t5] zombies bot %d: going to buy %s (%s, %d points of %d)\n", clientNum,
                   bestKind == BUY_WALL ? "a wall weapon" : bestKind == BUY_PERK ? "a perk" : "from the box",
                   EntString(g_entities[best].targetname), bestCost, score);
    }
}

void NativeBotCmd(int clientNum, usercmd_s *cmd, gclient_s *client)
{
    NativeBot &nb = s_native[clientNum];
    playerState_s *ps = &client->ps;
    const int now = svs.time;
    int dt = nb.lastTime ? now - nb.lastTime : 50;
    if (dt < 1) dt = 1;
    if (dt > 200) dt = 200;
    nb.lastTime = now;
    ++nb.frame;

    cmd->forwardmove = cmd->rightmove = 0;
    cmd->button_bits.array[0] = cmd->button_bits.array[1] = 0;
    if (!nb.aimInit) {
        nb.aim[0] = ps->viewangles[0];
        nb.aim[1] = ps->viewangles[1];
        nb.aimInit = true;
    }
    if (client->sess.sessionState != SESS_STATE_PLAYING || g_entities[clientNum].health <= 0) {
        nb.doing = "waiting to spawn";
        nb.path.clear();
        nb.target = -1;
        return;
    }

    float eye[3];
    BotEye(client, eye);
    const bool down = client->lastStand != 0;

    // --- weapon
    const int weapon = BotWeapon(clientNum, ps, s_botWeapon[clientNum]);
    if (weapon > 0) {
        cmd->weapon = (unsigned short)weapon;
        s_botWeapon[clientNum] = weapon;
    }

    // --- target
    if (now >= nb.nextScan) {
        nb.nextScan = now + 150;
        nb.target = FindTarget(clientNum, eye);
    } else if (nb.target >= 0 && !IsZombie(&g_entities[nb.target])) {
        nb.target = FindTarget(clientNum, eye);
    }
    float aimPoint[3] = {};
    nb.targetDist = 0.0f;
    if (nb.target >= 0) {
        nb.lastSeen = now;
        ZombieAimPoint(&g_entities[nb.target], aimPoint);
        nb.targetDist = Dist3D(eye, aimPoint);
    }

    // round 1: knife only (the classic start: the points go further and the ammo stays); with every gun empty,
    // the knife too
    const int round = ZombiesRound();
    bool anyAmmo = false;
    {
        const int count = (int)BG_GetNumWeapons();
        for (int i = 1; i < count && !anyAmmo; ++i)
            if (BG_PlayerHasWeapon(ps, (unsigned)i) && BG_WeaponAmmo(ps, (unsigned)i) > 0) {
                const WeaponDef *d = BG_GetWeaponDef((unsigned)i);
                anyAmmo = d && d->inventoryType == WEAPINVENTORY_PRIMARY;
            }
    }
    const bool knifeOnly = round == 1 || !anyAmmo;
    // what it is up to, every 4 s for the first 10 minutes
    static int s_infoAt[64], s_infoLines[64];
    if (now >= s_infoAt[clientNum] && s_infoLines[clientNum] < 900) {   // about an hour of play
        s_infoAt[clientNum] = now + 4000;
        ++s_infoLines[clientNum];
        Com_Printf(15, "[t5] zombies bot %d: round %d, %d points, %s, %s, buying %d\n", clientNum, round,
                   client->sess.cs.score.score, anyAmmo ? "has ammo" : "no ammo", knifeOnly ? "knife only" : "shooting",
                   nb.buyEnt);
    }

    // --- where to go
    float goal[3];
    bool haveGoal = false, reviving = false, buying = false;
    float buyLook[3] = {};
    nb.doing = nb.target >= 0 ? "fighting" : "idle";
    bool zombieClose = false;
    for (int i = 0; i < level.num_entities && !zombieClose; ++i)
        if (IsZombie(&g_entities[i]) && Dist3D(ps->origin, g_entities[i].r.currentOrigin) < 200.0f)
            zombieClose = true;
    // when each player went down (the bleed-out runs about 30 s)
    static int s_downSince[64];
    for (int i = 0; i < com_maxclients->current.integer && i < 64; ++i) {
        const bool isDown = IsPlayingPlayer(i) && g_entities[i].client->lastStand;
        if (!isDown) s_downSince[i] = 0;
        else if (!s_downSince[i]) s_downSince[i] = now;
    }
    bool atDowned = false;
    if (!down) {
        // a player who is down: go at once, shooting on the way; beside them, hold use unless a zombie is on the
        // bot, and even then once the player has been down 15 s (a revive cut short is worse than a hit)
        float best = 1800.0f;
        for (int i = 0; i < com_maxclients->current.integer; ++i) {
            if (i == clientNum || !IsPlayingPlayer(i) || !g_entities[i].client->lastStand)
                continue;
            const float d = Dist3D(ps->origin, g_entities[i].client->ps.origin);
            if (d < best) {
                best = d;
                goal[0] = g_entities[i].client->ps.origin[0];
                goal[1] = g_entities[i].client->ps.origin[1];
                goal[2] = g_entities[i].client->ps.origin[2];
                haveGoal = true;
                atDowned = d < 64.0f;
                bool zombieOnBot = false;
                for (int k = 0; k < level.num_entities && !zombieOnBot; ++k)
                    if (IsZombie(&g_entities[k]) && Dist3D(ps->origin, g_entities[k].r.currentOrigin) < 110.0f)
                        zombieOnBot = true;
                const bool urgent = i < 64 && s_downSince[i] && now - s_downSince[i] > 15000;
                reviving = atDowned && (!zombieOnBot || urgent);
            }
        }
        if (haveGoal) nb.doing = reviving ? "reviving" : atDowned ? "guarding the downed player" : "going to revive";
        // a purchase near the player, when no zombie is close (stops if the player walks away)
        float hostO[3] = {};
        bool hostFound = false;
        for (int i = 0; i < com_maxclients->current.integer; ++i)
            if (i != clientNum && IsPlayingPlayer(i) && !svs.clients[i].bIsTestClient) {
                const float *o = g_entities[i].client->ps.origin;
                hostO[0] = o[0]; hostO[1] = o[1]; hostO[2] = o[2];
                hostFound = true;
                break;
            }
        // no zombie within 400 units (250 when its guns are nearly empty: then the buy is the fight)
        const float calmRadius = !anyAmmo ? 0.0f : AllGunsLow(ps) ? 250.0f : 400.0f;
        bool nearZombie = false;
        for (int i = 0; i < level.num_entities && !nearZombie; ++i)
            if (IsZombie(&g_entities[i]) && Dist3D(ps->origin, g_entities[i].r.currentOrigin) < calmRadius)
                nearZombie = true;
        if (!haveGoal && hostFound && !nearZombie && now >= nb.nextBuyScan && nb.buyEnt < 0) {
            nb.nextBuyScan = now + 1500;
            PickPurchase(nb, clientNum, client, hostO);
        }
        if (nb.buyEnt >= 0) {
            const gentity_s *be = &g_entities[nb.buyEnt];
            float c[3];
            EntCenter(be, c);
            if (!be->r.inuse || !hostFound || Dist3D(hostO, c) > 1100.0f) {
                nb.buyEnt = -1;                            // gone, or the player left
            } else if (!haveGoal && (!nearZombie || !anyAmmo)) {
                const int score = client->sess.cs.score.score;
                if (!nb.buyStart && now - nb.buyPickedAt > 12000) {
                    // 12 s and still not at the trigger (no path, or it can't get inside): leave it a while
                    Com_Printf(15, "[t5] zombies bot %d: could not reach the purchase, back to the player\n", clientNum);
                    nb.buyTriedUntil[nb.buyEnt] = now + 60000;
                    nb.buyEnt = -1;
                } else if (InsideBox(be, ps->origin, 24.0f)) {
                    buying = true;
                    buyLook[0] = c[0]; buyLook[1] = c[1]; buyLook[2] = c[2];
                    nb.doing = "buying";
                    if (!nb.buyStart) {
                        nb.buyStart = now;
                        nb.buyScore = score;
                    }
                    if (score < nb.buyScore) {             // paid
                        Com_Printf(15, "[t5] zombies bot %d: bought (%d points left)\n", clientNum, score);
                        if (nb.buyKind == BUY_PERK)
                            nb.perks.insert(EntString(be->script_noteworthy));
                        nb.buyTriedUntil[nb.buyEnt] = now + (nb.buyKind == BUY_BOX ? 20000 : 60000);
                        if (nb.buyKind == BUY_BOX) {
                            nb.boxTakeUntil = now + 9000;  // the weapon comes up after a few seconds: take it
                            nb.buyScore = score;
                            nb.buyStart = now;
                        } else {
                            nb.buyEnt = -1;
                        }
                    } else if (nb.boxTakeUntil && now > nb.boxTakeUntil) {
                        nb.boxTakeUntil = 0;
                        nb.buyEnt = -1;
                    } else if (!nb.boxTakeUntil && now - nb.buyStart > 3000) {
                        // nothing happened (no power, not for sale now, already has it): leave it a while
                        nb.buyTriedUntil[nb.buyEnt] = now + 60000;
                        nb.buyEnt = -1;
                    }
                } else {
                    goal[0] = c[0]; goal[1] = c[1]; goal[2] = be->r.absmin[2];   // the floor under the trigger
                    haveGoal = true;
                    nb.doing = "going to buy";
                }
            }
        }
        // else the host (or the first other player)
        if (!haveGoal && !buying) {
            for (int i = 0; i < com_maxclients->current.integer; ++i) {
                if (i == clientNum || !IsPlayingPlayer(i) || svs.clients[i].bIsTestClient)
                    continue;
                const float *o = g_entities[i].client->ps.origin;
                nb.hostDist = Dist3D(ps->origin, o);
                // close behind the player: starts walking past 150 units, and keeps coming while fighting
                if (nb.hostDist > 150.0f) {
                    goal[0] = o[0]; goal[1] = o[1]; goal[2] = o[2];
                    haveGoal = true;
                    if (nb.target < 0) nb.doing = "following";
                }
                break;
            }
        }
    }

    // --- movement
    float moveDir[2] = { 0.0f, 0.0f };
    bool moving = false;
    if (!down && !reviving && !buying && !atDowned) {
        float wp[3];
        if (haveGoal && NextWaypoint(nb, clientNum, ps->origin, eye, goal, wp)) {
            moveDir[0] = wp[0] - ps->origin[0];
            moveDir[1] = wp[1] - ps->origin[1];
            moving = true;
        }
        // round 1: knife only, so it walks up to the zombie (staying near the player)
        if (knifeOnly && nb.target >= 0 && nb.targetDist > 50.0f && nb.targetDist < 450.0f && nb.hostDist < 350.0f) {
            moveDir[0] = g_entities[nb.target].r.currentOrigin[0] - ps->origin[0];
            moveDir[1] = g_entities[nb.target].r.currentOrigin[1] - ps->origin[1];
            moving = true;
        }
        // a zombie at arm's length: step back from it while shooting (not while knifing), never far from the player
        else if (!knifeOnly && nb.target >= 0 && nb.targetDist < 110.0f && nb.targetDist > 60.0f && nb.hostDist < 260.0f) {
            moveDir[0] = ps->origin[0] - g_entities[nb.target].r.currentOrigin[0];
            moveDir[1] = ps->origin[1] - g_entities[nb.target].r.currentOrigin[1];
            moving = true;
        }
        // shooting a zombie that isn't close: it stands and aims down the sights, as a player does (fired on
        // the move and from the hip the shots spread so much that it hardly ever hit). It still walks after
        // the player once they get far.
        const bool engaging = !knifeOnly && nb.target >= 0 && nb.targetDist > 150.0f && weapon > 0
            && BG_GetAmmoInClip(ps, (unsigned)weapon) > 0;
        if (engaging && nb.hostDist < 400.0f)
            moving = false;
        // stuck: no progress in a second while trying to move -> jump and sidestep, then a new path
        if (now >= nb.checkAt) {
            if (moving && Dist2D(ps->origin, nb.checkPos) < 20.0f && now >= nb.unstickUntil) {
                nb.unstickUntil = now + 700;
                nb.strafe = -nb.strafe;
                nb.repathAt = 0;
            }
            nb.checkAt = now + 1000;
            nb.checkPos[0] = ps->origin[0]; nb.checkPos[1] = ps->origin[1]; nb.checkPos[2] = ps->origin[2];
        }
    }

    // --- aim: the target, else where it walks
    if (nb.target >= 0) {
        float dir[3] = { aimPoint[0] - eye[0], aimPoint[1] - eye[1], aimPoint[2] - eye[2] }, ang[3];
        vectoangles(dir, ang);
        TurnToward(nb, AngleNormalize180(ang[0]), ang[1], dt);
        nb.aimErr = std::max(std::fabs(AngleNormalize180(ang[0] - nb.aim[0])), std::fabs(AngleNormalize180(ang[1] - nb.aim[1])));
    } else if (buying) {
        float dir[3] = { buyLook[0] - eye[0], buyLook[1] - eye[1], buyLook[2] - eye[2] }, ang[3];
        vectoangles(dir, ang);
        TurnToward(nb, AngleNormalize180(ang[0]), ang[1], dt);
    } else if (moving && (moveDir[0] != 0.0f || moveDir[1] != 0.0f)) {
        const float yaw = std::atan2(moveDir[1], moveDir[0]) * 57.29578f;
        TurnToward(nb, 0.0f, yaw, dt);
        nb.aimErr = 0.0f;
    }
    float angles[3] = { nb.aim[0], nb.aim[1], 0.0f };
    SetCmdAngles(cmd, client, angles);

    if (moving) {
        const float len = std::sqrt(moveDir[0] * moveDir[0] + moveDir[1] * moveDir[1]);
        if (len > 1.0f) {
            const float rel = (std::atan2(moveDir[1], moveDir[0]) * 57.29578f - nb.aim[1]) * 0.017453292f;
            cmd->forwardmove = (char)Clamp8((int)(std::cos(rel) * 127.0f));
            cmd->rightmove = (char)Clamp8((int)(-std::sin(rel) * 127.0f));
        }
    }
    if (now < nb.unstickUntil) {
        cmd->rightmove = (char)(nb.strafe * 127);
        if (now + 600 > nb.unstickUntil)
            cmd->button_bits.array[0] |= kBtnJump;
    }

    // --- shoot, knife, reload, revive
    const int clip = weapon > 0 ? BG_GetAmmoInClip(ps, (unsigned)weapon) : 0;
    // fire pressed for a second with the clip unchanged: what the weapon code sees (at most every 5 s)
    if (nb.fireSince && clip == nb.fireClip && now - nb.fireSince > 1000 && now >= nb.reportAt) {
        nb.reportAt = now + 5000;
        Com_Printf(15, "[t5] zombies bot %d: fire gives no shot: weapon %d ps.weapon %d state %d time %d delay %d pm_type %d "
                   "pm_flags %x eFlags %x eFlags2 %x otherFlags %x weapFlags %x fire button %u lastStand %d ground %d trace %d\n",
                   clientNum, weapon, (int)ps->weapon, ps->weaponstate, ps->weaponTime, ps->weaponDelay, ps->pm_type,
                   ps->pm_flags, ps->eFlags, ps->eFlags2, ps->otherFlags, ps->weapFlags,
                   weapon > 0 ? PM_GetWeaponFireButton((unsigned)weapon) : 0u, client->lastStand, ps->groundEntityNum,
                   g_t5FireTrace[clientNum]);
    }
    if (clip != nb.fireClip)
        nb.fireSince = 0;
    const int reserve = weapon > 0 ? BG_WeaponAmmo(ps, (unsigned)weapon) - clip : 0;
    if (reviving) {
        cmd->button_bits.array[0] |= kBtnUse;
    } else if (buying) {
        // a press, not a hold: the triggers answer to the use press (a hold would only revive)
        const bool boxWait = nb.boxTakeUntil && now < nb.boxTakeUntil - 5000;   // the box is still spinning
        if (!boxWait && (nb.frame % 6) == 0)
            cmd->button_bits.array[0] |= kBtnUse;
    } else if (nb.target >= 0) {
        if (nb.targetDist < (knifeOnly ? 72.0f : 64.0f) && now >= nb.meleeAt) {
            cmd->button_bits.array[0] |= kBtnMelee;
            nb.meleeAt = now + 450;
        } else if (knifeOnly && !down) {
            // round 1: no shots (down, it can only shoot)
        } else if (clip > 0) {
            const bool ads = nb.targetDist > 150.0f;
            if (ads)
                cmd->button_bits.array[0] |= kBtnAds;
            // fires once the aim is on the body (tighter down the sights, where the shots go where it looks)
            const float allowed = std::atan2(ads ? 14.0f : 22.0f, nb.targetDist > 1.0f ? nb.targetDist : 1.0f) * 57.29578f
                + (ads ? 0.75f : 2.0f);
            if (nb.aimErr < allowed) {
                const WeaponDef *d = BG_GetWeaponDef((unsigned)weapon);
                // full auto: hold; the others: press and let go, one shot a press
                if ((d && d->fireType == WEAPON_FIRETYPE_FULLAUTO) || (nb.frame & 1)) {
                    cmd->button_bits.array[0] |= kBtnFire;
                    if (!nb.fireSince) { nb.fireSince = now; nb.fireClip = clip; }
                }
            }
        } else if (reserve > 0 && now >= nb.reloadAt) {
            cmd->button_bits.array[0] |= kBtnReload;
            nb.reloadAt = now + 300;
        }
    } else if (weapon > 0 && reserve > 0 && now - nb.lastSeen > 1500 && now >= nb.reloadAt) {
        const WeaponVariantDef *v = BG_GetWeaponVariantDef((unsigned)weapon);
        if (v && clip < v->iClipSize / 2) {
            cmd->button_bits.array[0] |= kBtnReload;
            nb.reloadAt = now + 300;
        }
    }
}

// Jool Menu aim lock: the enemy nearest the crosshair, within 25 degrees and 2500 units, in sight and in reach
// of a bullet. Enemies are AI only (zombies, enemy soldiers): never players, never friendly AI.
int AimLockTarget(int self, const float *eye, const float *viewAngles)
{
    int best = -1;
    float bestOff = 25.0f;
    for (int i = 0; i < level.num_entities; ++i) {
        const gentity_s *e = &g_entities[i];
        if (!IsZombie(e) || (e->sentient && e->sentient->eTeam == TEAM_ALLIES))
            continue;
        if (Dist3D(eye, e->r.currentOrigin) > 2500.0f)
            continue;
        float p[3], dir[3], ang[3];
        ZombieAimPoint(e, p);
        p[2] += e->r.maxs[2] > 8.0f ? e->r.maxs[2] * 0.18f : 10.0f;   // the head rather than the chest
        dir[0] = p[0] - eye[0]; dir[1] = p[1] - eye[1]; dir[2] = p[2] - eye[2];
        vectoangles(dir, ang);
        const float dy = std::fabs(AngleNormalize180(ang[1] - viewAngles[1]));
        const float dp = std::fabs(AngleNormalize180(ang[0] - viewAngles[0]));
        const float off = std::sqrt(dy * dy + dp * dp);
        if (off >= bestOff)
            continue;
        if (!ClearLine(eye, p, self, i) || !ClearShot(eye, p, self, i))
            continue;
        bestOff = off;
        best = i;
    }
    return best;
}
}  // namespace

// Jool Menu: add one bot, take the last one away, count them
int T5_ZmBot_Add()
{
    gentity_s *ent = SV_AddTestClient();
    if (!ent)
        return -1;
    const int n = ent->s.number;
    if (n >= 0 && n < 64) {
        s_native[n] = NativeBot();
        s_native[n].on = true;
    }
    Com_Printf(15, "[t5] zombies bot %d added\n", n);
    return n;
}

bool T5_ZmBot_Kick()
{
    for (int i = com_maxclients->current.integer - 1; i > 0; --i) {
        if (i < 64 && s_native[i].on && svs.clients[i].header.state >= CS_CONNECTED && svs.clients[i].bIsTestClient) {
            s_native[i].on = false;
            SV_DropClient(&svs.clients[i], "EXE_PLAYERKICKED", 0, 1);
            return true;
        }
    }
    return false;
}

int T5_ZmBot_Count()
{
    int c = 0;
    for (int i = 1; i < com_maxclients->current.integer && i < 64; ++i)
        if (s_native[i].on && svs.clients[i].header.state >= CS_CONNECTED && svs.clients[i].bIsTestClient)
            ++c;
    return c;
}

// Jool Menu > Zombies > Bot brain (t5_zmBotBrain, saved, on by default). The bots themselves come from a bots
// script (it adds them and the game's scripts spawn them): a bot the engine added itself was never spawned
// by the Zombies scripts (no model, no animations, the game waiting for it), so that is left to the script.
// Zombies map (Campaign/Zombies build only; Multiplayer has no Zombies)
static bool ZmBotZombieMap()
{
#ifdef KISAK_SP
    return Com_IsZombieMap(Dvar_GetString("mapname"));
#else
    return false;
#endif
}

bool T5_ZmBot_BrainOn()
{
    static const dvar_s *brain;
    if (!brain)
        brain = _Dvar_RegisterBool("t5_zmBotBrain", true, 1u, "T5Jool plays the Zombies bots (move, aim, shoot, revive)");
    return brain->current.enabled;
}

// Jool Menu > Zombies > Bots (t5_zmBots, saved): how many bots T5Jool adds. They join at the moment a bots
// script's init() would add them (right after the level's scripts load, before the player joins the new map),
// so the Zombies scripts bring them in and spawn them as they did with the script. The game does not wait
// for them (getnumexpectedplayers is untouched).
int T5_ZmBot_Wanted()
{
    static const dvar_s *bots;
    if (!bots)
        bots = _Dvar_RegisterInt("t5_zmBotCount", 0, 0, 3, 0u, "Zombies bots T5Jool adds at the start of a map (not saved: only after Jool Menu > Bots)");
    int n = bots->current.integer;
    if (n > com_maxclients->current.integer - 1)
        n = com_maxclients->current.integer - 1;
    return n < 0 ? 0 : n;
}
int T5_ZmBot_Expected() { return 0; }

// Set when the level's scripts have loaded; the bots join on the first server frame after it. Added at once,
// they were dropped: the server drops every bot left from the last map right after the scripts load.
static bool s_zmBotsPending;

void T5_ZmBot_LevelInit()
{
    s_zmBotsPending = ZmBotZombieMap();
    s_zmLookupLogged = false;
    // out of Zombies (the main menu, another mode) the count goes back to 0: a new game starts without bots
    // until they are chosen again in the Jool Menu
    if (!s_zmBotsPending)
        Dvar_SetIntByName("t5_zmBotCount", 0);
}

static void ZmBotsJoin()
{
    const int wanted = T5_ZmBot_Wanted();
    int have = 0;
    for (int i = 1; i < com_maxclients->current.integer; ++i)
        if (svs.clients[i].header.state >= CS_CONNECTED && svs.clients[i].bIsTestClient)
            ++have;
    extern bool g_t5KeepLoadingBots;
    g_t5KeepLoadingBots = true;   // the bots added before stay while they load
    while (have < wanted) {
        if (T5_ZmBot_Add() < 0) {
            Com_Printf(15, "[t5] zombies bot: could not join (%d of %d)\n", have, wanted);
            break;
        }
        ++have;
    }
    g_t5KeepLoadingBots = false;
    while (have > wanted && T5_ZmBot_Kick())
        --have;
}

void T5_ZmBot_ServerFrame(int respawnFunc)
{
    (void)respawnFunc;
    if (s_zmBotsPending) {
        s_zmBotsPending = false;
        ZmBotsJoin();
    }
}

void T5_Pluto_BotCmd(int clientNum, usercmd_s *cmd)
{
    if (clientNum < 0 || clientNum >= 64)
        return;
    BotState &b = s_bots[clientNum];
    const gentity_s *ent = &g_entities[clientNum];
    const gclient_s *client = ent->client;
    if (!client)
        return;
#ifdef KISAK_SP   // multiplayer bots choose their weapons in SV_BotThink
    BotSelInit();
    if (s_botWeapon[clientNum] >= 0)
        cmd->weapon = (unsigned short)s_botWeapon[clientNum];
    else if (!cmd->weapon)
        cmd->weapon = (unsigned short)client->ps.weapon;
    if (s_botOffhand[clientNum] >= 0)
        cmd->offHandIndex = (unsigned short)s_botOffhand[clientNum];
#endif
    // T5Jool's own bot, unless a script drives it
    // T5Jool's own bot brain: drives every Zombies bot, also those a bots script added and spawned (the script
    // still brings them into the game; the brain moves, aims, shoots, reloads, knifes and revives)
    if (T5_ZmBot_BrainOn() && ZmBotZombieMap())
        s_native[clientNum].on = true;
    if (s_native[clientNum].on) {
        NativeBotCmd(clientNum, cmd, const_cast<gclient_s *>(client));
        b.custom = false;
        b.overrides = 0;
    }
    if (b.custom) {
        cmd->forwardmove = (char)b.forward;
        cmd->rightmove = (char)b.right;
        cmd->button_bits.array[0] = b.buttons[0];
        cmd->button_bits.array[1] = b.buttons[1];
        cmd->meleeChargeYaw = b.meleeYaw;
        cmd->meleeChargeDist = (unsigned char)b.meleeDist;
        cmd->pitchmove = (char)b.remotePitch;
        cmd->yawmove = (char)b.remoteYaw;
        SetCmdAngles(cmd, client, b.hasAngles ? b.angles : client->ps.viewangles);
    } else if (b.overrides) {
        if (b.overrides & OV_MOVE) {
            cmd->forwardmove = (char)b.forward;
            cmd->rightmove = (char)b.right;
        }
        if (b.overrides & OV_REMOTE) {
            cmd->pitchmove = (char)b.remotePitch;
            cmd->yawmove = (char)b.remoteYaw;
        }
        if (b.overrides & OV_MELEE) {
            cmd->meleeChargeYaw = b.meleeYaw;
            cmd->meleeChargeDist = (unsigned char)b.meleeDist;
        }
        if (b.overrides & OV_WEAPON)
            cmd->weapon = (unsigned short)(b.weapon < 0 ? cmd->weapon : b.weapon);
        if (b.overrides & OV_ANGLES)
            SetCmdAngles(cmd, client, b.angles);
        else if (b.overrides & OV_AIM_FREEZE)
            SetCmdAngles(cmd, client, b.lastAngles);
    }
    if (!b.custom) {
        for (int i = 0; i < 2; ++i)
            cmd->button_bits.array[i] = (cmd->button_bits.array[i] | b.buttons[i]) & ~b.buttonsUp[i];
    }
    if (!(b.overrides & OV_AIM_FREEZE))
        for (int i = 0; i < 3; ++i)
            b.lastAngles[i] = client->ps.viewangles[i];
    if (cmd->button_bits.testBit(0))
        ++s_botFireCmds[clientNum];
    if (cmd->button_bits.testBit(2))
        ++s_botMeleeCmds[clientNum];
    // what the script makes the bot do: every 2 s for its first 2 minutes, to debug bot scripts
    static int s_nextLog[64], s_logs[64];
    if (s_logs[clientNum] < 60 && svs.time >= s_nextLog[clientNum]) {
        s_nextLog[clientNum] = svs.time + 2000;
        ++s_logs[clientNum];
        Com_Printf(23, "[t5] bot %d: %s move %d %d buttons %08x %08x aim %.0f %.0f at %.0f %.0f %.0f health %d pm %d weapon %d state %d"
                   "; last 2 s: fire held %u cmds, melee %u, shots %u, clip %d, weapFlags %x pm_flags %x\n",
                   clientNum, b.custom ? "script" : (b.overrides ? "override" : (s_native[clientNum].on ? s_native[clientNum].doing : "idle")), (int)cmd->forwardmove,
                   (int)cmd->rightmove, cmd->button_bits.array[0], cmd->button_bits.array[1], b.hasAngles ? b.angles[0] : 0.0f,
                   b.hasAngles ? b.angles[1] : 0.0f, client->ps.origin[0], client->ps.origin[1], client->ps.origin[2],
                   ent->health, client->ps.pm_type, (int)client->ps.weapon, (int)client->ps.weaponstate,
                   s_botFireCmds[clientNum], s_botMeleeCmds[clientNum], s_botShots[clientNum],
                   BG_GetAmmoInClip(&client->ps, client->ps.weapon), (unsigned)client->ps.weapFlags,
                   (unsigned)client->ps.pm_flags);
        s_botFireCmds[clientNum] = s_botMeleeCmds[clientNum] = s_botShots[clientNum] = 0;
    }
}

void T5_Pluto_CallBuiltin(const void *fn)
{
    const auto it = s_replaced.find(fn);
    if (it == s_replaced.end()) {
        ((void (*)())fn)();
        return;
    }
    T5_Scr_RunReplacement(kInst, it->second.pos, 0);
}

void T5_Pluto_CallBuiltinMethod(const void *fn, scr_entref_t entref)
{
    const auto it = s_replaced.find(fn);
    if (it == s_replaced.end()) {
        ((void (*)(scr_entref_t))fn)(entref);
        return;
    }
    T5_Scr_RunReplacement(kInst, it->second.pos, Scr_GetEntityId(kInst, entref.entnum, entref.classnum, entref.client));
}

// Scripts are loaded again (a new level, a restart): what the old ones set up goes.
void T5_Pluto_ApiReset()
{
    s_replaced.clear();
    g_t5PlutoBuiltinReplaced = 0;
    s_dvarWatchLevel.clear();
    s_dvarWatchPlayer.clear();
    UpdateDvarHook();
    {
        std::lock_guard<std::mutex> g(s_eventMutex);
        s_dvarEvents.clear();
    }
    s_clientDvarReplies.clear();
    s_commandSubs.clear();
    s_playerEvents.clear();
    for (int h = 1; h <= 10; ++h)
        if (s_files[h].open) CloseFile(s_files[h]);
    s_random.clear();
    s_ignoredLinks.clear();
    for (PrevInput &p : s_prevInput) p = PrevInput();
    if (!Dvar_FindVar("scr_allowFileIo"))
        _Dvar_RegisterBool("scr_allowFileIo", true, 0, "Lets scripts read and write files under scriptdata/ (fs_ functions)");
}

void T5_Pluto_ClientCommand(int client)
{
    if (client < 0 || client >= 64)
        return;
    char cmd[1024];
    SV_Cmd_ArgvBuffer(0, cmd, sizeof(cmd));
    const std::string name = LowerStr(cmd);
    std::vector<std::string> args;
    for (int i = 1; i < SV_Cmd_Argc(); ++i) {
        char a[1024];
        SV_Cmd_ArgvBuffer(i, a, sizeof(a));
        args.push_back(a);
    }
    if (name == "say" || name == "say_team") {
        std::string message;
        for (const std::string &a : args) message += (message.empty() ? "" : " ") + a;
        s_playerEvents.push_back(PlayerEvent{ -1 - client, name, { message } });   // the level "say" event
    }
    Fire(client, name, args);
}

void T5_Pluto_PlayerCmd(int client, const usercmd_s *cmd)
{
    if (client < 0 || client >= 64 || s_commandSubs.find(client) == s_commandSubs.end())
        return;
    PrevInput &p = s_prevInput[client];
    if (p.valid) {
        for (const WatchedInput &w : kWatched) {
            const bool was = (p.buttons[w.bit >> 5] >> (w.bit & 31)) & 1;
            const bool now = (cmd->button_bits.array[w.bit >> 5] >> (w.bit & 31)) & 1;
            if (was != now)
                Fire(client, std::string(now ? "+" : "-") + w.name);
        }
        auto axis = [&](int before, int after, const char *pos, const char *neg) {
            const int b = before > 64 ? 1 : before < -64 ? -1 : 0, a = after > 64 ? 1 : after < -64 ? -1 : 0;
            if (b == a) return;
            if (b > 0) Fire(client, std::string("-") + pos);
            if (b < 0) Fire(client, std::string("-") + neg);
            if (a > 0) Fire(client, std::string("+") + pos);
            if (a < 0) Fire(client, std::string("+") + neg);
        };
        axis(p.forward, cmd->forwardmove, "forward", "back");
        axis(p.right, cmd->rightmove, "moveright", "moveleft");
    }
    p.buttons[0] = cmd->button_bits.array[0];
    p.buttons[1] = cmd->button_bits.array[1];
    p.forward = cmd->forwardmove;
    p.right = cmd->rightmove;
    p.valid = true;
}

// G_RunFrame: the events gathered since the last frame, as script notifies.
void T5_Pluto_Frame()
{
    std::vector<DvarEvent> dvars;
    {
        std::lock_guard<std::mutex> g(s_eventMutex);
        dvars.swap(s_dvarEvents);
    }
    auto notify = [](unsigned obj, const char *name, const std::vector<std::string> &args, const int *ints, int nints) {
        for (int i = nints - 1; i >= 0; --i) Scr_AddInt(ints[i], kInst);
        for (auto it = args.rbegin(); it != args.rend(); ++it) Scr_AddString(it->c_str(), kInst);
        const unsigned str = SL_GetString((char *)name, 0, kInst);
        T5_Scr_NotifyObject(kInst, obj, str, (unsigned)args.size() + nints);
        SL_RemoveRefToString(kInst, str);
    };
    for (const DvarEvent &e : dvars) {
        const int flags[2] = { 0, e.latched };
        const std::vector<std::string> args = { e.name, e.newValue, e.oldValue };
        if (s_dvarWatchLevel.count(e.name))
            notify(gScrVarPub[kInst].levelId, "dvar_changed", args, flags, 2);
        for (const auto &p : s_dvarWatchPlayer)
            if (p.second.count(e.name) && (e.name.compare(0, 4, "scr_") == 0 || ClientDvarAllowed(e.name)) &&
                g_entities[p.first].client)
                notify(Scr_GetEntityId(kInst, p.first, 0, 0), "dvar_changed", args, flags, 2);
    }
    std::vector<ClientDvarReply> replies;
    replies.swap(s_clientDvarReplies);
    for (const ClientDvarReply &r : replies) {
        if (!g_entities[r.client].client)
            continue;
        for (const auto &v : r.values)
            notify(Scr_GetEntityId(kInst, r.client, 0, 0), "get_client_dvar_response", { v.first, v.second }, nullptr, 0);
    }
    std::vector<PlayerEvent> events;
    events.swap(s_playerEvents);
    for (const PlayerEvent &e : events) {
        if (e.client < 0) {   // say: message, player, hidden, teamChat
            const int client = -1 - e.client;
            if (!g_entities[client].client)
                continue;
            const std::string &msg = e.args[0];
            const bool hidden = !msg.empty() && (msg[0] == '/' || msg[0] == '\\');
            Scr_AddInt(e.notify == "say_team", kInst);
            Scr_AddInt(hidden, kInst);
            Scr_AddEntity(&g_entities[client], kInst);
            Scr_AddString((hidden ? msg.substr(1) : msg).c_str(), kInst);
            const unsigned str = SL_GetString((char *)"say", 0, kInst);
            T5_Scr_NotifyObject(kInst, gScrVarPub[kInst].levelId, str, 4);
            SL_RemoveRefToString(kInst, str);
            continue;
        }
        if (g_entities[e.client].client)
            notify(Scr_GetEntityId(kInst, e.client, 0, 0), e.notify.c_str(), e.args, nullptr, 0);
    }
}

void T5_Pluto_SnapshotCanonicals(int inst)
{
    if (inst != (int)kInst)
        return;
    const unsigned count = gScrVarPub[kInst].canonicalStrCount;
    s_canonByName.clear();
    s_canonNames.assign(count + 1, std::string());
    for (unsigned str = 1; str < 0x10000; ++str) {
        const unsigned c = gScrCompilePub[kInst].canonicalStrings[str];
        if (!c || c > count)
            continue;
        const char *t = SL_ConvertToString(str, kInst);
        if (!t)
            continue;
        s_canonNames[c] = t;
        s_canonByName.emplace(LowerName(t), c);
    }
    Com_Printf(15, "[t5] script field names: %u kept\n", (unsigned)s_canonByName.size());
}

unsigned int T5_Pluto_Canonical(const char *name)
{
    return Canonical(name);
}

const char *T5_Pluto_CanonicalName(unsigned int canonical)
{
    return CanonicalName(canonical);
}

// Jool Menu aim lock (SP only: Campaign and Zombies, against AI). While the player aims down the sights the
// view turns onto the enemy nearest the crosshair, quickly but not in one jump.
void T5_AimLock_Frame(int clientNum)
{
    if (!IsPlayingPlayer(clientNum))
        return;
    gentity_s *ent = &g_entities[clientNum];
    playerState_s *ps = &ent->client->ps;
    if (ps->fWeaponPosFrac < 0.5f)
        return;   // only while aiming down the sights
    static int s_target = -1, s_scanAt;
    float eye[3];
    BotEye(ent->client, eye);
    const int now = svs.time;
    if (now >= s_scanAt || s_target < 0 || !IsZombie(&g_entities[s_target])) {
        s_scanAt = now + 100;
        s_target = AimLockTarget(clientNum, eye, ps->viewangles);
    }
    if (s_target < 0)
        return;
    float p[3], dir[3], want[3];
    ZombieAimPoint(&g_entities[s_target], p);
    p[2] += g_entities[s_target].r.maxs[2] > 8.0f ? g_entities[s_target].r.maxs[2] * 0.18f : 10.0f;
    dir[0] = p[0] - eye[0]; dir[1] = p[1] - eye[1]; dir[2] = p[2] - eye[2];
    vectoangles(dir, want);
    float ang[3] = { ps->viewangles[0], ps->viewangles[1], ps->viewangles[2] };
    for (int k = 0; k < 2; ++k)
        ang[k] += AngleNormalize180(want[k] - ang[k]) * 0.5f;   // half the way each server frame
    SetClientViewAngle(ent, ang);
}
