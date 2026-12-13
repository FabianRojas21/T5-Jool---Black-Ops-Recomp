# Scripts (GSC) guide

T5Jool loads loose `.gsc` scripts with every level, in the same way as Plutonium T5. Most Plutonium scripts work without changes: drop the file in the right folder and start a game.

## Where to put scripts

Create a `scripts` folder in the **game folder** (the one that holds `main/`, `zone/` and `mods/`). The game does not create it for you. Then use these subfolders:

| Folder | Loaded in |
|---|---|
| `scripts/sp/` | Campaign and Zombies |
| `scripts/sp/zom/` | Zombies only |
| `scripts/zm/` | Zombies only (same as `scripts/sp/zom/`) |
| `scripts/mp/` | Multiplayer |
| `<any of the above>/<mapname>/` | That map only, for example `scripts/sp/zom/zombie_theater/` |

Scripts can also go in `storage/t5/scripts/...` inside the game folder, the layout Plutonium uses. If both places hold a file with the same name, the one in `scripts/` wins.

Example on Android:

```
<game folder>/
├── main/
├── zone/
├── mods/
└── scripts/
    └── sp/
        └── zom/
            ├── my_hud.gsc
            └── zombie_theater/
                └── theater_only.gsc
```

Notes:
- File names are case-insensitive. Only files ending in `.gsc` are loaded.
- Scripts in the same folder load in alphabetical order. Folders load in the order of the table: all modes first, then the mode, then the map.
- To start without any script, add `T5_NO_SCRIPTS=1` in **Settings > Advanced > Environment variables**.

## When your code runs

A script can have two entry points. Neither is required.

| Function | When it runs |
|---|---|
| `main()` | When the level loads, **before** the gametype and the level's own scripts. Use it for `replaceFunc` and for settings the level reads while it starts |
| `init()` | **After** the level's `main()` has started. `level` is set up, flags exist and the gametype's callbacks are in place. Use it to start your threads |

Both run on every level, the main menu (`frontend`) included. Check `level.script` (or `getDvar( "mapname" )`) if a script should stay out of a level:

```c
init()
{
	if ( level.script == "frontend" )
		return;
	level thread on_player_connect();
}
```

## Plutonium functions

These functions come from Plutonium and are provided by T5Jool:

| Function | What it does |
|---|---|
| `getFunction( file, name )` | Returns a pointer to the function `name` of the script `file`, or `undefined` if the level does not have it. Example: `getFunction( "maps/_zombiemode_perks", "give_perk" )` |
| `replaceFunc( old, new [, priority] )` | From now on, every call of `old` runs `new` instead, wherever it comes from. `priority` is accepted and ignored |
| `disableDetourOnce( func )` | The next call of `func` runs the original function, not its replacement. Use it inside a replacement to call the original |
| `isDedicated()` | `true` on a dedicated server |
| `getDetour( func )`, `removeDetour( func )` | The replacement `replaceFunc` put in place of `func`, or `undefined`; stop replacing it |
| `getFunctionName( func )` | `"file::name"` of a function pointer |

The rest of Plutonium T5's functions work as on Plutonium (see its [script reference](https://plutonium.pw/docs/game-features/scripting/)):

