#pragma once
// T5Jool: Plutonium T5 script compatibility (src/t5/t5_pluto.cpp).
//
// Loose .gsc files under scripts/ (in the game folder or in storage/t5/, the Plutonium layout) are loaded
// with every level: main() before the gametype and level scripts, init() after the level's main.
// Plutonium's own functions are provided: getFunction, replaceFunc, disableDetourOnce, isDedicated.

// GScr_LoadScripts, before Scr_PostCompileScripts: compiles the loose scripts of this level.
void T5_Pluto_LoadScripts(int inst);
// GScr_LoadScripts, while script positions still exist: resolves getFunction("file", "name") targets.
void T5_Pluto_ScriptsLoaded(int inst);
// G_InitGame: every main() before the gametype, every init() after the level's main.
void T5_Pluto_RunMain();
void T5_Pluto_RunInit();

// Scr_ReadFile: the disk path of a loose script ("scripts/zm/x.gsc"), or 0 when it is not one.
const char *T5_Pluto_ScriptPath(const char *extFilename);
// Scr_GetFunction: Plutonium's builtins, or 0.
void (*T5_Pluto_GetFunction(const char *name))();

// t5_pluto_api.cpp: the rest of Plutonium's builtins (bots, pathfinding...), or 0.
void (*T5_Pluto_ApiFunction(const char *name))();
struct scr_entref_t;
void (*T5_Pluto_ApiMethod(const char *name))(scr_entref_t);
// SV_AddTestClient: a name (and clan tag) from bots.txt, false if there is none.
bool T5_Pluto_BotName(char *name, int nameSize, char *clan, int clanSize, const char *const *inUse, int inUseCount);
// SV_AddTestClient: a new bot starts under the bot AI, with no script control.
void T5_Pluto_BotConnect(int clientNum);
bool T5_Pluto_DebugSample(int kind);   // 0 sighttracepassed, 1 getaispeciesarray, 2 botangles
void T5_Pluto_BotServerCommand(int clientNum, const char *text);
void T5_Pluto_BotSelectWeapon(int clientNum, int weapon);
void T5_Pluto_BotFired(int entNum);
// SV_UpdateBots: the usercmd a bot plays this frame, as its script controls set it.
struct usercmd_s;
void T5_Pluto_BotCmd(int clientNum, usercmd_s *cmd);
// T5Jool's own Zombies bot (Jool Menu): added, removed, counted; the server frame spawns the ones waiting
int T5_ZmBot_Add();
bool T5_ZmBot_Kick();
int T5_ZmBot_Count();
int T5_ZmBot_Wanted();
bool T5_ZmBot_BrainOn();
void T5_ZmBot_LevelInit();
int T5_ZmBot_Expected();
void T5_ZmBot_ServerFrame(int respawnFunc);

// T5_Pluto_LoadScripts: what the previous scripts set up (replacements, watches, files...) goes.
void T5_Pluto_ApiReset();
// ClientCommand: a player's console command, for notifyOnPlayerCommand and the level "say" event.
void T5_Pluto_ClientCommand(int clientNum);
// SV_ClientThink: a player's buttons and movement, for notifyOnPlayerCommand.
void T5_Pluto_PlayerCmd(int clientNum, const usercmd_s *cmd);
// G_RunFrame: the notifies gathered since the last frame (dvar_changed, get_client_dvar_response, commands).
void T5_Pluto_Frame();

// Script errors, getCallStack: "file::function" holding a code position, or 0.
const char *T5_Pluto_FunctionAt(const char *pos);
// A canonical string (script object field and file names) as text, or 0.
const char *T5_Pluto_CanonicalName(unsigned int canonical);
// A script field name's canonical number (from the names kept when the server scripts finished loading)
unsigned int T5_Pluto_Canonical(const char *name);
// Jool Menu aim lock: turns the player's view onto the AI enemy nearest the crosshair while aiming (SP)
void T5_AimLock_Frame(int clientNum);
// Keeps the server scripts' canonical field names before the engine frees their strings
void T5_Pluto_SnapshotCanonicals(int inst);

// The VM, on a builtin call while a script replaced some (replaceBuiltinFunction / Method): the replacement,
// or the builtin itself.
extern int g_t5PlutoBuiltinReplaced;
void T5_Pluto_CallBuiltin(const void *fn);
void T5_Pluto_CallBuiltinMethod(const void *fn, scr_entref_t entref);

// The VM, on every script call: the function replaceFunc put in place of pos, or pos itself.
extern int g_t5PlutoDetours;
const char *T5_Pluto_Detour(const char *pos);
