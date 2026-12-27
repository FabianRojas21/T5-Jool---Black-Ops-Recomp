// Jool Menu, the T5Jool mod menu: player, weapon, game and view options for the player who runs the game
// (solo, campaign, offline bots, or the host of a co-op / LAN / online game). On someone else's
// server it stays closed: the server is not ours to change.
//
// Opens by holding L3 + R3 on a controller for 600 ms (never from touch buttons), or the JOOL button of the touch controls. Pad: up/down move,
// left/right change a value, A selects, B goes back. Touch: tap a row.
//
// Everything runs on the main thread, between frames, straight on the server's entities.
#include "t5_modmenu.h"
#include "t5_camo.h"
#include "t5_pluto.h"

#include <bgame/bg_local.h>
#include <bgame/bg_weapons.h>
#include <bgame/bg_weapons_def.h>
#include <client/client.h>
#include <client_mp/cl_main_mp.h>
#include <game/g_weapon.h>
#include <game_mp/g_combat_mp.h>
#include <game_mp/g_main_mp.h>
#include <game_mp/g_misc_mp.h>
#include <gfx_d3d/r_font.h>
#include <gfx_d3d/r_material.h>
#include <gfx_d3d/r_rendercmds.h>
#include <qcommon/common.h>
#include <server_mp/sv_main_mp.h>
#include <universal/dvar.h>
#include <sound/snd_bank.h>
#include <qcommon/cmd.h>
#include <server_mp/sv_init_mp.h>
#include <win32/win_shared.h>
#ifdef KISAK_SP
#include <clientscript/cscr_compiler.h>
#include <clientscript/cscr_main.h>
#include <clientscript/cscr_stringlist.h>
#include <clientscript/cscr_variable.h>
#include <clientscript/cscr_vm.h>
#include <game_mp/g_spawn_mp.h>
#include <cgame/cg_hudelem.h>
#include <qcommon/cm_trace.h>
#include <server/sv_world.h>
#endif

#include <windows.h>
#include <XInput.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

bool T5_TouchShape(int kind, float cx, float cy, float r, const float *rgba);
int Add_Ammo(gentity_s *ent, unsigned int weaponIndex, unsigned __int8 weaponModel, int count, int fillClip);

extern "C" void T5_VkCaptureSoon(int ms) __attribute__((weak));

