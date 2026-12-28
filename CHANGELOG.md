# Changelog

## v0.25-alpha
*December 2026*

> **Online fixes**: Join now takes you to the game you picked, the scoreboard shows if you're on a **Direct** or **Relay** connection, and there's a **Direct connections only** option. The **keyboard opens** for the server name and password. **Converted mods' custom maps** can be hosted. In the Jool Menu, **aim lock** and **see enemies through walls** for Campaign and Zombies (AI only). Plus more crash fixes.

### Jool Menu
- **Aim lock** (Player page, Campaign and Zombies only): while you aim down the sights, the view turns onto the enemy nearest the crosshair. It only targets AI, never other players.
- **See enemies through walls** (same page, Campaign and Zombies only): a box around each AI enemy, red behind a wall and yellow in sight.

### Online
- **Hosting a custom map from a converted mod** (`.kbz` files, like Minecraft Tower): its maps now show up under Custom map.
- **Join goes to the game you selected.** The server list could reorder itself while it was open (new games, LAN answers), and Join then took you to whatever game sat in that spot. If the game you picked has closed, you now get a message instead.
- **The scoreboard shows how you're connected**: Direct, Relay, LAN or Host, in the corner where the server's address used to be.
- **Settings > Online > Direct connections only**: join only when your phone can connect straight to the host, never through the relay (which adds ping).

### Fixes
- **Another feet-placement (IK) crash fixed**, seen on a mod map.
- **Fewer crashes after broken physics or glass**: two checks failing at the same moment on different threads no longer stop the game (seen in Campaign after a window shattered).
- **Android: menu text fields open a box with your keyboard**, such as the online server name and password.
- **Android: no extra crash when the game closes on an error.** Error exits now leave the same way as a normal quit, so Android's text layout no longer aborts on a destroyed mutex.

## v0.24-alpha
*December 2026*

> **T5Jool's own Zombies bots** (experimental): add up to three from the Jool Menu, no script needed. **Performance back to 0.21** on Low settings and weak phones; **Android 17** support; no more **opening scene at every death** in the Campaign; **co-op points** kept after bleeding out; **grenades** up to 4 again; **mouse sensitivity** and **hold to aim** for keyboard and mouse; and a long list of crash fixes from your logs.

### Zombies
- **LAN on a custom map: joining works when the mod folder names differ only in upper/lower case**, and the log says which mod each side runs when they don't match.
- **Online: joining a game on a map you don't have no longer crashes** (a DLC or mod map the host has): you get a message instead.
- **Grenades add up again**: each new round tops your grenades up to 4, as in the original game, instead of always leaving 2.
- **Jool Menu: the round changer works again** (it said "this map has no round counter").
- **Jool Menu: refilling ammo no longer crashes** when a weapon has no free ammo slot.
- **Co-op: bleeding out no longer resets your points to 500.** A player who dies keeps their points on respawn, with the original game's small penalty and 1500-point minimum.
- **T5Jool's own Zombies bots (experimental).** Still being tested: they may get stuck, miss or not buy everything. Jool Menu > Zombies > **Bots (experimental)** sets how many bots play with you (up to three, saved); **Restart the map with them** starts the map again with them. No script mod is needed: T5Jool adds them when the map starts and plays them itself. They follow you along the map's paths and get themselves unstuck, shoot the nearest zombie they can see (turning to aim like a player, not instantly), reload, knife zombies that reach them, switch to a weapon that has ammo, and revive players who are down: they go to you at once, guard you while zombies are on them, and revive anyway once you have been down 15 seconds. In round 1 they only knife, as players do to save points and ammo. Bots added by a bots script are played the same way. With their own points they buy wall weapons (while they only have pistols or one gun, or when their guns are nearly empty) and ammo for the wall guns they have, perks (Juggernog first) and from the Mystery Box (with points to spare), near you and when no zombie is close. They don't open doors: that stays your call.

### Controls
- **Mouse sensitivity is back** in Settings > Controls > Keyboard and mouse.
- **Hold to aim with the right mouse button** (same section): on, aiming lasts while the button is held; off, a click toggles it as before.
- **Touch: sprint with the stick can be turned off** (Settings > Touch > Sprint with the stick), for players who use the sprint or L3 button.

### Split-screen
- **Vulkan: no more white area in split-screen** on Mali phones. The part of the screen around the two views is now cleared to black every frame.
- **Split-screen diagnostics in the log** (`[t5-split]` and `[t5-vk] split:` lines), to track down the remaining split-screen problems.

### Fixes
- **Mods and custom maps: the map name is no longer cut.** The launcher passes every setting on the game's command line, which the game cut at 1024 characters; with a mod and a longer player name the map name at the end lost its last letters (`zombie_cheese` became `zombie_chee`) and the map was not found. The limit is now 16 KB.
- **Mods: a client script error no longer crashes the game.** Reporting the error looked up the script's source lines, which a mod's client scripts don't have; now the game shows the error and goes back to the menu.
- **Bots press the right buttons.** The game counts its button bits from the top of each word; T5Jool's bot code counted them from the bottom, so a bot "firing" pressed some other button. This is why bots driven by a bots script never fired, knifed or reloaded either.
- **Multiplayer: no crash loading weapons with attachments.** The merge of a weapon's base and attachment files read its three sources from the wrong place in memory (crash in `Info_ValueForKey`, seen with a Plutonium game folder).
- **Campaign and Zombies: a crash in the feet placement (IK) is avoided** when the collision data isn't there.
- **Android 17: the app now targets it (API 37).** The Back gesture keeps working in the game (it opens the menu, as before) and in the launcher; the camo editor stays clear of the status bar. On Android 17 the app asks once for **Nearby devices / local network** access: it is only needed for LAN games on the same Wi-Fi, internet games work without it.
- **Campaign: no more opening scene at every death.** Since 0.22 a death started the level again and then loaded the checkpoint, so levels that open with a movie or a scene replayed it each time. The checkpoint is now loaded in place again, as in 0.21; only every third death in a row restarts the level (to keep long levels stable), and then the opening movie is skipped. `campaign_checkpoint_inplace` sets how many in-place loads come before a restart (0 = always restart).
- **Launcher: no more broken layout with a large font or display size.** With Samsung's Screen zoom or Android's Display size turned up, the version label stood one letter per line and the mode cards had no room. The launcher now keeps its font at 100% at most and its screen at least 360 dp high; the game itself is unchanged.

### Performance
- **Wide field of view: model detail back to 0.21 on Low.** Since 0.22 a wide FOV (up to 120) no longer lowered model detail as much, so phones drew many more polygons than in 0.21. The new `r_lodFovCap` setting controls it: the Low and Potato qualities, and Model detail Low or Lowest, now use the game's own behaviour (0.21 speed); the other qualities keep the sharper models. `+set r_lodFovCap 0` in Extra command line forces the 0.21 behaviour.
- **Vulkan native: the command thread only on CPUs with six cores or more.** On four-core phones the extra thread of 0.23 competed with the engine's own threads. `T5_VK_CSTHREAD=1` turns it on anyway, `T5_VK_CSTHREAD=0` turns it off everywhere.
- **Vulkan native and OpenGL ES: lighter blur and bloom shaders.** Their loops read constants through a chain of comparisons on every tap of every pixel since 0.22; now only where the shader's own constants can be reached.
- **OpenGL ES: sun shadows as cheap as in 0.21.** Since 0.22 each of the sun shadow's four taps was filtered with four fetches, sixteen a pixel; now one compared fetch each. `T5_GL_SHADOW=pcf` keeps the smoother edges.
- **Vulkan native: the pipeline cache is saved at most once a minute.** It is tens of MB, and since 0.22 it was written every ten seconds while a new map built its pipelines.
- **Redemption: no stutter in the Huey.** A debug line was written to the log every frame there; the debug lines on the look sensitivity, the field of view and the turn rate are now limited.

### Known issues
- The **Zombies bots** are experimental: they may get stuck, miss shots or not buy everything. Logs from games with them help a lot.
- **Changing map after a mod map** can still freeze or crash on some phones: restart the app between maps.
- **Custom GPU drivers** (Turnip on Adreno 8xx, PanVK and others on Mali) can cause graphics glitches: try the system driver first.
- **Split-screen** is experimental: Zombies only, heavy on weak devices.
- The **flashlight casts no shadows**.

## v0.23-alpha
*December 2026*

> **Plutonium scripts for real**: Plutonium T5's script functions, so mods like Zombies bot scripts load and run; a much faster **native Vulkan renderer** (split-screen from about 60 to 100-120 fps, Vulkan commands on a thread of their own); **OpenGL ES** without the stutter at the start of a round; **split-screen** with a field of view for each player; no more **black screen** coming back from the recent apps; and the **Redemption** landing fixed.

### Scripts
- **Plutonium T5's script functions**: bots (`addTestClient`, `botMovement`, `botAngles`, `botAction` and the overrides), pathfinding (`generatePath`, path node numbers and links), files under `scriptdata/`, `replaceBuiltinFunction` and `invokeBuiltin`, dvar change events, `notifyOnPlayerCommand`, struct and field access, random systems and the rest, so Plutonium scripts such as Zombies bot scripts load and run
- Zombies bots: names from `bots.txt`, they buy, hold and switch to their weapons, and `self.name` gives a player's name as on Plutonium
- A script that calls functions this game does not have is left out with a line in the log, instead of stopping the level

### Performance
- **Native Vulkan in split-screen**: from about 60 to 100-120 fps. Occlusion queries no longer wait for the GPU, texture sets and pipelines are reused within a frame, and Vulkan commands are recorded on a thread of their own as DXVK does (`T5_VK_CSTHREAD=0` turns it off)
- **Native Vulkan back to 0.21 speed** solo: the 0.22 occlusion queries made the CPU wait for the GPU every frame
- **OpenGL ES**: new shaders met in game are compiled on a thread of their own instead of stalling the frame 20-40 ms each (the stutter at the start of a round); their draws wait a moment, as on Vulkan (`T5_GL_ASYNC=0` turns it off)

