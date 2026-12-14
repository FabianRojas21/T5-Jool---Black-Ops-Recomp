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
        if (on) b[bit >> 5] |= 1u << (bit & 31); else b[bit >> 5] &= ~(1u << (bit & 31));
    };
    if (in.bit == -2) {
        b[0] = b[1] = on ? ~0u : 0u;
        return;
    }
    if (in.bit == -1) {                       // stand: up from crouch and prone
        b[0] &= ~((1u << 8) | (1u << 9));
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
unsigned Canonical(const char *name)
{
    const unsigned str = SL_FindLowercaseString(name, kInst);
    return str ? gScrCompilePub[kInst].canonicalStrings[str] : 0;
}

const char *CanonicalName(unsigned canonical)
{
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
        BotSelInit();
        s_botWeapon[clientNum] = s_botOffhand[clientNum] = -1;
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
    if (cmd->button_bits.array[0] & 1u)
        ++s_botFireCmds[clientNum];
    if (cmd->button_bits.array[0] & 4u)
        ++s_botMeleeCmds[clientNum];
    // what the script makes the bot do: every 2 s for its first 2 minutes, to debug bot scripts
    static int s_nextLog[64], s_logs[64];
    if (s_logs[clientNum] < 60 && svs.time >= s_nextLog[clientNum]) {
        s_nextLog[clientNum] = svs.time + 2000;
        ++s_logs[clientNum];
        Com_Printf(23, "[t5] bot %d: %s move %d %d buttons %08x %08x aim %.0f %.0f at %.0f %.0f %.0f health %d pm %d weapon %d state %d"
                   "; last 2 s: fire held %u cmds, melee %u, shots %u, clip %d, weapFlags %x pm_flags %x\n",
                   clientNum, b.custom ? "script" : (b.overrides ? "override" : "idle"), (int)cmd->forwardmove,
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

const char *T5_Pluto_CanonicalName(unsigned int canonical)
{
    return CanonicalName(canonical);
}