namespace
{
enum Page { MAIN, PLAYER, WEAPONS, GIVE, GAME, VIEW, ZOMBIES };
struct Row
{
    std::string label, value;
    int id;
};

bool s_open;
Page s_page = MAIN;
int s_cursor, s_giveFirst;
bool s_infiniteAmmo;
// T5Jool: aim lock (Campaign and Zombies only: it turns onto AI enemies, never onto players)
bool s_aimLock;
bool s_wallhack;   // boxes on the AI enemies, through walls (Campaign and Zombies only)
int s_speedStep, s_timeStep, s_gravityStep;
bool s_havePos;
float s_pos[3], s_ang[3];
unsigned s_ammoAt;
char s_notice[96];          // fixed buffer: the server thread writes notices too (Zombies jobs)
unsigned s_noticeUntil;
WORD s_prevButtons;
std::vector<Row> s_rows;
float s_rowX, s_rowY, s_rowW, s_rowH;   // last drawn layout, for touch
float s_panelTop, s_panelBottom;         // the whole panel, header and footer included
float s_btnX, s_btnY, s_btnS;            // the MOD button (touch)

const int kSpeeds[] = { 190, 285, 380 };
const float kTimes[] = { 1.0f, 0.5f, 0.25f, 2.0f };
const int kGravity[] = { 800, 400, 200 };

enum Id
{
    GO_PLAYER = 1, GO_WEAPONS, GO_GAME, GO_VIEW, CLOSE, BACK,
    GOD, DEMIGOD, AMMO_INF, AIM_LOCK, WALLHACK, NOTARGET, NOCLIP, UFO, SPEED, HEAL, POINTS, POINTS_MAX,
    REFILL, PAP, GOLD, GO_GIVE, TAKE, GIVE_PREV, GIVE_NEXT,
    KILL_ALL, FREEZE_AI, NO_SPAWN, TIMESCALE, GRAVITY,
    THIRD, SAVE_POS, LOAD_POS, CAPTURE,
    GO_ZOMBIES, ZM_PERK, ZM_ALL_PERKS, ZM_ROUND, ZM_POWERUP, ZM_BOT_ADD, ZM_BOT_KICK,
    GIVE_WEAPON = 1000,
};

void Notice(const std::string &s)
{
    snprintf(s_notice, sizeof(s_notice), "%s", s.c_str());
    s_noticeUntil = Sys_Milliseconds() + 2500;
}

// The player is the host (or alone): a server runs here, in a level, and local client 0 plays on it.
// Installed or not: the launcher's Settings > Mods > T5Jool Mod Menu (bo1_modmenu, off by default).
bool Installed()
{
    static const dvar_t *on = _Dvar_RegisterBool("bo1_modmenu", false, 1, "T5Jool: the built-in mod menu is installed");
    // first-person weapon camo (src/t5/t5_camo.cpp); kept in the config, so it stays on between games
    static const dvar_t *camo = _Dvar_RegisterInt("bo1_camo", 0, 0, 63, 1, "T5Jool: weapon camo (0 off, built-in, then camos/*.png)");
    (void)camo;
    return on && on->current.enabled;
}

gentity_s *HostPlayer()
{
    if (!Installed())
        return nullptr;
    if (!com_sv_running || !com_sv_running->current.enabled || sv.state != SS_GAME || Com_IsMenuLevel(nullptr))
        return nullptr;
    if (CL_GetLocalClientConnectionState(0) != CA_ACTIVE)
        return nullptr;
    gentity_s *ent = &g_entities[0];
    if (!ent->r.inuse || !ent->client)
        return nullptr;
#ifdef KISAK_MP
    // Multiplayer: only against bots. With another person in the match it would be cheating on them.
    if (svs.clients)
        for (int i = 1; i < sv_maxclients->current.integer; ++i)
            if (svs.clients[i].header.state >= CS_CONNECTED && !svs.clients[i].bIsTestClient)
                return nullptr;
#endif
    return ent;
}

const char *OnOff(bool b) { return b ? "ON" : "OFF"; }

// Dvars read and flipped whatever their type: cg_thirdPerson is an int (0-2), not a bool, and
// Dvar_GetBool on it asserted and then crashed reading a missing string.
bool DvarOn(const char *name)
{
    const dvar_t *d = Dvar_FindVar(name);
    if (!d) return false;
    switch (d->type)
    {
    case DVAR_TYPE_BOOL: return d->current.enabled;
    case DVAR_TYPE_INT: return d->current.integer != 0;
    case DVAR_TYPE_FLOAT: return d->current.value != 0.0f;
    default: return false;
    }
}
void DvarToggle(const char *name)
{
    const dvar_t *d = Dvar_FindVar(name);
    if (!d) return;
    const bool on = DvarOn(name);
    switch (d->type)
    {
    case DVAR_TYPE_BOOL: Dvar_SetBoolByName(name, !on); break;
    case DVAR_TYPE_INT: Dvar_SetIntByName(name, on ? 0 : 1); break;
    case DVAR_TYPE_FLOAT: Dvar_SetFloatByName(name, on ? 0.0f : 1.0f); break;
    default: break;
    }
}

int NumWeapons()
{
    const int n = (int)BG_GetNumWeapons();
    return n > 1 ? n : 1;
}

const char *WeaponName(int index)
{
    const WeaponVariantDef *v = BG_GetWeaponVariantDef(index);
    return v && v->szInternalName ? v->szInternalName : "";
}

// Weapons this map really has. The weapon table of a Zombies map lists more than its zone loads:
// the AK-47 in Kino der Toten is registered, but its fire sounds are not there, so it fired in
// silence. A weapon counts when its fire sound resolves (or it has none). Worked out once per map.
std::vector<char> s_avail;
std::string s_availMap;
bool Available(int index)
{
    const std::string map = Dvar_GetString("mapname");
    const int n = NumWeapons();
    if (map != s_availMap || (int)s_avail.size() != n)
    {
        s_availMap = map;
        s_avail.assign(n, 0);
        for (int i = 1; i < n; ++i)
        {
            if (!WeaponName(i)[0] || !BG_CanPlayerHaveWeapon(i))
                continue;
            const WeaponDef *def = BG_GetWeaponDef(i);
            const char *fire = def ? (def->fireSoundPlayer && def->fireSoundPlayer[0] ? def->fireSoundPlayer : def->fireSound) : nullptr;
            s_avail[i] = !fire || !fire[0] || !SND_Active() || SND_FindAlias(fire) != nullptr;
        }
    }
    return index > 0 && index < n && s_avail[index];
}

#ifdef KISAK_SP
// ---- Zombies: perks, rounds and power-ups go through the map's own scripts ----------------------
// The functions are looked up while the level's scripts load (T5_ModMenu_ScriptsLoaded) and run on the
// server frame (T5_ModMenu_ServerFrame), never from the input thread the menu runs on.
struct Named { const char *name, *label; };
const Named kPerks[] = {
    { "specialty_armorvest", "Juggernog" }, { "specialty_fastreload", "Speed Cola" },
    { "specialty_rof", "Double Tap" }, { "specialty_quickrevive", "Quick Revive" },
    { "specialty_longersprint", "Stamin-Up" }, { "specialty_additionalprimaryweapon", "Mule Kick" },
    { "specialty_flakjacket", "PhD Flopper" }, { "specialty_deadshot", "Deadshot Daiquiri" },
};
const int kPerkCount = sizeof(kPerks) / sizeof(kPerks[0]);
const Named kPowerups[] = {
    { "full_ammo", "Max Ammo" }, { "insta_kill", "Insta-Kill" }, { "double_points", "Double Points" },
    { "nuke", "Nuke" }, { "carpenter", "Carpenter" }, { "fire_sale", "Fire Sale" },
};
const int kPowerupCount = sizeof(kPowerups) / sizeof(kPowerups[0]);
int s_perk, s_powerup, s_roundTarget = 1;
int s_givePerkFunc, s_powerupDropFunc, s_respawnFunc;

enum JobKind { JOB_PERK, JOB_ROUND, JOB_POWERUP, JOB_BOT_ADD, JOB_BOT_KICK };
struct Job { JobKind kind; int arg; };
std::vector<Job> s_jobs;
std::mutex s_jobsLock;        // the menu runs on the input thread, the jobs on the server thread
std::vector<Job> s_jobsIn;

void Queue(JobKind kind, int arg)
{
    std::lock_guard<std::mutex> lock(s_jobsLock);
    if (s_jobsIn.size() < 32)
        s_jobsIn.push_back({ kind, arg });
}

// Script object fields are named by canonical string (as the compiler emits them), not by the string id: by
// string id the lookup never found level.round_number ("this map has no round counter").
unsigned LevelField(const char *name)
{
    // The engine frees the canonical strings once the scripts have loaded, so canonicalStrings[] can no
    // longer be read then: the names kept at that moment come from the Pluto API.
    const unsigned canonical = T5_Pluto_Canonical(name);
    if (!canonical)
        return 0;
    return FindVariable(SCRIPTINSTANCE_SERVER, gScrVarPub[SCRIPTINSTANCE_SERVER].levelId, canonical);
}
int LevelInt(const char *name, int fallback)
{
    const unsigned id = LevelField(name);
    if (!id || GetValueType(SCRIPTINSTANCE_SERVER, id) != VAR_INTEGER)
        return fallback;
    return GetVariableValueAddress(SCRIPTINSTANCE_SERVER, id)->u.intValue;
}
bool SetLevelInt(const char *name, int value)
{
    const unsigned id = LevelField(name);
    if (!id || GetValueType(SCRIPTINSTANCE_SERVER, id) != VAR_INTEGER)
        return false;
    GetVariableValueAddress(SCRIPTINSTANCE_SERVER, id)->u.intValue = value;
    return true;
}
#endif

void Build(gentity_s *ent)
{
    s_rows.clear();
    auto add = [](const std::string &l, const std::string &v, int id) { s_rows.push_back({ l, v, id }); };
    switch (s_page)
    {
    case MAIN:
        add("Player", ">", GO_PLAYER);
        add("Weapons", ">", GO_WEAPONS);
        add("Game", ">", GO_GAME);
        add("View and position", ">", GO_VIEW);
#ifdef KISAK_SP
        if (Com_IsZombieMap(Dvar_GetString("mapname")))
            add("Zombies", ">", GO_ZOMBIES);
#endif
        add("Close", "", CLOSE);
        break;
    case PLAYER:
        add("God mode", OnOff(ent->flags & 1), GOD);
        add("Demi-god (take damage, never die)", OnOff(ent->flags & 2), DEMIGOD);
        add("Infinite ammo", OnOff(s_infiniteAmmo), AMMO_INF);
#ifdef KISAK_SP
        add("Aim lock (while aiming, AI only)", OnOff(s_aimLock), AIM_LOCK);
        add("See enemies through walls (AI only)", OnOff(s_wallhack), WALLHACK);
#endif
        add("No target (enemies ignore you)", OnOff(ent->flags & 4), NOTARGET);
        add("Noclip (fly through walls)", OnOff(ent->client->flags & 1), NOCLIP);
        add("UFO (fly)", OnOff(ent->client->flags & 2), UFO);
        add("Speed", std::to_string(kSpeeds[s_speedStep]), SPEED);
        add("Refill health", "", HEAL);
#ifdef KISAK_SP
        if (Com_IsZombieMap(Dvar_GetString("mapname")))
        {
            add("Points +5000", std::to_string(ent->client->sess.cs.score.score), POINTS);
            add("Points to 999,999", "", POINTS_MAX);
        }
#endif
        add("Back", "", BACK);
        break;
    case WEAPONS:
        add("Refill ammo", "", REFILL);
#ifdef KISAK_SP
        if (Com_IsZombieMap(Dvar_GetString("mapname")))
#endif
            add("Pack-a-Punch this weapon", "", PAP);
        add("Camo", T5_CamoName(Dvar_GetInt("bo1_camo")), GOLD);
        add("Give a weapon", ">", GO_GIVE);
        add("Take this weapon", "", TAKE);
        add("Back", "", BACK);
        break;
    case GIVE:
    {
        const int per = 8, n = NumWeapons();
        if (s_giveFirst >= n) s_giveFirst = 1;
        int shown = 0, i = s_giveFirst;
        for (; i < n && shown < per; ++i)
        {
            if (!Available(i))
                continue;
            add(WeaponName(i), "", GIVE_WEAPON + i);
            ++shown;
        }
        if (s_giveFirst > 1) add("Previous", "<", GIVE_PREV);
        if (i < n) add("Next", ">", GIVE_NEXT);
        add("Back", "", BACK);
        break;
    }
    case GAME:
        add("Kill all enemies", "", KILL_ALL);
        add("Freeze AI", OnOff(!DvarOn("g_ai")), FREEZE_AI);
        add("Stop AI spawning", OnOff(DvarOn("ai_disableSpawn")), NO_SPAWN);
        {
            char t[16];
            snprintf(t, sizeof(t), "x%g", kTimes[s_timeStep]);
            add("Time scale", t, TIMESCALE);
        }
        add("Gravity", std::to_string(kGravity[s_gravityStep]), GRAVITY);
        add("Back", "", BACK);
        break;
#ifdef KISAK_SP
    case ZOMBIES:
        add("Give perk  (Left / Right to pick)", kPerks[s_perk].label, ZM_PERK);
        add("Give all perks", "", ZM_ALL_PERKS);
        add("Go to round  (Left / Right to pick)", std::to_string(s_roundTarget) + "  (now " + std::to_string(LevelInt("round_number", 0)) + ")", ZM_ROUND);
        add("Drop power-up  (Left / Right to pick)", kPowerups[s_powerup].label, ZM_POWERUP);
        add("Pack-a-Punch this weapon", "", PAP);
        add("Bots (experimental)", std::to_string(T5_ZmBot_Wanted()) + "  <  >", ZM_BOT_ADD);
        add("Restart the map with them", std::to_string(T5_ZmBot_Count()) + " in game now", ZM_BOT_KICK);
        add("Back", "", BACK);
        break;
#endif
    case VIEW:
        add("Third person", OnOff(DvarOn("cg_thirdPerson")), THIRD);
        add("Save position", "", SAVE_POS);
        add("Go to saved position", s_havePos ? "" : "(none)", LOAD_POS);
        if (T5_VkCaptureSoon) add("Capture frame (debug, Vulkan)", "", CAPTURE);
        add("Back", "", BACK);
        break;
    }
    if (s_cursor >= (int)s_rows.size()) s_cursor = (int)s_rows.size() - 1;
    if (s_cursor < 0) s_cursor = 0;
}

void Go(Page p)
{
    s_page = p;
    s_cursor = 0;
}

void RefillAmmo(gentity_s *ent)
{
    for (int slot = 0; slot < 15; ++slot)
        if (ent->client->ps.heldWeapons[slot].weapon)
            Add_Ammo(ent, ent->client->ps.heldWeapons[slot].weapon, 0, 998, 1);
}

void Give(gentity_s *ent, int index)
{
    playerState_s &ps = ent->client->ps;
#ifdef KISAK_SP
    // Zombies allows two primary weapons (the map's scripts take any extra one, with the box sound,
    // and fall back to the pistol): like a wall buy, the new weapon replaces the one in your hands
    // when both slots are taken.
    if (Com_IsZombieMap(Dvar_GetString("mapname")))
    {
        const WeaponDef *def = BG_GetWeaponDef(index);
        if (def && def->inventoryType == WEAPINVENTORY_PRIMARY)
        {
            int primaries = 0, last = 0;
            for (int slot = 0; slot < 15; ++slot)
            {
                const int w = ps.heldWeapons[slot].weapon;
                const WeaponDef *d = w ? BG_GetWeaponDef(w) : nullptr;
                if (w && w != index && d && d->inventoryType == WEAPINVENTORY_PRIMARY)
                {
                    ++primaries;
                    last = w;
                }
            }
            if (primaries >= 2)
            {
                const WeaponDef *cur = ps.weapon ? BG_GetWeaponDef(ps.weapon) : nullptr;
                const int drop = cur && cur->inventoryType == WEAPINVENTORY_PRIMARY ? (int)ps.weapon : last;
                BG_TakePlayerWeapon(&ps, drop);
            }
        }
    }
#endif
    renderOptions_s options{};
    G_GivePlayerWeapon(&ps, index, 0, options);
    Add_Ammo(ent, index, 0, 998, 1);
    G_SelectWeaponIndex(ent->s.number, index);   // in your hands right away
    Notice(std::string("Given: ") + WeaponName(index));
}

void Activate(gentity_s *ent, int id, int dir)
{
    const bool change = dir != 0;
    switch (id)
    {
    case GO_PLAYER: Go(PLAYER); return;
    case GO_WEAPONS: Go(WEAPONS); return;
    case GO_GAME: Go(GAME); return;
    case GO_VIEW: Go(VIEW); return;
    case GO_GIVE: s_giveFirst = 1; Go(GIVE); return;
#ifdef KISAK_SP
    case GO_ZOMBIES:
        s_roundTarget = LevelInt("round_number", 1) + 1;
        Go(ZOMBIES);
        return;
    case ZM_PERK:
        if (change) { s_perk = (s_perk + (dir < 0 ? kPerkCount - 1 : 1)) % kPerkCount; return; }
        Queue(JOB_PERK, s_perk);
        return;
    case ZM_ALL_PERKS:
        if (!change) for (int i = 0; i < kPerkCount; ++i) Queue(JOB_PERK, i);
        return;
    case ZM_ROUND:
        if (change) { s_roundTarget += dir < 0 ? -1 : 1; if (s_roundTarget < 1) s_roundTarget = 1; if (s_roundTarget > 255) s_roundTarget = 255; return; }
        Queue(JOB_ROUND, s_roundTarget);
        return;
    case ZM_POWERUP:
        if (change) { s_powerup = (s_powerup + (dir < 0 ? kPowerupCount - 1 : 1)) % kPowerupCount; return; }
        Queue(JOB_POWERUP, s_powerup);
        return;
    case ZM_BOT_ADD:
    {
        int n = T5_ZmBot_Wanted() + (change ? (dir < 0 ? -1 : 1) : 1);
        if (n > 3) n = change ? 3 : 0;
        if (n < 0) n = 0;
        Dvar_SetIntByName("t5_zmBotCount", n);
        Notice("Experimental. Bots join when the map starts: Restart the map with them");
        return;
    }
    case ZM_BOT_KICK:
        if (!change) Queue(JOB_BOT_KICK, 0);
        return;
#endif
    case CLOSE: s_open = false; return;
    // after the menu has closed, so the frame is the plain view
    case CAPTURE:
        if (!change && T5_VkCaptureSoon) { s_open = false; T5_VkCaptureSoon(3000); Notice("Capturing a frame..."); }
        return;
    case BACK: Go(s_page == GIVE ? WEAPONS : MAIN); return;
    case GOD: ent->flags ^= 1; return;
    case DEMIGOD: ent->flags ^= 2; return;
    case NOTARGET: ent->flags ^= 4; return;
    case NOCLIP: ent->client->flags ^= 1; return;
    case UFO: ent->client->flags ^= 2; return;
    case AMMO_INF: s_infiniteAmmo = !s_infiniteAmmo; return;
    case AIM_LOCK: s_aimLock = !s_aimLock; return;
    case WALLHACK: s_wallhack = !s_wallhack; return;
    case SPEED:
        s_speedStep = (s_speedStep + (dir < 0 ? 2 : 1)) % 3;
        Dvar_SetIntByName("g_speed", kSpeeds[s_speedStep]);
        return;
    case HEAL:
        ent->health = ent->client->ps.stats[2] > 0 ? ent->client->ps.stats[2] : 100;
        Notice("Health refilled");
        return;
    case REFILL: RefillAmmo(ent); Notice("Ammo refilled"); return;
    // Zombies points are the player's score field (script's self.score is the same value), so the
    // HUD and every purchase see them at once.
    case POINTS:
        ent->client->sess.cs.score.score += 5000;
        Notice("+5000 points");
        return;
    case POINTS_MAX:
        ent->client->sess.cs.score.score = 999999;
        Notice("999,999 points");
        return;
    case GOLD:
    {
        const int n = T5_CamoCount(), cur = Dvar_GetInt("bo1_camo");
        Dvar_SetIntByName("bo1_camo", ((cur + (dir < 0 ? -1 : 1)) % n + n) % n);
        return;
    }
    case PAP:
    {
        const int cur = ent->client->ps.weapon;
        std::string base = WeaponName(cur);
        if (base.empty()) return;
        const size_t zm = base.rfind("_zm");
        const std::string up = zm != std::string::npos ? base.substr(0, zm) + "_upgraded_zm" : base + "_upgraded";
        // Look the upgraded weapon up only: BG_GetWeaponIndexForName would load and register a weapon
        // the level never precached (every campaign weapon), which crashed the game.
        const int index = (int)BG_FindWeaponIndexForName(up.c_str());
        if (index <= 0 || !Available(index)) { Notice("No Pack-a-Punch version of this weapon on this map"); return; }
        BG_TakePlayerWeapon(&ent->client->ps, cur);
        Give(ent, index);
        return;
    }
    case TAKE:
        if (ent->client->ps.weapon)
        {
            Notice(std::string("Taken: ") + WeaponName(ent->client->ps.weapon));
            BG_TakePlayerWeapon(&ent->client->ps, ent->client->ps.weapon);
        }
        return;
    case GIVE_PREV:
    {
        // back by one page: walk down until eight weapons are behind
        int i = s_giveFirst - 1, count = 0;
        for (; i > 1 && count < 8; --i)
            if (Available(i)) ++count;
        s_giveFirst = i < 1 ? 1 : i;
        s_cursor = 0;
        return;
    }
    case GIVE_NEXT:
    {
        int i = s_giveFirst, count = 0;
        for (; i < NumWeapons() && count < 8; ++i)
            if (Available(i)) ++count;
        s_giveFirst = i;
        s_cursor = 0;
        return;
    }
    case KILL_ALL:
    {
        int killed = 0;
        for (int i = 0; i < level.num_entities; ++i)
        {
            gentity_s *e = &g_entities[i];
            if (!e->r.inuse || e->s.eType != ET_ACTOR || e->health <= 0)
                continue;
            G_Damage(e, ent, ent, nullptr, nullptr, e->health + 100000, 0, MOD_UNKNOWN, 0, HITLOC_NONE, 0, 0, 0);
            ++killed;
        }
        Notice("Killed " + std::to_string(killed));
        return;
    }
    case FREEZE_AI: DvarToggle("g_ai"); return;
    case NO_SPAWN: DvarToggle("ai_disableSpawn"); return;
    case TIMESCALE:
        s_timeStep = (s_timeStep + (dir < 0 ? 3 : 1)) % 4;
        Dvar_SetFloatByName("timescale", kTimes[s_timeStep]);
        return;
    case GRAVITY:
        s_gravityStep = (s_gravityStep + (dir < 0 ? 2 : 1)) % 3;
        Dvar_SetFloatByName("bg_gravity", (float)kGravity[s_gravityStep]);
        return;
    case THIRD: DvarToggle("cg_thirdPerson"); return;
    case SAVE_POS:
        memcpy(s_pos, ent->client->ps.origin, sizeof(s_pos));
        memcpy(s_ang, ent->client->ps.viewangles, sizeof(s_ang));
        s_havePos = true;
        Notice("Position saved");
        return;
    case LOAD_POS:
        if (s_havePos)
        {
            float pos[3], ang[3];
            memcpy(pos, s_pos, sizeof(pos));
            memcpy(ang, s_ang, sizeof(ang));
            TeleportPlayer(ent, pos, ang);
        }
        return;
    default:
        if (id >= GIVE_WEAPON && !change)
            Give(ent, id - GIVE_WEAPON);
        return;
    }
}

void Choose(int dir)
{
    gentity_s *ent = HostPlayer();
    if (!ent) { s_open = false; return; }
    Build(ent);
    if (s_cursor < (int)s_rows.size())
        Activate(ent, s_rows[s_cursor].id, dir);
}

void Back()
{
    if (s_page == MAIN) s_open = false;
    else Go(s_page == GIVE ? WEAPONS : MAIN);
}
} // namespace