| Group | Functions and methods |
|---|---|
| Bots | `addTestClient()`, `isBot()`, `botMovement()`, `botAngles()`, `botAction()`, `botStop()`, `botMeleeParams()`, `botRemoteAngles()`, and `botMovementOverride()`, `botButtonOverride()`, `botAimOverride()`, `botWeaponOverride()`, `botMeleeParamsOverride()`, `botRemoteAnglesOverride()`, `botMantleOverride()`, `botClearOverride()` |
| Pathfinding | `generatePath()`, `setIgnoredLinks()`, `getNodeByNumber()`, and on path nodes `getNodeNumber()`, `getLinkedNodes()` |
| Builtins | `replaceBuiltinFunction()`, `replaceBuiltinMethod()`, `invokeBuiltin()`, `builtinFunctionExists()`, `builtinMethodExists()` |
| Values and fields | `typeOf()`, `getStructKeys()`, `structGet()`, `structRemove()`, and on entities `getField()`, `setField()`, `getFieldKeys()` |
| Dvars | `enableDvarChangedNotify()`, `disableDvarChangedNotify()`, `disableAllDvarChangedNotify()` (level `dvar_changed` event; also as player methods), `getClientDvar()` (player `get_client_dvar_response` event) |
| Players | `notifyOnPlayerCommand()`, the level `say` event, `getShortVersion()`, `getReportedMaxFps()` |
| Files | `fs_fopen()`, `fs_fclose()`, `fs_fcloseall()`, `fs_read()`, `fs_readline()`, `fs_write()`, `fs_writeline()`, `fs_seek()`, `fs_getseek()`, `fs_length()`, `fs_testfile()`, `fs_remove()`, `fs_listfiles()`: files under `scriptdata/` in `T5Jool/home/raw/` (or the active mod's folder); `scr_allowFileIo 0` turns them off |
| Random | `registerRandomSystem()`, `randomIntSystem()`, `randomIntRangeSystem()`, `randomFloatSystem()`, `randomFloatRangeSystem()`, `randomSystemCurrent()`, `randomSystemInitial()`, `randomSystemExists()`, `randomSystems()` |
| Other | `getCallStack()`, `getIdentifier()`, `cmdExec()`, `say()`; `cylinder()`, `playRumbleOnPosition()`, `playRumbleLoopOnPosition()`, `stopAllRumbles()` do nothing |

In the campaign and Zombies a bot stands still until a script drives it with `botMovement()` & co, as on Plutonium. Bot names (and clan tags) come from `bots.txt` in the game folder (or `storage/t5/`), one `Name,Clan` per line, as on Plutonium. Scripts in `scripts/` itself load in every mode, as on Plutonium.

Everything else is the standard Black Ops scripting language. The game's own functions (`iPrintLnBold`, `setDvar`, `getPlayers`, `waittill` and so on) work as on PC.

### Rules for getFunction

- **Write both names as text**: `getFunction( "maps/_utility", "is_coop" )`. T5Jool finds the functions while the level loads by reading these calls in your script. A name built at run time (`getFunction( file, name )` with variables) is not found: you get `undefined` and a warning in the log.
- `/` and `\` both work in the file name, and so do upper case letters. Do not write the `.gsc` extension.
- The script must be one that the level loads. For example, `maps/zombie_coast_eggs` exists only on Call of the Dead: on other maps `getFunction` returns `undefined`. Always check with `isDefined()`.

### Replacing a game function

`replaceFunc` goes in `main()`, so that it is in place before the level calls the function for the first time.

```c
#include maps\_utility;
#include common_scripts\utility;

main()
{
	func = getFunction( "maps/_zombiemode", "round_start" );
	if ( isDefined( func ) )
		replaceFunc( func, ::round_start_hook );
}

round_start_hook()
{
	iPrintLnBold( "The game starts" );

	// call the original: without disableDetourOnce this would call round_start_hook again, forever
	func = getFunction( "maps/_zombiemode", "round_start" );
	disableDetourOnce( func );
	level [[ func ]]();
}
```

The replacement gets the same arguments and the same `self` as the original, so give it the same parameters. What it returns is what the caller receives.

## Examples

### Message to every player who joins

```c
init()
{
	level thread on_player_connect();
}

on_player_connect()
{
	for ( ;; )
	{
		level waittill( "connected", player );
		player thread welcome();
	}
}

welcome()
{
	self endon( "disconnect" );
	self waittill( "spawned_player" );
	wait 2;
	self iPrintLnBold( "Welcome, " + self.playername );
}
```

### Zombies counter on screen

```c
#include maps\_utility;
#include maps\_zombiemode_utility;

init()
{
	if ( !isDefined( level.is_zombie_level ) || !level.is_zombie_level )
		return;
	level thread zombie_counter();
}

zombie_counter()
{
	flag_wait( "all_players_spawned" );

	hud = newHudElem();
	hud.alignX = "left";
	hud.alignY = "top";
	hud.horzAlign = "user_left";
	hud.vertAlign = "user_top";
	hud.x = 8;
	hud.y = 40;
	hud.fontScale = 1.4;
	hud.hideWhenInMenu = true;

	for ( ;; )
	{
		hud setText( "Zombies: " + ( level.zombie_total + get_enemy_count() ) );
		wait 0.5;
	}
}
```

### Setting a dvar at the start of a game

```c
main()
{
	setDvar( "cg_drawFPS", 1 );
}
```

## Multiplayer

Scripts in `scripts/mp/` load in Multiplayer games with the same rules and the same functions. Multiplayer scripts include the Multiplayer utilities (`#include maps\mp\_utility;`), not `maps\_utility`. Scripts run on the host (or on the dedicated server) for everyone; players who join do not need them. Multiplayer support has not been tested in a game yet: report what works and what does not.

## Checking that a script loaded

The game log (**Report a problem** in **Settings > Help and about**, or **REPORT BUG** on the home screen) shows one line per script and one line for `getFunction`:

```
[t5] script /storage/.../scripts/sp/zom/my_hud.gsc (main, init)
[t5] getFunction: 3 of 3 functions found in this level
```

- No `[t5] script` line: the file is in the wrong folder, or its name does not end in `.gsc`.
- `(main, init)` lists the entry points that were found. An empty list means the script has neither.
- `getFunction: 2 of 3`: one of the functions does not exist in this level. That is normal for map-specific functions.
- A mistake in a script stops the level from loading, with the file and line of the error in the log. Remove or fix the script and start again.
- `[t5] script ... left out: it calls generatepath, botmovement...`: the script uses functions this game does not have (Plutonium's own, such as its bot functions, or functions from a file it forgot to `#include`). The level starts without that script.

## What does not work

- **Compiled scripts** (`.gscbin`, or files compiled with gsc-tool): only source `.gsc` files are loaded.
- Functions that use Plutonium's online services (accounts, cloud stats) and Plutonium-only functions not in the list above, such as the **bot functions** (`generatePath`, `botMovement`, `botAction`...): Plutonium bot scripts do not work. A script that calls them is left out (see above); send the script and your logs if you need a function added.
- **Saves**: a save made with some scripts installed is meant to be loaded with the same scripts.
- **Client scripts** (`.csc`) are not loaded from `scripts/`.

## Reporting a problem

Open an issue on GitHub with the script attached, the map you played and the logs (**REPORT BUG** on the launcher's home screen).