### Fixes
- **Android 16 and 17 phones with 16 KB memory pages**: every native library is linked for 16 KB pages, so the game loads on them
- **Black screen after the recent apps (native Vulkan)**: coming back to the game makes the window surface again
- **Black screen after Home**: pressing Play while the previous game was still running in the background closes it first
- **Split-screen**: the lower player's view no longer zooms when the upper player aims
- **Redemption**: the Huey lands when it flies over the landing marker (passing a little high did nothing)
- **Blinking lights with Effects reduced** (Low and Medium presets): perk machine lights and other steady glows no longer blink
- **Jool Menu > Zombies > Go to round** works again, and the best Zombies round is recorded in the stats
- Model detail at a wide FOV is a middle ground between 0.21 and 0.22

### For testers
- Script `iprintln` messages go to the log; `+set t5_scriptDump <name>` copies matching level scripts into it
- The log reports where the frame time goes (native Vulkan and OpenGL ES), vehicle controls, the look speed cap and FOV changes

### Known issues
- Bots in Zombies bot scripts still do not fire
- The **flashlight casts no shadows**
- **Split-screen** is experimental: Zombies only, heavy on weak devices
- **Weak GPUs** (Adreno 610, Mali-G52, PowerVR): heavy maps stay slow; DXVK and Vulkan native need a Vulkan 1.3 driver, otherwise use OpenGL ES

## v0.22-alpha
*December 2026*

> **Plutonium-style scripts** for Campaign, Zombies and Multiplayer; sturdier **mods and custom maps** from OpenBLOPS-NX; **campaign checkpoints** reloaded as on PC after a death (no more Hue City crash); and a round of graphics fixes: **soft shadows**, the **sun flare**, **rain** without streaks, the **Project Nova flashlight**, model detail at a wide FOV, and no more lag spikes on Vulkan native.

### Scripts
- **Plutonium-style scripts**: loose `.gsc` files in `scripts/sp/`, `scripts/sp/zom/` (or `scripts/zm/`) and `scripts/mp/` load with every level, with `main()` and `init()` run as on Plutonium T5
- Plutonium's `getFunction`, `replaceFunc`, `disableDetourOnce` and `isDedicated`

### Mods and custom maps (from OpenBLOPS-NX)
- A script error while a map loads no longer ends the map: the error is logged and only that script stops
- More than 8 reflection probes, brush and collision models the map lacks, notetracks out of order and missing textures give one warning instead of stopping the game
- Bigger asset pools (models, animations, images, effects, menus...) and 512 MB for fastfiles, for large mods
- A mod's .kbz is looked for in its own folder first, so a zone that shares its name with a stock one loads the mod's
- Clearer log when a script calls a function that does not exist

### Fixes
- **Campaign checkpoints**: after a death the level restarts and the checkpoint is loaded into it, as on PC, instead of being restored over the running level: dying several times at the same checkpoint no longer corrupts the game (crash in Hue City). `campaign_checkpoint_reload 0` restores in place as before
- **Lag spikes on Vulkan native**: the pipeline cache is saved on a background thread
- **Sun flare and light coronas on Vulkan native**: occlusion queries are counted on the GPU, so the sun glare and the glow around lamps appear and fade behind walls as on DXVK (they were always hidden)
- **Shader translation**: matrix, lighting and predicated instructions that were skipped are translated (Vulkan native and OpenGL ES)
- **Rain streaks (Vulkan native and OpenGL ES)**: rain and other particle clouds no longer stretch into lines across the screen (Cuba and other rainy maps, on every GPU)
- **Soft sun shadows (Vulkan native and OpenGL ES)**: shadow edges are smooth again instead of blocky stair steps, as on DXVK, on the world and on the arms and weapon in first person
- **Flashlight (campaign)**: the player's flashlight lights the way again (Project Nova below deck); it lit nothing on any renderer, and effect spot lights no longer point straight up
- **Model detail with a wide field of view**: at FOV above 65 models no longer drop detail a few steps away (at 120 the game cut it nearly three times closer)
- **Mali GPUs (Vulkan native)**: vertex shader outputs that were never written are now 0

### For testers
- **Jool Menu > View > Capture frame** (Vulkan native): saves the frame on screen 3 seconds later to the logs, as often as needed, instead of `T5_VK_CAPTURE` at a fixed time from start
- The log names the frames that took much longer than the others (`hitch`), with what the renderer did in them; `T5_VK_HITCH=0` turns it off
- Plutonium script loading, checkpoint reloads and button queries by scripts are logged

### Known issues
- The **flashlight casts no shadows** and can light a little through thin walls
- After a checkpoint reload an enemy mid-way through a scripted move may stand still until the script moves on
- **Split-screen** is experimental: Zombies only, heavy on weak devices
- **Weak GPUs** (Adreno 610, Mali-G52, PowerVR): heavy maps stay slow; DXVK and Vulkan native need a Vulkan 1.3 driver, otherwise use OpenGL ES

## v0.21-alpha
*December 2026*

> A new **native Vulkan renderer** (experimental) that holds 120 fps and, on Der Riese, uses the GPU less than DXVK; a smoother OpenGL ES renderer without the 60 FPS cap; lighter shadows, glow and blur in the right place again, fog on Vulkan; no more freeze when leaving a custom map; and reorganised launcher settings.

### New: native Vulkan renderer (experimental)
- Settings > Graphics > Renderer > **Vulkan native (test)**: the game draws through Vulkan directly, without DXVK in between. On recent Adreno GPUs it holds **120 fps** in Zombies, using the GPU less than DXVK on the same scene
- Shaders and pipelines are built on background threads, so the **start of a game no longer stutters** while they are made (on the first run of a map an object may appear a moment late instead of freezing the game)
- **Performance overlay** like DXVK's (Settings > Graphics > **Graphics overlay**): CPU, GPU, RAM and FPS in one line, the GPU and driver, and a frame-time graph
- It is new: if something looks wrong, compare with DXVK and send your logs

### OpenGL ES
- **Smoother**: the renderer runs on its own thread, on the fast cores
- **No more 60 FPS cap**: choosing OpenGL ES keeps your FPS limit (if it was lowered to 60 before, raise it once in Settings > Graphics)
- **Dark maps fixed**: hardware shadow maps are read as Direct3D 9 reads them
- Shaders are compiled on the driver's threads where the driver supports it, and kept on disk: a short lag at the start of a game only on the first run after an update

### Graphics (OpenGL ES and Vulkan native)
- **Lighter shadows**: shadow maps are drawn depth-only, with no colour image behind them, as DXVK draws them. On Der Riese Vulkan native went from 67-75% GPU load to under 50%
- **Bloom, glow and blur in the right place**: every full-screen pass moved the image by one pixel, so the glow drifted away from its lights (menu lamps, the red pistol in Zombies) and blur and depth of field came out smeared
- **Fog and light shafts** on Vulkan native (Der Riese): soft particles read the scene depth correctly
- Lighter shaders: the strict Direct3D 9 math emulation is off, as in the DXVK renderer
- **Shadows** setting (Auto / Off / Low / Full) in Settings > Graphics

### Fixes
- **Freeze when leaving a custom map** with mod weapons (DarkColorTower and others)
- **CUSTOM MAPS and LAN** did nothing in the main menu after the first game
- **Crash with the network logging pad combo**
- **Campaign**: automatic turrets with no turret type now aim at enemies
- **Jool Menu**: Pack-a-Punch never loads a weapon the map did not prepare (crash)
- The launcher's **update check** now recognises the GitHub release tags

### Launcher
- **Settings reorganised**: the renderer, the Vulkan driver and frame generation are now in **Graphics**; sight zoom, scope zoom and full speed strafing in **Controls** (Movement and aiming); **Game** keeps the game files, your name, the field of view and the mods

### For testers
- `T5_VK_CAPTURE=<seconds>` in Environment variables saves one frame's passes and draw list in the logs (under DXVK too), to compare renderers when something looks different
- The log has a **GPU busy** line every 10 seconds (Adreno), the same measure under every renderer

### Known issues
- **First-person arms in shade** (OpenGL ES and Vulkan native): they turn dark or lit all at once, where DXVK shows the shadow edge crossing them
- **Campaign black screen after the intro** reported on an Adreno 642L with Turnip and frame generation (LSFG) on: if it happens, turn off frame generation and send your logs
- After a death the game sometimes **does not reload the checkpoint by itself**: open the pause menu and choose Restart from checkpoint
- **Split-screen** is experimental: Zombies only, heavy on weak devices
- **Weak GPUs** (Adreno 610, Mali-G52, PowerVR): heavy maps stay slow; DXVK and Vulkan native need a Vulkan 1.3 driver, otherwise use OpenGL ES

## v0.20-alpha
*December 2026*

> A Zombies page in the Jool Menu (perks, rounds, power-ups), split-screen on custom maps, mod weapons that no longer turn into an empty "default weapon", no more freeze after loading a checkpoint, and fixes for full speed movement, accidental Jool Menu opening, short player names, the WMD crash and the Home button.

### Jool Menu
- **New Zombies page** (Zombies maps only): **give any perk** or all of them, **go to a round** (the map starts it itself, with the right zombie health and round number), **drop a power-up** in front of you (Max Ammo, Insta-Kill, Double Points, Nuke, Carpenter, Fire Sale) and **Pack-a-Punch** the weapon in your hands
- **No more accidental opening**: sprinting and knifing sent the same buttons as the menu combo (L3 + R3). Now you **hold L3 + R3 for half a second** on a controller, and touch buttons never open it (touch has the JOOL button)
- The **JOOL button hides while you use a controller**, together with the touch controls, and comes back when you touch the screen

### Split-screen (experimental)
- **Split-screen on custom maps**: start the mod, then Zombies > LAN > **SPLIT-SCREEN ON A CUSTOM MAP** and pick one of its maps

### Mods
- **Mod weapons work** (Kowloon and others): with a mod running the game only read weapons as separate files, while many mods keep them inside their .ff files. Wall weapons, the last-stand pistol, upgraded weapons and turrets became an empty "default weapon"