bool T5_ModMenu_Open() { return s_open; }

// "t5_modmenu" in the console (bind a key to it on PC)
static cmd_function_s s_modMenuCmd;
static void ModMenuCmd() { T5_ModMenu_Toggle(); }
static void RegisterCommand()
{
    static bool done;
    if (!done)
    {
        done = true;
        Cmd_AddCommandInternal("t5_modmenu", ModMenuCmd, &s_modMenuCmd);
    }
}

void T5_ModMenu_Toggle()
{
    if (s_open) { s_open = false; return; }
    if (!Installed())
        return;   // not installed: the combo and the command do nothing
    if (!HostPlayer())
    {
        Notice(com_sv_running && com_sv_running->current.enabled ? "Jool Menu: not available here"
                                                                  : "Jool Menu: only in your own game (solo or as host)");
        return;
    }
    s_open = true;
    Go(MAIN);
}

void T5_ModMenu_Pad(XINPUT_GAMEPAD *g, unsigned short touchButtons)
{
    const WORD now = g->wButtons, pressed = now & ~s_prevButtons;
    s_prevButtons = now;
    const WORD combo = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
    // T5Jool: only a controller's own stick clicks open the menu. With touch, the stick pushed past its edge
    // sends L3 (sprint) and the knife button sends R3, so knifing while running opened it by accident;
    // touch players have the JOOL button.
    // On a controller sprint is L3 and the knife is R3 too, so a quick knife while running is the same
    // combo: both must be held together for 600 ms (a knife is a tap).
    static WORD s_prevPad;
    static unsigned s_comboSince;
    static bool s_comboFired;
    const WORD pad = now & ~touchButtons;
    s_prevPad = pad;
    if ((pad & combo) == combo)
    {
        const unsigned t = static_cast<unsigned>(Sys_Milliseconds());
        if (!s_comboSince)
            s_comboSince = t ? t : 1;
        else if (!s_comboFired && t - s_comboSince >= 600u)
        {
            s_comboFired = true;
            T5_ModMenu_Toggle();
        }
    }
    else
    {
        s_comboSince = 0;
        s_comboFired = false;
    }
    if (!s_open)
        return;
    if (pressed & XINPUT_GAMEPAD_DPAD_UP) --s_cursor;
    if (pressed & XINPUT_GAMEPAD_DPAD_DOWN) ++s_cursor;
    if (s_cursor < 0) s_cursor = s_rows.empty() ? 0 : (int)s_rows.size() - 1;
    if (!s_rows.empty() && s_cursor >= (int)s_rows.size()) s_cursor = 0;
    if (pressed & XINPUT_GAMEPAD_A) Choose(0);
    if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT) Choose(1);
    if (pressed & XINPUT_GAMEPAD_DPAD_LEFT) Choose(-1);
    if (pressed & XINPUT_GAMEPAD_B) Back();
    // the menu has the buttons; the sticks keep moving the player, and L3 (sprint, also what the touch
    // stick sends when pushed past its edge) keeps working unless it is part of the L3 + R3 combo
    const WORD keep = (pad & combo) == combo ? 0 : (now & XINPUT_GAMEPAD_LEFT_THUMB);
    g->wButtons = keep;
    g->bLeftTrigger = g->bRightTrigger = 0;
}

bool T5_ModMenu_Tap(float x, float y)
{
    if (s_btnS > 0 && x >= s_btnX && x <= s_btnX + s_btnS && y >= s_btnY && y <= s_btnY + s_btnS)
    {
        T5_ModMenu_Toggle();
        return true;
    }
    if (!s_open)
        return false;
    if (x >= s_rowX && x <= s_rowX + s_rowW && y >= s_rowY && s_rowH > 0)
    {
        const int row = int((y - s_rowY) / s_rowH);
        if (row >= 0 && row < (int)s_rows.size())
        {
            s_cursor = row;
            // a tap on the value side cycles backwards for values, like left on a pad
            Choose(0);
            return true;
        }
    }
    return true;   // the title row: the menu's own, does nothing
}

bool T5_ModMenu_Covers(float x, float y)
{
    if (s_btnS > 0 && x >= s_btnX && x <= s_btnX + s_btnS && y >= s_btnY && y <= s_btnY + s_btnS)
        return true;
    // only the panel itself: the move stick and the buttons around it stay usable while it is open
    return s_open && x >= s_rowX && x <= s_rowX + s_rowW && y >= s_panelTop && y <= s_panelBottom;
}

void T5_ModMenu_Draw(int localClientNum, float W, float H, bool touchButton)
{
    (void)localClientNum;
    RegisterCommand();
    gentity_s *ent = HostPlayer();
    if (!ent)
        s_open = false;
    if (ent && s_infiniteAmmo && Sys_Milliseconds() - s_ammoAt > 300)
    {
        s_ammoAt = Sys_Milliseconds();
        RefillAmmo(ent);
    }
    static Font_s *font;
    if (!font)
        font = R_RegisterFont("fonts/normalFont", 0);
    Material *white = Material_RegisterHandle((char *)"white", 0);
#ifdef KISAK_SP
    if (ent && s_wallhack)
    {
        // A box around each AI enemy within 3000 units, drawn over everything: red behind a wall, yellow in sight.
        // Read from the server's entities: this game is the host (HostPlayer), so they are in this process.
        const cg_s *cgameGlob = CG_GetLocalClientGlobals(localClientNum);
        const float thick = 2.0f * (H / 720.0f);
        for (int i = 0; i < level.num_entities; ++i)
        {
            const gentity_s *e = &g_entities[i];
            if (!e->r.inuse || e->s.eType != ET_ACTOR || e->health <= 0 || (e->sentient && e->sentient->eTeam == TEAM_ALLIES))
                continue;
            float feet[3] = { e->r.currentOrigin[0], e->r.currentOrigin[1], e->r.currentOrigin[2] };
            float head[3] = { feet[0], feet[1], feet[2] + (e->r.maxs[2] > 8.0f ? e->r.maxs[2] : 64.0f) };
            const float dx = feet[0] - cgameGlob->refdef.vieworg[0], dy = feet[1] - cgameGlob->refdef.vieworg[1];
            if (dx * dx + dy * dy > 3000.0f * 3000.0f)
                continue;
            float proj[3];
            GetViewAxisProjections(cgameGlob->refdef.vieworg, cgameGlob->refdef.viewaxis, head, proj);
            if (proj[0] <= 1.0f)
                continue;   // behind the view
            float a[2], b[2];
            WorldPosToScreenPos(localClientNum, head, a);
            WorldPosToScreenPos(localClientNum, feet, b);
            const float h = b[1] - a[1];
            if (h < 4.0f)
                continue;
            const float w = h * 0.45f, x = a[0] - w * 0.5f, y = a[1];
            trace_t tr;
            const float eye[3] = { cgameGlob->refdef.vieworg[0], cgameGlob->refdef.vieworg[1], cgameGlob->refdef.vieworg[2] };
            const float mid[3] = { feet[0], feet[1], (feet[2] + head[2]) * 0.5f };
            G_LocationalTrace(&tr, eye, mid, ent->s.number, 0x801803, nullptr, nullptr);
            const bool seen = tr.fraction >= 0.99f || Trace_GetEntityHitId(&tr) == (unsigned)i;
            const float col[4] = { 1.0f, seen ? 0.85f : 0.15f, 0.1f, 0.9f };
            R_AddCmdDrawStretchPic(x, y, w, thick, 0, 0, 1, 1, col, white);
            R_AddCmdDrawStretchPic(x, y + h - thick, w, thick, 0, 0, 1, 1, col, white);
            R_AddCmdDrawStretchPic(x, y, thick, h, 0, 0, 1, 1, col, white);
            R_AddCmdDrawStretchPic(x + w - thick, y, thick, h, 0, 0, 1, 1, col, white);
        }
    }
#endif
    const float u = H / 720.0f;
    const float sc = 0.9f * u;
    const float textH = 24.0f * u;

    // the JOOL button of the touch controls: a round button like the other touch controls, with a red
    // ring and the J mark; it glows while the menu is open
    s_btnS = 0;
    if (touchButton && ent)
    {
        s_btnS = 64.0f * u;
        s_btnX = (W - s_btnS) * 0.5f;
        s_btnY = 10.0f * u;
        const float cx = s_btnX + s_btnS * 0.5f, cy = s_btnY + s_btnS * 0.5f, r = s_btnS * 0.5f;
        const float fill[4] = { 0.05f, 0.05f, 0.06f, s_open ? 0.92f : 0.62f };
        const float ring[4] = { 0.886f, 0.141f, 0.118f, s_open ? 1.0f : 0.85f };
        const float glow[4] = { 1.0f, 0.25f, 0.18f, 0.55f };
        const float mark[4] = { 1.0f, 1.0f, 1.0f, 0.95f };
        const float red[4] = { 0.95f, 0.30f, 0.25f, 1.0f };
        if (s_open)
            T5_TouchShape(2, cx, cy, r * 1.5f, glow);
        if (T5_TouchShape(0, cx, cy, r, fill))
        {
            T5_TouchShape(1, cx, cy, r, ring);
            T5_TouchShape(1, cx, cy, r * 0.97f, ring);   // a thicker ring
        }
        else
        {
            const float bg[4] = { 0.05f, 0.05f, 0.06f, s_open ? 0.85f : 0.5f };
            R_AddCmdDrawStretchPic(s_btnX, s_btnY, s_btnS, s_btnS, 0, 0, 1, 1, bg, white);
        }
        // JOOL across the middle, sized to fit inside the ring; red while the menu is open
        const int fh = R_TextHeight(font);
        float lsc = fh > 0 ? (r * 0.62f) / (float)fh : 0.7f * u;
        float lw = (float)R_TextWidth("JOOL", 0x7FFFFFFF, font) * lsc;
        if (lw > r * 1.42f)
        {
            lsc *= r * 1.42f / lw;
            lw = r * 1.42f;
        }
        const float lh = fh > 0 ? (float)fh * lsc : 20.0f * u;
        R_AddCmdDrawText((char *)"JOOL", 0x7FFFFFFF, font, cx - lw * 0.5f, cy + lh * 0.36f, lsc, lsc, 0.0f, s_open ? red : mark, 0);
    }

    if (s_noticeUntil && Sys_Milliseconds() < s_noticeUntil)
    {
        // a small toast under the button
        const float tw = (float)R_TextWidth(s_notice, 0x7FFFFFFF, font) * sc;
        const float bx = (W - tw) * 0.5f - 16.0f * u, by = 82.0f * u, bw = tw + 32.0f * u, bh = 36.0f * u;
        const float bg[4] = { 0.04f, 0.04f, 0.05f, 0.85f };
        const float edge[4] = { 0.886f, 0.141f, 0.118f, 0.9f };
        const float c[4] = { 1, 1, 1, 0.95f };
        if (!s_open)
        {
            R_AddCmdDrawStretchPic(bx, by, bw, bh, 0, 0, 1, 1, bg, white);
            R_AddCmdDrawStretchPic(bx, by + bh - 2.0f * u, bw, 2.0f * u, 0, 0, 1, 1, edge, white);
            R_AddCmdDrawText(s_notice, 0x7FFFFFFF, font, (W - tw) * 0.5f, by + bh * 0.5f + textH * 0.35f, sc, sc, 0.0f, c, 0);
        }
    }
    if (!s_open || !ent)
        return;

    Build(ent);
    static const char *const titles[] = { "", "PLAYER", "WEAPONS", "GIVE A WEAPON", "GAME", "VIEW AND POSITION", "ZOMBIES" };
    s_rowW = 600.0f * u;
    s_rowH = 46.0f * u;
    s_rowX = (W - s_rowW) * 0.5f;   // centred under the JOOL button
    const float headH = 54.0f * u, footH = 30.0f * u;
    const float top = 84.0f * u;
    s_rowY = top + headH;            // the rows start under the header (tap and cover use s_rowY - s_rowH)
    const float rowsH = s_rowH * (float)s_rows.size();
    s_panelTop = top;
    s_panelBottom = top + headH + rowsH + footH;
    const float shadow[4] = { 0.0f, 0.0f, 0.0f, 0.35f };
    const float panel[4] = { 0.035f, 0.035f, 0.045f, 0.93f };
    const float head[4] = { 0.30f, 0.045f, 0.04f, 0.96f };
    const float headLine[4] = { 0.886f, 0.141f, 0.118f, 1.0f };
    const float sep[4] = { 1.0f, 1.0f, 1.0f, 0.06f };
    const float frame[4] = { 1.0f, 1.0f, 1.0f, 0.10f };
    const float text[4] = { 0.93f, 0.92f, 0.90f, 1.0f };
    const float dim[4] = { 0.62f, 0.60f, 0.58f, 1.0f };
    const float accent[4] = { 0.95f, 0.30f, 0.25f, 1.0f };
    const float on[4] = { 0.30f, 0.82f, 0.42f, 1.0f };
    const float hi[4] = { 0.886f, 0.141f, 0.118f, 0.22f };
    const float white4[4] = { 1, 1, 1, 1 };
    // shadow, body, frame
    R_AddCmdDrawStretchPic(s_rowX + 6.0f * u, top + 6.0f * u, s_rowW, headH + rowsH + footH, 0, 0, 1, 1, shadow, white);
    R_AddCmdDrawStretchPic(s_rowX, top, s_rowW, headH + rowsH + footH, 0, 0, 1, 1, panel, white);
    R_AddCmdDrawStretchPic(s_rowX, top, s_rowW, 1.0f * u, 0, 0, 1, 1, frame, white);
    R_AddCmdDrawStretchPic(s_rowX, top + headH + rowsH + footH - 1.0f * u, s_rowW, 1.0f * u, 0, 0, 1, 1, frame, white);
    R_AddCmdDrawStretchPic(s_rowX, top, 1.0f * u, headH + rowsH + footH, 0, 0, 1, 1, frame, white);
    R_AddCmdDrawStretchPic(s_rowX + s_rowW - 1.0f * u, top, 1.0f * u, headH + rowsH + footH, 0, 0, 1, 1, frame, white);
    // header: JOOL MENU, then the page as a breadcrumb
    R_AddCmdDrawStretchPic(s_rowX, top, s_rowW, headH, 0, 0, 1, 1, head, white);
    R_AddCmdDrawStretchPic(s_rowX, top + headH - 3.0f * u, s_rowW, 3.0f * u, 0, 0, 1, 1, headLine, white);
    const float titleSc = 1.05f * u;
    const float titleY = top + headH * 0.5f + 11.0f * u;
    R_AddCmdDrawText((char *)"JOOL", 0x7FFFFFFF, font, s_rowX + 22.0f * u, titleY, titleSc, titleSc, 0.0f, accent, 0);
    const float jw = (float)R_TextWidth("JOOL ", 0x7FFFFFFF, font) * titleSc;
    R_AddCmdDrawText((char *)"MENU", 0x7FFFFFFF, font, s_rowX + 22.0f * u + jw, titleY, titleSc, titleSc, 0.0f, white4, 0);
    if (s_page != MAIN)
    {
        const float pw = (float)R_TextWidth(titles[s_page], 0x7FFFFFFF, font) * sc;
        R_AddCmdDrawText((char *)titles[s_page], 0x7FFFFFFF, font, s_rowX + s_rowW - 22.0f * u - pw, titleY - 2.0f * u, sc, sc, 0.0f,
                         dim, 0);
    }
    // rows
    for (size_t i = 0; i < s_rows.size(); ++i)
    {
        const float y = s_rowY + s_rowH * (float)i;
        const bool sel = (int)i == s_cursor;
        if (sel)
        {
            R_AddCmdDrawStretchPic(s_rowX + 1.0f * u, y, s_rowW - 2.0f * u, s_rowH, 0, 0, 1, 1, hi, white);
            R_AddCmdDrawStretchPic(s_rowX + 1.0f * u, y, 4.0f * u, s_rowH, 0, 0, 1, 1, headLine, white);
        }
        if (i + 1 < s_rows.size())
            R_AddCmdDrawStretchPic(s_rowX + 18.0f * u, y + s_rowH - 1.0f * u, s_rowW - 36.0f * u, 1.0f * u, 0, 0, 1, 1, sep, white);
        const bool isBack = s_rows[i].id == BACK || s_rows[i].id == CLOSE;
        R_AddCmdDrawText((char *)s_rows[i].label.c_str(), 0x7FFFFFFF, font, s_rowX + 24.0f * u, y + s_rowH * 0.5f + textH * 0.35f,
                         sc, sc, 0.0f, isBack ? dim : text, 0);
        const std::string &v = s_rows[i].value;
        if (v.empty())
            continue;
        const float vy = y + s_rowH * 0.5f + textH * 0.35f;
        const float right = s_rowX + s_rowW - 22.0f * u;
        if (v == "ON" || v == "OFF")
        {
            // a small switch: a pill with the state in it
            const bool isOn = v == "ON";
            const float pw = 64.0f * u, ph = 26.0f * u, px = right - pw, py = y + (s_rowH - ph) * 0.5f;
            const float pill[4] = { isOn ? 0.12f : 0.16f, isOn ? 0.42f : 0.16f, isOn ? 0.2f : 0.18f, 0.95f };
            R_AddCmdDrawStretchPic(px, py, pw, ph, 0, 0, 1, 1, pill, white);
            const float tsc = 0.7f * u;
            const float tw = (float)R_TextWidth(v.c_str(), 0x7FFFFFFF, font) * tsc;
            R_AddCmdDrawText((char *)v.c_str(), 0x7FFFFFFF, font, px + (pw - tw) * 0.5f, py + ph * 0.5f + 7.0f * u, tsc, tsc, 0.0f,
                             isOn ? on : dim, 0);
        }
        else
        {
            const bool arrow = v == ">" || v == "<";
            const float tw = (float)R_TextWidth(v.c_str(), 0x7FFFFFFF, font) * sc;
            R_AddCmdDrawText((char *)v.c_str(), 0x7FFFFFFF, font, right - tw, vy, sc, sc, 0.0f, arrow || sel ? accent : dim, 0);
        }
    }
    // footer: how to use it
    {
        const char *hint = touchButton ? "Tap a row to choose  -  tap JOOL to close"
                                       : "A choose   B back   Left / Right change   hold L3 + R3 close";
        const float hsc = 0.6f * u;
        const float hw = (float)R_TextWidth(hint, 0x7FFFFFFF, font) * hsc;
        R_AddCmdDrawText((char *)hint, 0x7FFFFFFF, font, s_rowX + (s_rowW - hw) * 0.5f, s_rowY + rowsH + footH * 0.5f + 6.0f * u,
                         hsc, hsc, 0.0f, dim, 0);
    }
}