### Fixes
- **Freeze after loading a checkpoint** (Payback, helicopter section): after a restore the whole scene is sent at once and it no longer fits the internal queue, so the game froze for seconds or minutes (the queue now holds 128 packets instead of 16)
- **Full speed strafing and backwards** now really works: map and Zombies scripts set the speed back to 70%
- **Crash in the WMD mission** (SR-71 part) with the ropes while the next section loads
- **Short player names** ("Guy") became "Unknown Soldier 0": 2 letters are now enough
- **Home and then the app icon** showed the launcher and reported a crash while the game was only paused: the game comes back
- **Vulkan 1.1 GPUs** (PowerVR BXM-8-256 and others): the launcher now offers OpenGL ES instead of a crash report (the Vulkan renderer needs a Vulkan 1.3 driver)

### Being tested (tell us how it goes)
- The **checkpoint freeze fix**: if loading a checkpoint still freezes the screen, send your logs (they include extra checkpoint information in this version)
- The **Jool Menu Zombies page** on custom maps: perks and power-ups use the map's own scripts, a map that renamed them shows a message
- **Split-screen on custom maps**, and mod weapons in co-op
- **Turrets** on Kowloon (should be fixed by the mod weapons fix)

### Known issues
- After a death the game sometimes **does not reload the checkpoint by itself**: open the pause menu and choose Restart from checkpoint
- **Lag spikes with OpenGL ES** on heavy custom maps (Kowloon) on mid-range phones: lower the Render resolution or use the Battery preset
- **Split-screen** is experimental: Zombies only, heavy on weak devices
- **Black hands with some mod weapons** on Mali GPUs, **flashlights** not drawn on some Mali drivers (Full Ahead)
- **Weak GPUs** (Adreno 610, Mali-G52, PowerVR): heavy maps stay slow; Vulkan needs a Vulkan 1.3 driver, otherwise use OpenGL ES
- When Android closes the game in the background to free memory, you go back to the launcher

## v0.19-alpha
*December 2026*

> Split-screen Zombies for two players on one screen (experimental), DualShock 4 and DualSense support, mods that are much bigger than before load (more effects and materials, weapon overrides, loose strings), camos that cover the whole weapon with real shine, a redesigned Jool Menu, a Model detail setting, optional L3/R3 touch buttons, and fixes for touch aiming, aim assist and several crashes.

### Split-screen (experimental)
- **Two players on one screen in Zombies**, each with their own controller: great with a TV, a dock or an HDMI cable. Turn it on in the launcher (**Settings > Game > Split-screen**), then pick **SPLIT-SCREEN (2 CONTROLLERS)** in the Zombies **LAN** menu and choose a map
- Player 2 has their own HUD (points, ammo, d-pad with equipment), can **pause** with Start, and the pause menu works from **either controller**
- Player 2's stance button works like player 1's: tap to crouch, hold to go prone, hold while sprinting to **dive**
- Known limits: Zombies only, the second player uses the second controller, and on weak devices the frame rate drops (two views are drawn)

### Controllers
- **DualShock 4 and DualSense** work, and their **touchpad no longer moves the camera**
- **A second controller works as player 1** when you are not playing split-screen (for example a DualSense paired to a handheld with built-in controls)

### Mods and custom maps
- **Much bigger mods load**: the limit of effects goes from 196 to **452** and the limit of materials from 4096 to **8192**. Heavy mods (Chronicles Reawakened and others) that stopped loading now run. They need more memory than the base game
- **Mod weapons are visible**: a mod's `<zone>_override` files are loaded after the zone they replace (before, the weapons of some mods were invisible)
- **Mod texts**: a mod's loose `localizedstrings/*.str` files are used when its zones don't have the text, and subtitles without a translation are hidden instead of showing a reference name
- **Co-op host on a custom map** accepts the mod's maps that are not Zombies maps too
- **Mod installer**: RAR self-extracting archives are recognized and the launcher explains how to unpack them with an archive app
- **Zone conversion** runs one at a time: starting it twice made both fail

### Camos
- **Camos cover the whole weapon**, the starting pistol included, and **never your arms**: the camo now follows the weapon's own model instead of material names
- **Gold, Diamond and Dark Matter** shine like the game's own gold camo, and the camo editor has a **Metal** option built the same way
- **Reflex sights stay visible**: reticles, lens glints and glass are no longer covered by a custom camo (the red dot of a Pack-a-Punched AK74u disappeared)

### Jool Menu
- **New round JOOL button** with the JOOL label, and a **new panel** with header, footer and clearer rows
- You can **sprint** while the menu is open (L3 works unless you press L3 + R3 together)
- In Zombies a **given weapon replaces the one in your hands** when both slots are full

### Graphics
- **Model detail** (Settings > Graphics): how soon models switch to simpler versions with fewer polygons as they get farther away, from **Ultra** (full detail farther) to **Lowest** (lightest for weak GPUs). **Auto** keeps what the quality setting chooses

### Controls
- **L3 and R3 touch buttons** (optional, Settings > Touch and gyro)
- **Full speed strafing and walking backwards** (optional): the game normally slows you down to 70% when moving sideways or back
- **Touch aiming is the same speed at every resolution**: with the Potato preset (360p) the camera turned at less than half the speed
- **Aim assist aims at zombies' chest** instead of the middle of their body box (hips, or lower on moving and crawling zombies)

### Fixes
- **Touch controls stopped responding after opening the Jool Menu** (you could not walk and shoot at the same time)
- **Crash after a long session** in the physics code (Five after ~40 minutes, custom maps such as zombie_back)
- **Crash with map models of some mods** (Color Tower and others) while drawing the map
- **Crash in the menus** when a slider was still held as its menu closed
- **Closing the game from recent apps** is no longer reported as a crash at the next start

### Known issues and in progress
- **Split-screen** is experimental: Zombies only, and it is heavy on weak devices
- **Black hands with some mod weapons** on Mali GPUs (Kowloon), and **flashlights** not drawn on some Mali drivers (Full Ahead)
- **Weak GPUs** (Adreno 610, Mali-G52 and similar): heavy maps stay slow; Vulkan needs a driver with Vulkan 1.3, otherwise use OpenGL ES
- The game closes instead of pausing when Android takes its window away
- **Jool Menu**: perks and round change come next
- Planned: Inno Setup installers in the mod installer, auto fire for touch, dedicated servers, a macOS build

## v0.18-alpha
*December 2026*

> Campaign checkpoints saved to disk with RESUME GAME, LAN co-op for Zombies, the Jool Menu (an optional built-in mod menu), Sight and Scope zoom with FOV up to 120, mods installed from the launcher (zip, 7z, exe), much smoother OpenGL ES (draw merging, shaders kept between updates and warmed up per map), logs sent straight to Discord, and crash fixes for Mali GPUs and Kino der Toten.

### Campaign
- The pause menu's **Quit** reads **Quit (saved at last checkpoint)**: there is no Save and Quit here, but the last checkpoint is kept and **Resume Game** continues from it
- **Checkpoints are saved to disk, and RESUME GAME continues from the last one**, as on PC. Before, checkpoints only lived in memory: closing the game or quitting to the menu lost them, and RESUME GAME restarted the mission from its beginning. Every checkpoint is now written to `players/campaign_checkpoint.t5ck` in the game's home folder; RESUME GAME loads its mission with the difficulty it was saved on and puts you back at that checkpoint. Starting a mission any other way (new game, mission select, the next mission) replaces it. Quitting from the pause menu keeps it: SAVE AND QUIT stays hidden as before, it is not needed

### Co-op
- **Host co-op on a custom map**: the host screen (LAN and online) has a **CUSTOM MAP** row that cycles through the maps of the mod the game runs with. Every player starts the game with the same mod chosen in the launcher
- **Quit from the pause menu on someone else's Zombies server** did nothing: the menu restarts the level, which only the host can do. Now you leave the server and go back to the menu
- **LAN for Zombies**: a new **LAN** row on the Zombies page, under Custom maps, with **Host a LAN game** and **Find LAN games**. Games on the same Wi-Fi or hotspot are found automatically and joined directly, without internet. A LAN game is not listed online; everyone needs the same T5Jool version. LAN games also show up first in the online server browser, as **LAN: name**

### Mod menu
- **Jool Menu**, a mod menu built in as a mod you install from the launcher (**Settings > Mods > Jool Menu**, off by default), for your own games: Zombies solo or as host, Campaign, and Multiplayer against bots only (it stays off on someone else's server, and in a Multiplayer match with other people). Opens with **L3 + R3** on a pad, the **JOOL** button of the touch controls, or `t5_modmenu` in the console
  - **Player**: god mode, demi-god, infinite ammo, no target, noclip, UFO, speed, refill health, and in Zombies **+5000 points** or **999,999 points**
  - **Weapons**: refill ammo, Pack-a-Punch the current weapon, **camos** for the weapon in your hands: Gold, Diamond, Dark Matter, Carbon and Red Tiger, drawn by the game, plus any PNG or JPG you put in `T5Jool/home/camos/` (details of the weapon kept), give any weapon of the map, take the current one
  - **Game**: kill all enemies, freeze AI, stop AI spawning, time scale, gravity
  - **View and position**: third person, save a position and go back to it
  - The **JOOL** button sits at the top centre of the screen, away from the D-pad and pause buttons, and the open menu takes only the taps on its own rows: the move stick and the other buttons keep working

### Mods and custom maps
- **Mods in a folder with spaces in its name work** (for example "Project 115"): every map stopped with "file sum/name mismatch", because the game separates its list of files with spaces. The launcher now renames such a folder (spaces become `_`) before starting the game
- **Mods that build weapons from attachment files work** (T5 Bot Warfare and others): building a weapon from its base and attachment files read the second file over the list of file names, so every such weapon failed ("Could not load base or attachment file weapons/mp/\displayName\...") and the game ran out of its 15 MB working memory. That memory is now 64 MB
- **The installer also opens .7z archives and Windows .exe installers** that are a 7-Zip or zip archive inside (most mod installers). Inno Setup and NSIS installers and .rar archives still need extracting on a PC or with ZArchiver; the launcher says which kind it found
- **Install mods and custom maps from the launcher**: Settings > Mods > Install a mod or custom map. Pick the .zip you downloaded, the mod's files, or a folder you already extracted; the launcher finds the mod inside (a `mods/<name>/` folder, a folder with the .ff files, or the files at the archive's root) and copies it into `mods/`, then offers to use it. .7z and .rar archives need extracting first (for example with ZArchiver); for Windows .exe installers it explains what to do