#ifdef KISAK_SP
// Called by GScr_LoadScripts while the level's scripts are still loaded (the function positions are
// freed when loading ends). Zombies maps only; a custom map without these scripts leaves them at 0.
void T5_ModMenu_ScriptsLoaded()
{
    s_givePerkFunc = s_powerupDropFunc = s_respawnFunc = 0;
    {
        std::lock_guard<std::mutex> lock(s_jobsLock);
        s_jobsIn.clear();
    }
    if (!Com_IsZombieMap(Dvar_GetString("mapname")))
        return;
    s_givePerkFunc = Scr_GetFunctionHandle(SCRIPTINSTANCE_SERVER, "maps/_zombiemode_perks", "give_perk");
    s_powerupDropFunc = Scr_GetFunctionHandle(SCRIPTINSTANCE_SERVER, "maps/_zombiemode_powerups", "specific_powerup_drop");
    // brings back a player who waits as a spectator (the bots join during a round)
    s_respawnFunc = Scr_GetFunctionHandle(SCRIPTINSTANCE_SERVER, "maps/_zombiemode", "spectator_respawn");
    Com_Printf(0, "T5Jool Jool Menu: zombies scripts give_perk %s, specific_powerup_drop %s, spectator_respawn %s\n",
        s_givePerkFunc ? "found" : "missing", s_powerupDropFunc ? "found" : "missing", s_respawnFunc ? "found" : "missing");
}