### Controls
- **Sight zoom and Scope zoom**, as in Black Ops 2: in the game's options under Field of view, and in the launcher. How much the view zooms when aiming, 50-150%: sight = iron sights and red dots, scope = weapons with a scope overlay (snipers). 100% is each weapon's own zoom. Dvars `bo1_sight_zoom` and `bo1_scope_zoom` (0.5-1.5)
- **Field of view up to 120**, in the game's options and in the launcher
- **Vibration on handhelds with built-in controls** (AYN Odin, Retroid, Anbernic and others): their controls show up as a pad without a motor of its own, so the game's rumble went nowhere. Pads that cannot rumble now vibrate the device instead

### Touch controls
- **AIM+FIRE keeps firing pistols, shotguns and burst weapons** while held: they fire once per trigger pull, so holding the button shot a single round. For those it now pulls and releases the trigger on its own; full-auto weapons are unchanged

### OpenGL ES renderer
- **Fewer hitches**: compiled shader programs are kept across updates (they were compiled again after every new version), and each map loads the programs it used last time during the loading screen. Only effects never seen before still compile in game, once
- Choosing OpenGL ES in the launcher lowers an FPS limit above 60 (or unlimited) to **60**: above it the frame time jumped between ~8 and 20-30 ms, at 60 it stays flat
- **Draw merging**: a draw that continues the previous one with nothing changed in between is sent to the GPU together with it. About a third of the draws in Kino der Toten (5000-7000 a frame) join the one before, which lowers the CPU time spent sending them. `T5_GL_MERGE=0` turns it off
- **OpenGL ES: fewer driver calls per draw**: the program, viewport, depth range and scissor are only set when they change, instead of on every draw. Busy maps make 4000-5000 draws a frame (Call of the Dead), and with OpenGL ES the draw path, not the GPU, was most of the frame
- **No crash loading a Campaign or Zombies map with OpenGL ES on Mali GPUs** (Exynos 1380 / Mali-G68 and similar): the driver crashed reading the GPU frame timer. The timer is now off on Mali and on drivers without the timer extension, and turns itself off if it cannot start; the overlay then shows no GPU time

### Graphics
- **Flickering moon in Der Riese** (seen on Adreno 710 with every driver tried): the sun/moon visibility test alternates two GPU queries and one of them kept reading almost nothing, so the moon flashed between full, a dark disc and nothing. The higher of the two readings is used now

### Launcher
- **Weapon camo without the Jool Menu** (Settings > Mods > Weapon camo): pick a built-in or custom camo for the weapon in your hands in every game, online included. Only you see it
- **Camo editor** (Settings > Mods): make weapon camos from 9 patterns (woodland, digital, tiger, carbon, hexagons, gradient, metallic, polished metal, gem facets), a **Shine** switch that gives the camo metal reflections in game like Gold and Diamond, up to 4 colours, scale, contrast, grain and a metallic look, or from an image in your gallery. Camos are saved as PNG in `T5Jool/home/camos/`, with a list to delete them
- **Report a problem** sends the logs straight away: **Send to Discord** opens the Discord app with the zip and your device info attached, **Share with another app** works with Telegram, mail, Drive and others, and **Save the logs somewhere else** lets you pick the folder (SD card, Drive...). The zip is still saved in Download too
- **About** redone in the style of the new home screen: version, build (ARMv8.2-A or generic), renderer in use, engine and license. The old card still listed out-of-date components
- **Warns when the game copy is not up to date** before starting a mod: without `zone/english/common_zombie_patch.ff` custom Zombies maps stop with "Could not find script ..." (`_zombiemode_ffotd`, `zombie_jump_down_127`)
- **Empty game files stop the launch** instead of showing their warning behind a game that then quits with "Missing game file"; "Play anyway" is still there. The warning recognizes the Switch version's (OpenBLOPS-NX) folder, whose zones are emptied after its own conversion, and explains to copy the zone folder from the PC instead

### Fixes
- **Crash when a Multiplayer match starts** (seen on a Snapdragon 7+ Gen 3): a developer check of the network tables, run on the first update sent to the players, is skipped
- **Crash in Kino der Toten while looking at something you can use**: a use hint with no text crashed while the game measured it (seen on a Snapdragon 7+ Gen 3)

### Known issues and in progress
- **Black screen after dying on Victor Charlie** (Vietnam): the checkpoint reloads, but the screen can stay dark. The log now records what covers the screen after a reload; send it if it happens
- **Mounted machine guns in Hue City** reported broken after a reload on older test builds; please retest with this version
- **PS4 controllers over Bluetooth** reported not working on some phones: send a log with the pad connected before starting the game
- **More Perks and Weapons** mod: missing textures reported, a log is needed
- **Weak GPUs on OpenGL ES** (Adreno 610, Mali-G52 and similar): heavy maps stay slow; on Adreno try Vulkan with a Turnip driver
- **Jool Menu**: perks and round change come next; a given weapon must be selected by switching weapons
- Planned: Inno Setup installers in the mod installer, auto fire for touch, dedicated servers

## v0.17-alpha
*December 2026*

> Custom maps start from the game's own Zombies menu, much higher asset limits for mods, a View distance setting with fog for weak GPUs, an optional AIM+FIRE touch button, launcher settings that were being cut off now apply, and fixes for vehicles, sliders, the pause menu and OpenBLOPS servers.

### Settings
- **The last launcher settings were ignored**: the engine read at most 32 commands from its command line, and the launcher now passes more than that. Whatever came after the 32nd was dropped: in practice part of the graphics quality, Effects, View distance and the Extra command line (so `+devmap` did nothing). The limit is now 128

### Touch controls
- **New AIM+FIRE button** (optional: Settings > Touch and gyro > AIM+FIRE button, off by default), as in phone shooters: hold it and the weapon aims down the sights, then fires on its own once the sights are almost up, with one finger. Dragging on it also turns the view. It sits above the reload button and can be moved or resized in the layout editor like the others

### Mods and custom maps
- **Custom maps inside a mod start**: a map that ships in the mod's folder (for example `mods/Kowloon/zombie_kow.ff`) is now found and loaded from there, as LinkerMod does on PC. Before, `+devmap zombie_kow` answered "Can't find map"
- **Mods whose menus reuse a list's highlight texture now convert** (for example 3D Cinema Survival): the converter lost track of that texture and refused the whole zone with "block cursor or references did not validate"
- **No crash loading custom maps with water but no water simulation** (for example Dark Color Tower): the game copied the map's water data into buffers it had never allocated
- **Custom maps that call builtins of later engines load** (Battery: `setscale`, 3D Cinema Survival: `forceviewmodelanimation`): they do nothing for now instead of stopping the map with "unknown function"; the log names any other missing function and the script calling it
- **A missing texture no longer stops a custom map**: an image the map refers to but does not ship is drawn with a default texture, instead of ending the load with "Couldn't load image"
- **Much higher asset limits for mods and custom maps**, like LinkerMod on PC: a mod's assets stay loaded on top of the map's, so new mods kept stopping with "Exceeded limit of N '...' assets". Animations 16384, models 4096, effects 4096, images 9216, shader sets 4096, menus 2048, scripts and raw files 4096, string tables 1024, physics and destructibles 256, and up to 65536 assets loaded in all. Materials stay at 4096: the renderer cannot address more
- **CUSTOM MAPS in the Zombies menu**: under Solo, a screen lists the maps of every mod in `mods/` and starts the one you pick. A map of the mod already running starts at once; one of another mod restarts the game with that mod
- **CUSTOM MAPS row and list fixes**: the row lights up like the others when selected, and A on a map in the list starts it (before, nothing focused the list's rows, so A did nothing)
- **The launcher offers the mod's map**: with a mod chosen, Campaign & Zombies asks whether to play its map straight away or open the main menu (the game's Zombies menu only lists the stock maps)

### Graphics
- **Settings > Graphics > View distance** (Full, Far, Medium, Near, Very near, Minimum): far-away buildings and objects are not drawn. On big Campaign and Multiplayer maps a weak GPU with OpenGL ES spent most of the frame sending thousands of objects to the driver (the frame rate dropped when looking at the horizon). The Potato preset uses Near, Battery uses Far
- **View distance fades into fog** instead of cutting off: past 40% of the chosen distance a haze thickens until the edge, in the map's own fog colour when it has one. A map whose own fog is already thicker keeps it

### Campaign
- **No crash on a use prompt without text**: when the hint for an object had no text (a weapon or trigger with no use string), the game crashed while measuring it
- **Braking a car or motorcycle no longer crashes the game** (Vorkuta's escape and other drivable vehicles): a pointer to the vehicle's body was cut to 32 bits
- **Pause menu: the mission objectives are listed again.** The list only appeared while the scoreboard button was held, so the pause menu showed MISSION OBJECTIVES empty

### Multiplayer
- **No more black screen when joining an OpenBLOPS server** whose stats layout differs from yours: 0.15 stayed connected after the host turned down your custom classes, but an OpenBLOPS host keeps waiting for them and never sends the map. The game now reconnects at once without offering them, and you play with the default classes

### Menus
- **A on the Campaign TV menu confirms the highlighted row** instead of moving on to the next one: the row could lose its focus between presses while still looking selected
- **A on the on-screen buttons selects again instead of moving down**: touching a menu button also moved the pointer there, which took the focus off the selected item, so A only focused the next one
- **Dragging a slider no longer crashes the game** (volume, brightness, sensitivity...): the slider being dragged was read from the wrong place on the 64-bit engine

## v0.16-alpha
*December 2026*

> Custom maps and mods with their own weapons start again, a memory overwrite on every Multiplayer map fixed, the second Fire button and D-pad in the launcher's layout editor, and no more false crash reports.

### Mods and custom maps
- **Custom maps and mods with their own weapons start again** (Facility, House, Kowloon, Night of the Living Dead, DarkColorTower, Renaissance and others). In 0.15 their weapons were read into a block of memory sized for the 32-bit game, too small for the 64-bit data, so the game crashed while loading the map or the main menu
- **Memory overwrites from 32-bit sizes**: besides the weapons, flame tables, a weapon's surface sounds and Multiplayer's impact effects table (loaded on every map) were given the memory size of the 32-bit game, so the 64-bit data ran past the end and overwrote whatever came next. Possible cause of random Multiplayer crashes

### Controls
- **Layout editor in the launcher**: the second Fire button and the small D-pad can be moved and resized there too (they were only in the in-game editor)

### Crash reports
- **No more false crash reports** when Android closes the app from the background: Android's own interface threads abort as the app shuts down, and the game wrote a crash report for it

## v0.15-alpha
*December 2026*

> A T5Jool server directory next to the OpenBLOPS one, the Crash Site boats fixed after a checkpoint, mods with custom weapons that start again, new splash and loading screens, a sharper upscaler for OpenGL ES and no more stretched picture on wide phones.

### Online
- **T5Jool server directory** next to the OpenBLOPS one: the server browser lists the matches of both, and a public match you host is listed on both (a match found on both is shown once). The T5Jool directory also relays the connection when a direct join fails. The server is in `tools/directory`; `+set bo1_directory2 ""` turns it off

### Campaign
- **Crash Site (river): the boats work again after a checkpoint.** Dying and coming back from a checkpoint left the boats stuck, so the mission could not go on. The checkpoint saved a stale position for vehicle bodies and did not reattach a boat to its path when the path started again. Fix contributed by a player

### Mods
- **Mods with their own weapon files no longer crash at start** (DarkColorTower, Renaissance and others with custom weapons): the weapon and flame table text files a mod ships were read with the original 32-bit field positions, so on the 64-bit engine most values landed in the wrong place. Their names, ammo, models and animations now go where the game expects them

### Launcher
- **New splash and loading screens** in the launcher's and website's style: dark grid with a scan line, the T5 logo in red corner brackets with a radar sweep, a glitching title and typed subtitle, boot lines with OK, corner readouts. The loading screen (next map, loaded save, restart with free memory) shows the map's name, what is happening and a scanning bar
- **Empty game files**: zone files of 0 KB (a copy from the PC that did not finish) are now reported as such, with one of their names. The launcher used to blame "Shrink game files" even when it was off

### Controls
- **Settings > On-screen controls > Aim while holding Fire and Aim**: turn it off and dragging a finger on the Fire or Aim button no longer moves the camera, so those buttons only fire and aim
- **On-screen buttons in the menus**: the D-pad moved the selection but A did not confirm it, in the Campaign & Zombies main menu among others. The 0.14 fix for taps had brought back, for touch players, the idle pointer that took the selection away from the D-pad. Now a pad button (on screen or real) keeps the selection until the pointer really moves, and a tap shows the cursor where the finger is before it clicks

### Renderer
- **No more stretched picture on wide phones**: the game capped the aspect ratio at 16:9, so on 19.5:9, 20:9 and wider screens the image was stretched sideways. It now uses the screen's own shape, with a wider view
- **Upscaler for OpenGL ES**: with a render resolution below the screen's, the image can now be enlarged with adaptive sharpening (Settings > Graphics > Upscaler: Sharpened, with the usual sharpness setting) instead of a plain bilinear stretch. Sharper at the low resolutions weak phones use, for one extra full-screen pass

### Multiplayer
- **"The host rejected the custom classes"** no longer ends the connection. When the host's stats layout differs from yours (other game files, a mod, another version), you join with the default classes instead, and the host lets you in

### Testing
- **Extra command line `+devmap <map>`** (or `+map <map>`) now starts Campaign & Zombies straight on that map, for example `+devmap river` for Crash Site. It was run before the main menu loaded and then lost

## v0.14-alpha
*November 2026*

> OpenGL ES offered when Vulkan fails, an Effects setting for weak GPUs, play statistics, touch layouts per mode, controller profiles, checkpoint fixes for the campaign, and the latest OpenBLOPS-NX fixes.

### GPUs and drivers
- **OpenGL ES when Vulkan fails**: if the Vulkan driver cannot create the device ("Couldn't create a Direct3D device"), the launcher says so at its next start and offers to switch to the OpenGL ES renderer with the Potato preset and play again, instead of only a bug report

### Performance
- **Settings > Graphics > Effects** (Full, Reduced, Minimal): fewer particles in fire, smoke and light beams, through a new engine setting (fx_density). Helps weak GPUs when an effect fills the screen, like the open Mystery Box or the hellhounds up close. The Potato and Battery presets use Minimal and Reduced
- **Fewer first-time stutters**: the shaders of every material are built while the map loads. Some were made only the first time an object appeared on screen

### Statistics
- **Play time, kills and best Zombies round** per map, counted by the game in `home/stats.txt`. They show on the home's status feed and on the **Stats and achievements** page

### Controls
- **Touch layout per mode**: Campaign, Zombies and Multiplayer each keep their own on-screen buttons layout. A mode without one starts from the layout of earlier versions
- **Controller type** (Settings > Controls): Xbox / AYN Odin, PlayStation or Nintendo layout. Each has its own button mapping and shows the buttons by their own names; Nintendo layout swaps A/B and X/Y so Jump stays on the bottom button

### From OpenBLOPS-NX (upstream, up to f162a0c)
- Executive Order: an undriven jeep no longer crushes a base guard and blows your cover
- Redemption: the Valkyrie Rockets drop even if their carrier dies before firing
- SOG: the choke prompt still shows the button to press when a language pack lacks its text
- Campaign: no crash when quitting while a map loads
- Animated bones with non-finite values (ragdolls, IK) are reset instead of stopping the game
- The zone converter handles fastfiles that use asset pointer slots (needed by mods like Animated Camos V3.0). A mod converted before must be converted again: delete its mod.kbz

### Fixes
- Campaign: after loading a checkpoint (dying and retrying), the client kept asking for snapshot updates based on ones the restore had thrown away, and threw away everything the server sent back ("Delta from invalid frame"). A restore now asks for full snapshots until one arrives. This is the likely cause of the river boat soft-lock and the black screen in Victor Charlie (creek_1) after a checkpoint
- Crash while a match or map started (in the weapon setup, G_ParseWeaponAccurayGraphInternal): a weapon with no accuracy graph name was read through a null name. It is now skipped

### Updates and reports
- Once a newer version is out, the launcher offers it at every start until it is installed, and the home shows it in the status feed
- The game log starts with the version and the APK variant, and the BuildId is found for Multiplayer too (it was "?")

## v0.13-alpha
*November 2026*

> Achievements, a graphics overlay for the OpenGL ES renderer, an APK for older CPUs, menus that work with every controller, and an option that frees several GB of game files.

### Launcher
- **New look**: a "tactical HUD" style across the whole launcher. Squared panels on a dark grid, red corner brackets on the selected item (easy to follow with a controller), monospace status labels. The home has a large Campaign and Zombies card with Deploy, Multiplayer beside it, and a status feed (game files, graphics, achievements, version). Settings, dialogs and the button mapping page use the same style. The T5Jool logo stays

### Achievements
- Campaign and Zombies achievements are unlocked offline: a message in game when one is earned, and a new **Achievements** page in the launcher with the date of each. They are kept in `home/achievements.txt`. Mods do not unlock any, as in the original game

### Controls
- Menus with a controller: on some devices A did nothing unless pressed together with a direction. The engine reads the pointer every frame, and an idle pointer brought the hidden cursor back and took the focus off the item chosen with the D-pad; now only a pointer that moves does. Touch is unchanged, so the on-screen buttons and taps work the menus as before

### Game files
- **Settings > Game files > Shrink game files** (off by default): once a zone is converted to .kbz, its original .ff is emptied to 0 KB. The game reads only the .kbz but checks that the .ff exists, so the file stays. Frees several GB; converting again later needs zone/ copied from the PC again. Suggested by the OpenBLOPS author

### Renderer
- OpenGL ES: the graphics overlay now works with it too (**Settings > On-screen info**): FPS, frame time, a frame-time graph, GPU time per frame and the GPU and driver, with the same items and sizes as the DXVK one
- OpenGL ES on Mali: 16-bit images (L16, G16R16, A16B16G16R16) go up as half floats when the driver has no EXT_texture_norm16, and anisotropic filtering stays within the driver's maximum (both raised GL_INVALID_VALUE)

### Fixes
- Campaign: crash at the end of Vorkuta, on the motorcycle, still happened on some devices. Every collision check against an entity with non-finite position, angles or bounds now reports no contact instead of stopping the game

### Older CPUs
- A second APK, **T5Jool-v0.13-alpha-arm64.apk**, built for plain ARMv8.0-A, for phones whose CPU predates ARMv8.2 (Cortex-A53, A57, A72, A73: Snapdragon 835 and earlier, older Helio and Exynos). The usual APK, `-arm64-v8.2`, stays the faster choice for everything newer. The updater keeps each install on its own variant
- Building: `tools/t5/build_android.sh both` makes both APKs, each in its own build folders

## v0.12-alpha
*November 2026*

> A second renderer, OpenGL ES, for GPUs whose Vulkan driver cannot run the game; more GPUs and drivers start with Vulkan; and a round of crash fixes, mods included.

### Renderer
- **OpenGL ES renderer (experimental)**, next to Vulkan (DXVK): **Settings > Renderer**. It is OpenBLOPS' Direct3D 9 over OpenGL backend from the Switch build, ported to EGL and OpenGL ES 3. Meant for GPUs whose Vulkan driver cannot run the game
- On GPUs without S3TC (most Mali) the DXT textures are decoded on the CPU, so the renderer uses more memory: pair it with the Potato preset
- The first start after an update builds the shaders (a few seconds of stutter); later starts load them from the cache
- Upscaler, FXAA, frame generation and the DXVK HUD are Vulkan only; render resolution works with both

### GPUs and drivers (Vulkan)
- **Samsung Xclipse**: "Couldn't create a Direct3D device" at start. If the driver refuses the Vulkan device, DXVK retries with only the extensions it needs
- **Mali with PanVK**: "Couldn't create a Direct3D device" because of geometry shaders. BO1 does not need them when the driver supports shaderOutputLayer, so they are no longer requested
- **Mali with PanVK**: "CreateTexture failed" at start. Compressed textures the driver refuses as mutable images are created without sRGB views
- **Turnip on a non-Adreno GPU** (vulkan.ad07xx.so, folders named Turnip) is recognised and the system driver is used instead

### Mods
- **Mods now load**: the game looked for the converted mod zone in the base game's folder instead of the mod's (mods failed with "Missing game file", or crashed on their weapons)
- A mod whose zone could not be converted no longer stops the game: the launcher says so and starts the base game
- Crash at the start with mods whose weapon files leave the flame tables empty
- Script errors now name the missing function ("Script link: ... is called but not defined"), to find broken mods and game files

### Settings
- **Potato preset goes lower**: 360p, no impact marks on characters, lower-detail water, fewer ragdolls and dynamic lights. The model detail setting (r_lodScale) now really applies (it was reset as a cheat setting)

### Fixes
- **Zombies: Kino der Toten (and other maps) stopped at the start with "Server script compile error: unknown function"**: the co-op late-join script called a function this engine does not have
- **Multiplayer: crash when a vehicle (RC-XD) checked collisions**, for example on Nuketown
- **Crash in Create a Class** when a list scrolled by itself
- Crash when a bullet's spread was not a valid number (Kino der Toten)
- Campaign: crash at the end of Vorkuta, on the motorcycle (a vehicle with invalid physics was checked against glass)
- Failed internal checks no longer stop the game: like the retail game, it logs them and goes on
- Crash when the game stopped with an error while starting
- Main menu: the in-game touch controls could show up over a menu; now only when Mason really walks
- The T5 "Starting" screen could stay over the game with Android animations turned off (battery saver, "Remove animations")

## v0.11-alpha
*November 2026*

> Lower resolutions for entry-level phones, and two crash fixes.

### Settings
- **Lower render resolutions** for entry-level phones: down to 240p (about 20% of a 1080p screen), upscaled to the screen

### Fixes
- Crash in game with the touch stick or a pad pushed to a diagonal (an engine check on the stick value, SIGTRAP)
- Crash when the game went to the background with a custom Vulkan driver (Turnip, PanVK): the surface was recreated through the wrong Vulkan loader

## v0.10-alpha
*November 2026*

> A new engine: T5Jool now runs on [OpenBLOPS-NX](https://github.com/HDErick/OpenBLOPS-NX) by HDErick, NaGaa95 and the OpenBLOPS team, with the T5Jool Linux and Android layer on top. The source code is released under GPL-3.0.

### Highlights
- **New engine** (OpenBLOPS-NX, native 64-bit): **Campaign**, Zombies and Multiplayer in one port
- **Source code released** under GPL-3.0, with build scripts for Linux and Android. The v0.8 code is in the `legacy-0.8` branch
- **Multiplayer**: Offline Match against bots, **Host Match** and the **community server browser** (Unranked tab), direct connect, and a relay so no port forwarding is needed
- **Touch-only play**: menus work with on-screen pad buttons and a D-pad, smoother touch aim in game
- **Mods are back**, and every launcher setting reaches the new engine

### First start
- The game's zones are converted once to the new 64-bit format (`kbz/` folder). On Android the launcher does it at the first start, with a progress bar. It takes a few minutes and needs some free space
- On Linux: `tools/t5/convert_zones.sh <game folder>`

### Controls
- **Menus without a controller**: on-screen D-pad (bottom left), A, B, X, Y (bottom right), LB, RB, LT, RT, Start and Back. They work in every menu, the pause menu and the team and class menus too
- A tap on a menu item still selects and presses it
- A pad button never also clicks the menu item behind it
- **Touch aim** and **mouse look** work in Multiplayer
- **Aim smoothing** for touch aim: new slider in the launcher (Touch and gyro)
- **Back and the B button no longer close the game** on Android; leave with Quit in the game or Home
- **Gyro aiming** uses the device's own gyro when the controller has none (handhelds, phones). Modes: Always or While aiming, with sensitivity and invert
- **Vibration**: on/off and strength from the launcher; with the touch controls the device itself vibrates

### Mods
- Choose a mod in the launcher (**Settings > Game > Mods**). Put each mod in `mods/<name>/` in the game folder, with its `mod.ff`
- The mod's zones are converted at the first start, like the game's
- Linux: `convert_zones.sh` converts mods too; start with `+set fs_game mods/<name>`

### Settings
- **Field of view** up to 110 degrees: launcher slider, and the game's own FOV setting now works
- **FPS limit** from the launcher works (the game was capped at 60)
- **Resolution scale and upscaler** work again: the game renders smaller and DXVK upscales, and touches land where you tap
- **FPS counter** uses the game's own counter

### Launcher
- New **Mods** section, **Field of view** and **Aim smoothing** sliders
- Dead Ops Arcade, the solo save card and the ping toggle are removed for now (not on the new engine yet)
- Zone conversion with a progress bar at the first start

### Fixes
- **Summit (mp_mountain) froze when the match started**: breaking glass looped forever
- **Broken glass now falls**: every shard used to come out with zero area and stayed in the air (all maps)
- No more crash when quitting on Android
- Local split-screen is off on Android, so the handheld's pad is never taken by a second player

### Not on the new engine yet
- Solo saves, Dead Ops Arcade, Zombies co-op online and the T5Jool dedicated servers ([SERVER.md](SERVER.md) is for v0.8)

## v0.8-alpha
*November 2026*

> T5Jool is no longer Zombies only: a new menu with Zombies and Multiplayer, games and matches anyone can join from the online list, and the relay for players behind a router or a mobile network.

### Highlights
- **New menu and launcher** with Zombies and Multiplayer sections
- **Host online games** (Zombies co-op) and **online matches** (Multiplayer, beta) that anyone can find, with UPnP or the master server relay
- Includes every fix of v0.7 and v0.7.1 (low memory devices, Mali with PanVK, touch, gamepads, wide screens)

### Menus
- **New menu layout**: the main menu has **Zombies** (Solo, Co-op online, Co-op on local network) and **Multiplayer** (Play vs bots, Host online match, Find matches), then Join by address, Options, Mods, Credits and Quit. Each online list shows only its own kind of game
- **Launcher**: T5Jool is now "Black Ops Recomp". The home screen has two large cards side by side, **ZOMBIES** and **MULTIPLAYER** (opens the game on the Multiplayer page, with its own picture), with Dead Ops Arcade, Settings, Report a bug and Discord in one row below. More space between items, and graphics and driver are shown in a single card. The card pictures can be replaced with your own: put `card_mp.jpg` (or `card_zombies.jpg`, also .png or .webp) in the T5Jool folder. Small buttons no longer wrap their text
- After a multiplayer match, and after Quit to menu from one, the game comes back to the Multiplayer page

### Online
- **Host online game** (Zombies > Co-op online): host a Zombies co-op game that anyone can find in the online list. The game opens the router ports by itself with UPnP (home Wi-Fi), and the pause menu shows whether other players can reach you
- The online list only shows games that can really be joined: the master server checks each one from another port. Games hosted behind a router without UPnP, or on a mobile network, are not listed (friends can still use Join by address)
- **Relay for hosted games**: when a hosted game is not reachable (router without UPnP, mobile network, CGNAT), it goes through the master server's relay. Players join it from the online list like any server, also with older versions of T5Jool
- **Online matches (beta)**: Multiplayer > Host online match hosts a multiplayer match that anyone can find in Multiplayer > Find matches (players only: the game scripts add no bots to network matches), with UPnP or the relay like Zombies
- Online list: a game hosted through the relay was shown with the wrong port (the host's own 3074), so joining it connected to the dedicated server on the same machine. The game port now comes from the port that answered, and pings are matched by address and port
- Joining a game from the list switches the game to multiplayer or Zombies by itself when needed (a multiplayer match needs a restart in multiplayer mode)
- Master server (`tools/master`): reachability check from UDP port 3077, relay on UDP 3078 and 3100-3199, which must be open on the VPS

## v0.7.1-experimental
*November 2026*

> Experimental update of v0.7: Mali GPUs with PanVK reach the game, more touch controls, touch scrolling in the menus.

### Highlights
- **Mali GPUs with PanVK: fixed the crash right after startup** (tested in game on a Mali-G615)
- **Touch controls in multiplayer**, a **second fire button** and a **D-pad**
- **Menu lists scroll with a finger**, and Versus has Start match at the top

### Update (same version)
- **Gamepads**: a `gamecontrollerdb.txt` (the community mapping database for SDL) in the game folder or in `t5jool/` adds mappings for pads SDL does not know. The log lists every pad with its name and type (Xbox, PS4, PS5, Switch Pro...), and says when one is ignored
- Touch: **fixed the menu scrolling by itself** after a tap, and taps on an item work at the first try (the jump of the cursor to the finger no longer counts as a drag, and small finger movements are ignored). The finger lift did not always reach the menu, so the list kept following the cursor; the menu now reads whether the finger is still down
- Fewer log lines during play: the memory diagnostics printed a line every time an image streamed in, which could cause small stutters

### Fixes
- **No more stretched image on screens wider than 16:9** (most phones, 21:9 monitors): with the aspect ratio on auto the game stopped at 16:9 and stretched the picture sideways. It now uses the real screen ratio, with a wider field of view
- **Gamepads in multiplayer (Versus)**: the pad worked in Zombies but not in multiplayer. Multiplayer starts straight into the map, so the pad button and stick bindings, loaded at the first main menu, were never loaded. This also affected the touch controls, which are a virtual pad
- Mali GPUs: when the graphics do not start, the error window explains that the stock Mali driver is not enough and a PanVK driver is needed (or, with a custom driver, to try another PanVK version)
- **Touch: the menu lists scroll by dragging a finger** (Options, Versus, maps, Create a Class...). A tap still selects: the item is chosen when the finger lifts, and only if it did not move
- Versus: **Start match is now at the top** of the page. On short screens, and with touch, the list did not scroll down to it
- **Mali GPUs with PanVK: fixed a crash right after startup** (Mali-G615): the driver reports "present wait", but on Android the swapchain belongs to the system Vulkan loader and the call jumped to an invalid address. DXVK no longer uses present wait on Android
- A Turnip driver (for Adreno) chosen on a phone without an Adreno GPU is now skipped with a clear message in the log, instead of failing graphics startup

### Touch controls
- **Touch controls in multiplayer** (Versus): they never appeared, because in a multiplayer match other input states stay on besides menu and console
- **Second fire button** on the left, above the stick, to shoot with either hand
- **D-pad** (up, down, left, right) in the top left: on Moon the P.E.S. helmet and the special items use it
- All new buttons can be moved and resized in Touch controls layout; layouts saved before keep working

## v0.7-experimental
*November 2026*

> **Experimental build for testing more devices.** It fixes "Out of memory" on phones with less low memory and adds Versus (beta), but several changes have had little testing. If something breaks, please send your logs (launcher > Logs) on Discord with your device model.

### Highlights
- **Less "Out of memory" on Kino der Toten, Five and Der Riese** on phones with less low memory (tested on a Motorola edge 70 max)
- **Versus (beta)**: an offline multiplayer match against bots from the main menu, with native team and class menus and **Create a Class**
- **Mali GPUs (experimental)**: custom PanVK drivers are now loaded the same way as Turnip on Adreno
- Several 64-bit crash fixes: explosions near cars and barrels, player bodies, vehicles, map unload

### Fixes
- Custom Vulkan drivers on Mali GPUs (PanVK) load through the driver namespace like Turnip on Adreno. They failed with "libhardware.so not found", and the stock Mali driver lacks VK_EXT_robustness2, which DXVK needs
- Android: Quit to menu (pause) and Return to menu (game over) restart the game into the menu with clean memory. On phones with less low memory the disconnect itself ran out of memory
- **Less "Out of memory" when loading Kino der Toten, Five and Der Riese on phones with less low memory** (seen on Snapdragon 778G and SM8845): a map needs about 190 MB in one block, and only the largest free zone below 2 GB can hold it. Other large blocks now go into that zone only when they fit nowhere else, and the skinned vertex cache, index buffers and temporary image memory (about 40 MB) no longer use memory below 2 GB
- **Fixed a crash when a multiplayer map unloads** (end of match, map rotation): invalid material pointers in the multiplayer menus are skipped while the game checks which assets are still in use
- **Fixed a crash when a vehicle spawns** (the RC-XD killstreak in the multiplayer test boot): the vehicle's collision helper lost its function table when the vehicle was cleared
- **Fixed a crash when the player dies and leaves a body** (blown up next to a car in the multiplayer test boot): six places looked up the player with the 32-bit position of the entity's class name. This also affected zombie corpses and AI pathing
- **Fixed a crash when something explodes near destructible objects** (barrels, cars, crates): the queued area damage lost the upper half of the object's address on 64-bit. Seen on Verrückt and in the multiplayer test boot, after a few minutes of play

### Development
- Low memory diagnostics for the "Out of memory" on some phones (Kino der Toten, Five, Der Riese): the log lists the large allocations below 2 GB and, when memory runs out, the address space below 4 GB. Two test switches: `+set bo1_lowmem_waste N` takes N MB of low memory to reproduce a phone with less of it, and `+set bo1_pmem_ext 1` loads large fastfiles between 2 and 4 GB (not safe yet: it crashes in places that keep pointers in 32-bit integers)
- Model lighting no longer passes a pointer through a 32-bit integer (first of those places)
- **Versus (beta)** in the main menu: an offline multiplayer match against bots without typing a command line. Choose the mode, map, time limit, friendly and enemy bots (Team Deathmatch and Free-for-all) and their difficulty, then Start match. The game restarts in multiplayer with every item unlocked. The choices are saved
- **Create a Class (Versus)**: five custom classes with every weapon, attachment, perk, grenade, equipment and killstreak. In a match the team and class choices use the native menu (touch, pad and keyboard), and "Edit custom classes" opens the editor. Classes are saved in `t5jool/classes.txt` in the game's home folder. The offline game read custom classes from a function that always returned nothing on PC
- Create a Class: choosing a custom class again reloads it, so changes made in the editor apply from the next spawn. Killstreaks can be chosen
- Fixed a crash in the graphics driver when a Versus match ends and the game restarts into the menu
- The native team and class menus work even when the native menu is turned off in the multiplayer settings
- Versus: the choices no longer jump back to the first option. At the end of a match the game restarts into the T5Jool menu instead of closing (it looked like a crash)
- Multiplayer test boot (`+set bo1_zombies 0`): the Zombies solo save mod is not loaded
- Multiplayer test boot: fixed a freeze after startup and while loading the map (the loading screen waited for a file the game was still loading)
- Multiplayer test boot: fixed a crash right after the map loaded (the Zombies screen effects are missing on multiplayer maps and are now skipped)
- Multiplayer test boot: if no frame starts for 60 seconds the game stops and writes where every thread got stuck
- Android crash log: also lists the registers and stack entries that point into the game code, so a crash with a broken call stack can still be traced
- Android: stack protection in the game code (a stack overwrite stops in the function that caused it) and the build ID in the log, so crash reports are always translated with the right symbols
- Android build: the symbols saved for crash reports now come from the library just built (an old one from a previous build configuration was picked)
- **Fixed a stack overwrite when a map loads** (exposure settings wrote past the map name buffer): it crashed the multiplayer test boot on Android right after the map loaded
- Multiplayer test boot: **multiplayer stats work**: the stats buffers are 40 KB (the launch-day exe had 40168 bytes, the updated game files need 40548), in the player's storage, the server's per-client copies and the stats sent between them. Before, the first stat written (blowing up a car) ended the match, then stats were skipped
- Multiplayer test boot: log lines for the team and class menus (`T5Jool menu:`), including the keys they receive
- Multiplayer test boot: the gamepad D-pad and left stick move through the original menus (team, class), A selects; a tap selects the item under the finger
- Menus: framed panels whose material is missing from the game files are no longer drawn as a checkerboard (multiplayer Settings panel)
- Android: the touch screen now moves the menu cursor of the original game menus (the cursor position stayed at the corner)
- Multiplayer test boot: bots (Combat Training) move, shoot and knife: the script only enabled them in developer builds
- Multiplayer test boot (Android): leaving a match goes back to the launcher instead of crashing while the multiplayer menus are reloaded
- Multiplayer test boot: the pause button opens the original multiplayer menu (choose team and class) instead of the Zombies pause menu
- Android "Out of memory": the log now shows how much low memory is free and how it is split, to tell "used up" from "fragmented"
- Startup watchdog: if the game is still not past startup after 45 seconds it stops and writes where every game thread got stuck to the log (`BO1_INIT_TIMEOUT`, 0 = off)

## v0.6-alpha
*November 2026*

### Highlights
- **Faster save loading**: perks, weapons, power and doors come back almost at once
- **Potato graphics preset** for weak PCs and devices, in game and in the Android launcher
- Android: the launcher's graphics quality now really changes texture detail

### Solo save
- **Much faster loading of a save**: perks come back at once (no bottle animation at each machine), power and doors are restored at the same time as weapons and perks

### Graphics
- **Potato preset** for weak PCs and devices: in game, Options > Graphics > Preset: Potato (lowest textures, no shadows, depth of field, glow, distortion, impact marks or clouds, simpler models; on PC also 1280x720). Preset: High brings the original look back
- Android launcher: new **Potato** graphics preset (540p, 30 FPS, Potato quality) and a Potato level in Graphics quality
- Android: the graphics quality chosen in the launcher now really changes the texture detail (the game was choosing it by itself and ignored it)

### For modders
- `+set t5_dumpscripts 1` saves the game scripts loaded from your own fastfiles to `t5jool/scriptdump` (off by default), to write mods and features against the real scripts

## v0.5-alpha
*November 2026*

### Highlights
- **Stock Qualcomm driver works**: Turnip is no longer required on Adreno (it is still faster and stutters less)
- **Solo save** (experimental): your solo game is saved at the start of every round from round 2, one save per map. **Play Solo > Load game** lists them with round and date; New game warns you when the map already has a save

### Solo save
- Main menu: Play is now **Play Solo**, with New game and Load game
- Saved: round, points, weapons with their ammo, perks, opened doors / debris / airlocks, power, and the next special round (dogs, thief, monkeys)
- Not saved yet: the mystery box spot, Pack-a-Punch / teleporter links, equipment (Moon's gas mask and hacker), knife upgrades, claymores, map Easter eggs
- **Game over menu** in solo when the map has a save: **Retry round N** (from the beginning of the round you died in), **New game** or **Return to menu**. The save stays, so Load game can also retry that round later
- Load game > a save > **Delete save** (press twice) removes it. Turn saving off in Options > Game > Solo save
- Files: `t5jool/saves/<map>.sav` in the T5Jool home folder. Script part: `mods/t5save` (loaded automatically, does nothing in co-op or on servers)

### Android
- **New launcher home**: big Play Zombies and Dead Ops Arcade buttons over the menu background, Settings / Report a bug / Discord buttons, and status cards on the right (game files, last solo save, graphics summary, driver) that open the right page when tapped
- **New launcher settings**: categories on the left (Game, Graphics, Frame generation, Controls, Touch and gyro, Advanced, Help and about), a short explanation under every option, short choices as buttons instead of pop-up lists
- **Help and about** page: T5Jool card with logo and version, your device with icons (processor, graphics, memory, system, display, storage), Discord banner in its own colours
- **Graphics presets**: Battery, Balanced, Quality and Smooth set resolution, quality, FPS limit and antialiasing in one tap
- **Loading screen** while the game restarts for a new map or a loaded save (it restarts to free memory) and while it starts: the map name and what is happening, instead of a black screen and a flash of the launcher

### Fixes
- Android: Turnip's shader cache is now really kept between games (it was always empty: every start compiled all shaders again). Faster map loading, less stutter
- Android: DXVK no longer fails to allocate memory when the preferred memory type is not allowed for a resource (the stock Qualcomm driver allows only some types for buffers): the game now runs on the stock driver
- Android: mods with scripts (horde, zinfo, the solo save) are in the app again: folders starting with "_" (mods/_stack) were left out of the APK
- No more crash after an error in the main menu (for example "Bad server address" when joining): the game closed with "Exceeded limit of 16 'font' assets"
- D-pad HUD: the equipment highlight, the ammo circle and the ammo counters now use their real images. Fixes the checkerboard square on Moon (missing HUD images are also no longer drawn)

## v0.4-alpha
*November 2026*

### Highlights
- **Lossless Scaling frame generation on Android** (experimental): up to 2x, 3x or 4x the frames on screen, with your own copy of Lossless Scaling
- **FXAA antialiasing** on Android, much lighter than MSAA
- **Fixes for online play**: a crash on Moon, automatic updates from the right GitHub page

### Graphics
- **Frame generation** (Android, experimental): Settings > Frame generation. Import your own `Lossless.dll` once (from your Steam copy of Lossless Scaling: it stays in the app's private storage), then choose 2x / 3x / 4x, flow scale and performance mode. Built on lsfg-vk (MIT) by PancakeTAS and the Android branch by GameNative
- With frame generation on, Show FPS shows both numbers, e.g. `60 FPS -> 120 LSFG`
- **FXAA** (Android): Settings > Antialiasing (post-process). Smooths jagged edges for about 1 ms per frame
- Linux: `./t5jool.sh --lsfg` for Lossless Scaling frame generation with lsfg-vk, `./t5jool.sh --vkbasalt` for FXAA/SMAA with vkBasalt

### Fixes
- Mods: `mod.ff` and custom map files are found in the game folder too (the engine only looked in the T5Jool home folder, so mods chosen in the Mods menu did not load)
- Online: no more crash when a weapon is used before your game has received it (Moon: gas mask and then a grenade)
- Moon: no more "sm_sunSampleSizeNear is cheat protected" flood (hundreds of lines a second in the log, extra work every frame)
- Android launcher: automatic updates and bug reports now use the right GitHub repository (T5-Jool---Black-Ops-Recomp). If the launcher does not offer this update, download it by hand once from the Releases page

## v0.3-alpha
*November 2026*

### Highlights
- **Online multiplayer with dedicated servers**: Multiplayer > Online lists the servers on the internet with their ping, and you join mid-round
- **Host your own server** on Linux, without graphics: several rooms on one machine, map rotation, automatic restart. Guide: [SERVER.md](SERVER.md)
- **Join by address** for servers that are not in the list
- **Mods**: a new Mods page loads community mods made with the Black Ops mod tools
- **Ping** on screen and in the scoreboard

### Multiplayer
- Multiplayer menu split into **LAN** (host or join on the same Wi-Fi), **Online** (dedicated servers) and **Join by address** (type an IP; the last one is remembered)
- Joining a server on the internet works (it used to wait for an online login that T5Jool does not have)
- **Ping indicator** at the top right when you play on someone else's game (green / yellow / red); can be turned off in Options > Show ping or in the Android launcher
- **Scoreboard** in co-op and on servers: points, kills, headshots and the ping of every player (no more empty columns)
- Zombies games always show at most 4 players

### Dedicated servers (Linux)
- `./t5jool-server.sh` runs a server with no graphics or sound, for a PC or a VPS. Settings in `~/.config/T5Jool/server.cfg`: name, map, max players, port, mod
- **Several rooms on one machine**: `./t5jool-server.sh <room>` runs another server with its own map and port
- **Map rotation**: `ROTATION="map1 map2 ..."`, one match per map; players reconnect to the new map by themselves
- At the end of a match the server starts a new one on the same map, with the players still connected
- An empty server restarts its match from round 1 after a minute
- Automatic restart after a crash; Ctrl+C stops it; the script checks missing system libraries and game files
- Master server for the online list: `tools/master/t5jool_master.py` (Python only, no dependencies)
- No more "Field faction changed ... MG42" warnings

### Mods
- **Mods** page in the main menu: lists the mods in the game folder (`mods/<name>/` with `mod.ff`); choosing one restarts the game with it, "None" goes back to the base game
- Mods get larger asset pools (more weapons, models, scripts and tables)
- Dedicated servers can run a mod (`MOD="name"`); players need the same mod

### Launcher (Android)
- **DXVK overlay** can be customized: choose what it shows (FPS, frame times, GPU load, GPU memory, GPU and driver, draw calls...) and its size
- New option: Show ping (online games)
- The bug report zip keeps only the recent logs (it could contain more than 100 files)
- Build: uses Java 21 or 17 by itself when the system Java is too new for Gradle

### Menus and fixes
- The **Test** page (developer helpers and power-ups) is no longer in the main and pause menus
- After touching the screen in a menu, the controller can move through the menu again
- Credits start from the top every time you open them, and you can scroll them (up/down, mouse wheel, or drag with your finger)
- Logs: a performance line every 30 s of play (average FPS, 1% low, worst frame), to track down FPS drops

## v0.2-alpha
*November 2026*

### Highlights
- **Much smoother**: no more GPU stalls from light glows, lighter logging, CPU build tuned for modern Snapdragon chips
- **Vibration, gyro aiming, mouse and keyboard** on Android
- **Automatic updates** for T5Jool and your Turnip driver
- **Experimental Mali GPU support** with the PanVK driver
- Kino's flickering lamps and Der Riese's green spawn yard fixed

### Performance
- Light glows (lamp halos) no longer make the CPU wait for the GPU every frame: the GPU is no longer stuck at 100% and frame pacing is steadier
- Console logging is buffered instead of written line by line: fewer stutters when many messages arrive at once (end of round)
- Android build optimized for ARMv8.2-A (see Build)

### Graphics
- Kino der Toten: lamps and the lobby sign no longer flicker (client-script lights keep their state between snapshots)
- Der Riese: the spawn yard is no longer washed green by the transformer sparks (FX light radius clamp)
- Correct bloom tint and spotlight direction

### Engine
- Co-op: player and corpse loop sounds sync correctly (no more "Field ... changed" errors)
- Holding the scoreboard no longer stops your movement
- Fixes to pathfinding, aim targets, sound occlusion, scorch marks, moving-object effects, third-person camera and rotation math
- Thanks to **micycle1** for the lighting, net field and decompile fixes

### Options
- The crosshair is always on at startup (an old menu setting could leave it hidden)
- **Show FPS** works again, with a bigger counter
- **Audio**: master, music, sound effects, voices, cinematics and menu music volumes
- New **Depth prepass** option (try it off on handhelds)
- Small T5Jool version label in the bottom-right corner, always visible (useful in screenshots and bug reports)

### Controls
- **Vibration**: firing (stronger for shotguns and launchers), taking damage and explosions. On the controller, or on the device's own motor on Android when the controller can't vibrate. Strength adjustable
- **Gyro aiming**: from the controller (DualSense, Switch Pro...) or the device gyroscope on Android. Always or only while aiming down sights, with sensitivity and axis inversion. Works in any screen orientation
- Vibration and gyro settings are in Options > Controls in game, and in the launcher Settings > Controls on Android
- **Mouse and keyboard on Android**: using them hides the touch controls, like a controller

### GPUs
- **Experimental support for non-Adreno GPUs** (Mali and others, untested): custom Vulkan drivers that are not for Qualcomm (like Mesa PanVK) are loaded directly instead of through libadrenotools
- The launcher offers the **PanVK** driver by FristOneRR on Mali GPUs (Settings > Download a driver) and shows a one-time "Experimental GPU" notice
- The game log now reports the device GPU and how the Vulkan driver was loaded

### Logs
- New **Game logs** setting in the launcher: errors only, normal (default) or detailed
- Console output is buffered and written once a second instead of line by line, and no longer copied to logcat: less work every frame
- Repeated lines and known noisy messages are collapsed, so logs are smaller and easier to read
- Stutters in game ("hitch") are written to the log with their duration and server time, to find their cause
- Linux: `T5_LOG=0/1/2 ./t5jool.sh` sets the same levels

### Launcher (Android)
- **Automatic updates**: checks GitHub for new T5Jool versions and installs them
- **Driver updates**: tells you when a newer version of your Turnip driver is out
- Driver download lists both Mr Purple and StevenMXZ drivers

### Build
- Single version number in `src/t5jool_version.h`, used by the game, the APK and the Linux package
- Two Android builds: **arm64-v8.2** (optimized for Snapdragon 845 and newer: faster atomics and math on the CPU side) and **arm64** (generic, for every 64-bit device)
- The launcher warns if the v8.2 build is installed on an older CPU, and the updater downloads the same variant you have

## v0.1-alpha
*November 2026*

First public alpha.
- Native 64-bit builds for Android (arm64) and Linux (x86_64), Vulkan rendering through DXVK with shader cache
- Snapdragon GSR and FSR 1 upscalers, render scale and sharpness
- LAN co-op from the Multiplayer menu: automatic game discovery, join in progress, PC and Android together
- Controllers, button remapping, movable and resizable touch controls
- New main menu, pause menu and loading screens with map previews and original menu music
- All Zombies maps plus Dead Ops Arcade
- Android launcher: splash screen, resolution / upscaler / FPS limit / V-Sync settings, automatic Turnip driver download, bug and crash reporting to GitHub or Discord
- Each new map starts in a fresh process on Android to avoid running out of memory
- Linux package with `t5jool.sh`: asks for the game folder and player name, `--install` adds a menu entry