// Server frame (G_RunFrame): run what the menu asked for.
void T5_ModMenu_ServerFrame()
{
#ifdef KISAK_SP
    if (s_aimLock)
        if (gentity_s *self = HostPlayer())
            T5_AimLock_Frame((int)(self - g_entities));
#endif
    if (Com_IsZombieMap(Dvar_GetString("mapname")))
        T5_ZmBot_ServerFrame(s_respawnFunc);
    {
        std::lock_guard<std::mutex> lock(s_jobsLock);
        if (s_jobsIn.empty())
            return;
        s_jobs.swap(s_jobsIn);
        s_jobsIn.clear();
    }
    gentity_s *ent = HostPlayer();
    for (const Job &job : s_jobs)
    {
        if (!ent)
            break;
        switch (job.kind)
        {
        case JOB_PERK:
            if (!s_givePerkFunc) { Notice("Perks: this map has no perk script"); break; }
            Scr_AddString(kPerks[job.arg].name, SCRIPTINSTANCE_SERVER);
            Scr_FreeThread(Scr_ExecEntThread(ent, s_givePerkFunc, 1), SCRIPTINSTANCE_SERVER);
            Notice(std::string("Perk: ") + kPerks[job.arg].label);
            break;
        case JOB_POWERUP:
        {
            if (!s_powerupDropFunc) { Notice("Power-ups: this map has no power-up script"); break; }
            // a little in front of the player, on the ground
            const float yaw = ent->client->ps.viewangles[1] * 0.017453292f;
            float spot[3] = { ent->client->ps.origin[0] + cosf(yaw) * 96.0f, ent->client->ps.origin[1] + sinf(yaw) * 96.0f,
                              ent->client->ps.origin[2] + 16.0f };
            Scr_AddVector(spot, SCRIPTINSTANCE_SERVER);
            Scr_AddString(kPowerups[job.arg].name, SCRIPTINSTANCE_SERVER);
            Scr_FreeThread(Scr_ExecThread(SCRIPTINSTANCE_SERVER, s_powerupDropFunc, 2), SCRIPTINSTANCE_SERVER);
            Notice(std::string("Power-up: ") + kPowerups[job.arg].label);
            break;
        }
        case JOB_BOT_ADD:
            break;
        case JOB_BOT_KICK:
            // the bots join while the restarted map waits for its players
            Cbuf_AddText(0, "fast_restart\n");
            break;
        case JOB_ROUND:
        {
            // The round loop raises round_number when a round ends (no zombies alive, none left to spawn):
            // set it one below the target, stop the spawning and clear the zombies, and the map starts the
            // target round itself, with its health and the round number on the HUD.
            if (!SetLevelInt("round_number", job.arg - 1)) { Notice("Rounds: this map has no round counter"); break; }
            SetLevelInt("zombie_total", 0);
            for (int i = 0; i < level.num_entities; ++i)
            {
                gentity_s *e = &g_entities[i];
                if (e->r.inuse && e->s.eType == ET_ACTOR && e->health > 0)
                    G_Damage(e, ent, ent, nullptr, nullptr, e->health + 100000, 0, MOD_UNKNOWN, 0, HITLOC_NONE, 0, 0, 0);
            }
            Notice("Round " + std::to_string(job.arg) + " starts when the current one ends");
            break;
        }
        }
    }
    s_jobs.clear();
}
#endif
