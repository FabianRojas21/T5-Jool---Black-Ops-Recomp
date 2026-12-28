#include "directory_engine.h"
#if defined(OPENBLOPS_NO_STEAM_AUTH) && defined(KISAK_SP)
#include "directory_protocol.h"
#include <client/splitscreen.h>
#include <database/db_registry.h>
#include <client_mp/cl_main_mp.h>
#include <gfx_d3d/r_material.h>
#include <qcommon/cmd.h>
#include <qcommon/common.h>
#include <server_mp/sv_init_mp.h>
#include <ui/ui_main.h>
#include <ui/ui_server.h>
#include <ui/ui_shared.h>
#include <ui/ui_utils.h>
#include <ui_mp/ui_main_mp.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <list>
#include <string>
#include <vector>
#include <dirent.h>
#include <cctype>
#include <cstdlib>

#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
void UI_SplitScreenBeginZombie(UiContext *dc, itemDef_s *item);   // ui_splitscreen.cpp
#endif

namespace
{
constexpr const char *browserName = "server_browser_unranked";
constexpr const char *hostName = "openblops_zombie_host";
constexpr const char *passwordName = "join_password_popmenu";
constexpr const char *customMenuName = "t5jool_custom_maps_menu";
constexpr const char *customButtonName = "t5jool_custom_maps";
// T5Jool: LAN row on the Zombies page and its small menu (host / find on the local network)
constexpr const char *lanButtonName = "t5jool_lan";
constexpr const char *lanMenuName = "t5jool_lan_menu";
bool lanMode = false;   // the browser and the host menu were opened from LAN
bool choosingMap = false, configuringHost = false, startingHost = false;
std::string selectedMap = "zombie_theater", runningHostMap;
char customHostCaption[128] = "CUSTOM MAP: -";   // T5Jool: host menu row cycling the running mod's maps
char mapCaption[128] = "", hostNotice[192] = "";
char browserStatus[256] = "", browserCounts[96] = "";

bool Named(const char *a, const char *b) { return a && b && !I_stricmp(a, b); }
bool Label(const itemDef_s *item, const char *key)
{
    if (!Item_IsTextDefType(item) || !item->typeData.textDef) return false;
    const auto *text = item->typeData.textDef;
    if (Named(text->text, key)) return true;
    if (!text->textExpData) return false;
    const auto &exp = text->textExpData->textExp;
    for (int i = 0; exp.rpn && i < exp.numRpn; ++i)
        if (exp.rpn[i].type == 0 && exp.rpn[i].data.constant.dataType == VAL_STRING
            && Named(exp.rpn[i].data.constant.internals.string, key)) return true;
    return false;
}

struct Item
{
    itemDef_s item{};
    textDef_s text{};
    focusItemDef_s focus{};
    listBoxDef_s list{};
    editFieldDef_s edit{};
    multiDef_s multi{};
    GenericEventHandler events[4]{};
    GenericEventScript scripts[4]{};
};
struct Menu
{
    menuDef_t menu{};
    std::list<Item> owned;
    std::vector<itemDef_s *> items;
    GenericEventHandler events[3]{};
    GenericEventScript open{};
};
// Own all mutable windows, text caches, edit cursors and list selection. Only
// immutable SP fonts/materials are borrowed; never load ui_mp over the SP zones.
struct MenuSet { Menu browser, host, password; };
std::list<MenuSet> sets;
struct PatchedMenu { menuDef_t *menu; std::list<Item> owned; std::vector<itemDef_s *> items; };
std::list<PatchedMenu> patched;

void Ungate(itemDef_s &item)
{
    item.dvarTest = item.enableDvar = nullptr;
    item.dvarFlags = 0;
    item.visibleExp = {}; item.forecolorAExp = {};
    item.showBits = 0; item.hideBits = ~0ULL;
    item.rectExpData = nullptr; item.animInfo = nullptr;
    item.window.dynamicFlags[0] = 4;
    item.window.staticFlags &= ~0x100000;
}
void Event(Item &part, int index, const char *name, const char *action)
{
    part.events[index].name = name;
    part.events[index].eventScript = &part.scripts[index];
    part.scripts[index].action = action;
    if (index) part.events[index - 1].next = &part.events[index];
    part.item.onEvent = part.events;
}
Item &Copy(std::list<Item> &storage, const itemDef_s *source, menuDef_t *parent)
{
    storage.emplace_back(); auto &part = storage.back();
    part.item = *source;
    part.item.parent = parent;
    part.item.animInfo = nullptr; part.item.rectExpData = nullptr;
    part.item.window.dynamicFlags[0] = 4;
    if (Item_IsTextDefType(source) && source->typeData.textDef)
    {
        part.text = *source->typeData.textDef;
        part.item.typeData.textDef = &part.text;
        part.text.textRect[0] = {};
        if (source->dataType != 1 && part.text.textTypeData.focusItemDef)
        {
            part.focus = *part.text.textTypeData.focusItemDef;
            part.text.textTypeData.focusItemDef = &part.focus;
        }
    }
    return part;
}
Item &Control(Menu &menu, const itemDef_s *source, const char *name, const char *label,
    float x, float y, float width, float height, int type = 3)
{
    auto &part = Copy(menu.owned, source, &menu.menu);
    auto &item = part.item;
    Ungate(item);
    item.window.name = name; item.window.group = nullptr;
    item.window.rect = item.window.rectClient = {x, y, width, height, 1, 1};
    item.window.style = item.window.border = item.window.ownerDraw = 0;
    item.window.background = nullptr;
    item.ui3dWindowId = -1; item.type = item.dataType = type;
    item.dvar = nullptr; item.onEvent = nullptr;
    item.typeData.textDef = &part.text;
    part.text.text = label; part.text.textExpData = nullptr;
    part.text.textTypeData.focusItemDef = &part.focus;
    part.text.alignment = 0; part.text.textAlignMode = 0;
    part.text.textalignx = 0; part.text.textaligny = 18;
    part.text.textscale = 0.3f;
    for (int c = 0; c < 4; ++c) item.window.foreColor[c] = 1;
    if (type != 1)
    {
        Event(part, 0, "action", "play uin_navigation_click ;");
        Event(part, 1, "onFocus", "play uin_navigation_over ; setcolor forecolor .953 .722 .212 1 ;");
        Event(part, 2, "leaveFocus", "setcolor forecolor 1 1 1 1 ;");
    }
    menu.items.push_back(&item);
    return part;
}
void Field(Menu &menu, const itemDef_s *source, const char *name, const char *label,
    const char *dvar, float y, int maxChars)
{
    Control(menu, source, "field_label", label, 48, y, 184, 28, 1);
    auto &part = Control(menu, source, name, nullptr, 242, y, 350, 28, 5);
    part.item.dvar = dvar;
    part.item.window.border = 1; part.item.window.borderSize = 1;
    for (int i = 0; i < 4; ++i) part.item.window.borderColor[i] = .5f;
    part.focus.focusTypeData.editField = &part.edit;
    part.edit.maxChars = maxChars; part.edit.maxPaintChars = 38;
    part.text.textalignx = 4;
}
void Panel(Menu &menu, const menuDef_t *source, const char *name, const char *caption)
{
    menu.menu = *source;
    menu.menu.window.name = name;
    menu.menu.window.rect = menu.menu.window.rectClient = {0, 0, 640, 480, 4, 4};
    menu.menu.initialRectInfo = menu.menu.window.rect;
    menu.menu.window.border = 0;
    menu.menu.window.style = 0;
    menu.menu.window.dynamicFlags[0] = 0;
    menu.menu.ui3dWindowId = -1; menu.menu.fullScreen = 1;
    menu.menu.cursorItem[0] = -1; menu.menu.onKey = nullptr;
    menu.menu.visibleExp = {}; menu.menu.rectXExp = {}; menu.menu.rectYExp = {};
    menu.menu.showBits = 0; menu.menu.hideBits = ~0ULL;
    menu.menu.openFadingTime = menu.menu.closeFadingTime = 0;
    menu.menu.openSlideDirection = menu.menu.closeSlideDirection = 0;
    menu.menu.fadeTimeCounter = menu.menu.slideTimeCounter = -1;
    menu.open.action = "focusFirst ;";
    const char *events[] = {"onOpen", "onESC", "onClose"};
    for (int i = 0; i < 3; ++i)
    {
        menu.events[i].name = events[i];
        if (i < 2) menu.events[i].next = &menu.events[i + 1];
    }
    menu.events[0].eventScript = &menu.open;
    menu.menu.onEvent = menu.events;
    // Fill the viewport with the co-op background. The mods menu's other
    // layers were sized around its own header, footer and 4:3 center panel.
    auto &background = menu.owned.emplace_back().item;
    background.parent = &menu.menu;
    background.window.name = "directory_background";
    background.window.rect = background.window.rectClient = {0, 0, 640, 480, 4, 4};
    background.window.style = 1;
    background.window.staticFlags = 0x100000;
    background.window.dynamicFlags[0] = 4;
    background.window.backColor[3] = 1.0f;
    background.hideBits = ~0ULL;
    background.ui3dWindowId = -1;
    for (int i = 0; i < source->itemCount; ++i)
    {
        const auto *item = source->items[i];
        if (item->type == 0 && item->window.background
            && Named(Material_GetName(item->window.background), "menu_background_coop_blurred"))
        {
            background.window.background = item->window.background;
            background.window.backColor[0] = background.window.backColor[1] = background.window.backColor[2] = 1.0f;
            break;
        }
    }
    menu.items.push_back(&background);
    const itemDef_s *text = nullptr;
    for (int i = 0; i < source->itemCount; ++i)
        if (source->items[i]->type == 3 && source->items[i]->typeData.textDef)
            text = source->items[i];
    auto &title = Control(menu, text, "directory_title", caption, 32, 24, 576, 32, 1);
    title.text.textscale = .45f; title.text.textaligny = 28;
}
void Finish(Menu &menu)
{
    menu.menu.items = menu.items.data();
    menu.menu.itemCount = int(menu.items.size());
}
bool ValidMap(const char *map)
{
    if (!map || !bo1dir::Token(map, 31))
        return false;
    if (!std::strncmp(map, "zombie_", 7))
        return true;
    // T5Jool: with a mod running, any map the game has can be hosted. Co-op mods list campaign
    // maps in the co-op map picker (CO-OP CAMPAIGN MOD adds cuba, vorkuta, ... to mapsTable.csv),
    // and this check threw them away.
    const char *mod = Dvar_GetString("fs_game");
    return mod && *mod && (DB_FileExists(map, FFD_DEFAULT) || DB_FileExists(map, FFD_MOD_DIR));
}
void ResetLocalSplit()
{
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
    CL_SplitScreenResetSession();
#endif
}
void CancelHostSelection()
{
    Dvar_SetBoolByName("bo1_directory_publish", false);
    configuringHost = choosingMap = startingHost = false;
    runningHostMap.clear();
}
void UpdateHostCustomCaption();
void OpenHost(UiContext *dc)
{
    CancelHostSelection();
    ResetLocalSplit();
    configuringHost = true; hostNotice[0] = 0;
    if (ValidMap(Dvar_GetString("ui_mapname"))) selectedMap = Dvar_GetString("ui_mapname");
    UpdateHostCustomCaption();
    std::snprintf(mapCaption, sizeof(mapCaption), "%s: %s", UI_SafeTranslateString("MENU_MAP"),
        UI_GetMapDisplayName(selectedMap.c_str()));
    Menus_OpenByName(0, dc, hostName);
}
void Back(UiContext *dc, const char *name)
{
    if (Named(name, browserName)) { Directory_CancelJoin(); Directory_CancelRefresh(); }
    if (Named(name, hostName)) { configuringHost = choosingMap = false; }
    Menus_CloseByName(0, dc, name);
}

void PatchEntry(menuDef_t *menu)
{
    const bool root = Named(menu->window.name, "main_online");
    if (!root && !Named(menu->window.name, "menu_xboxlive")) return;
    for (auto &copy : patched)
        if (copy.menu == menu && menu->items == copy.items.data()) return;
    patched.push_back({menu, {}, {}}); auto &copy = patched.back();
    const itemDef_s *enabledStyle[2][2]{};
    for (int i = 0; i < menu->itemCount; ++i)
    {
        auto *source = menu->items[i];
        const bool online = root && Named(source->window.name, "online_button1");
        const bool browser = !root && Label(source, "@MPUI_FIND_MATCH_CAPS");
        const bool host = !root && Label(source, "@MPUI_CUSTOM_MATCH_CAPS");
        if (!online && !browser && !host) { copy.items.push_back(source); continue; }
        if (!root)
        {
            // Keep both stock visibility variants and the separate focus text.
            // Directory actions work in either variant, so use the enabled
            // colors for both. The stock focus scripts show the row backing.
            const bool button = source->type == 3;
            auto *&style = enabledStyle[host][button];
            if (!style) style = source;
            auto &part = Copy(copy.owned, source, menu);
            std::memcpy(part.item.window.foreColor, style->window.foreColor, sizeof(part.item.window.foreColor));
            if (button)
                part.item.window.name = browser ? "directory_zombie_browser" : "directory_zombie_host";
            part.text.text = browser ? "@OPENBLOPS_SERVER_BROWSER" : "@OPENBLOPS_HOST_MATCH";
            part.text.textExpData = nullptr;
            copy.items.push_back(&part.item);
            continue;
        }
        auto &part = Copy(copy.owned, source, menu);
        part.text.text = "@MENU_ONLINE";
        part.text.textExpData = nullptr;
        copy.items.push_back(&part.item);
    }
    if (root)
    {
        // T5Jool: a CUSTOM MAPS row under Solo (online_button2), for the maps that mods ship.
        const itemDef_s *solo = nullptr;
        for (int i = 0; i < menu->itemCount; ++i)
            if (menu->items[i]->type == 3 && Named(menu->items[i]->window.name, "online_button2")
                && menu->items[i]->typeData.textDef) { solo = menu->items[i]; break; }
        if (solo)
        {
            // The stock rows light up through separate items (a bar behind the text) shown by a
            // ui_highlight expression this row has no value for. Copy the bar that sits behind Solo,
            // one row down, and show it from this row's own focus events instead.
            const float soloY = solo->window.rect.y, soloH = solo->window.rect.h;
            const itemDef_s *bar = nullptr;
            for (int i = 0; i < menu->itemCount; ++i)
            {
                const itemDef_s *it = menu->items[i];
                const auto &w = it->window;
                const bool sameRow = std::fabs(w.rect.y - soloY) < soloH * 0.5f && std::fabs(w.rect.h - soloH) < soloH;
                Com_Printf(0, "T5Jool main_online item %d '%s' type %d style %d rect %.0f %.0f %.0f %.0f bg '%s'%s%s%s\n",
                           i, w.name ? w.name : "", it->type, w.style, w.rect.x, w.rect.y, w.rect.w, w.rect.h,
                           w.background ? w.background->info.name : "", it->visibleExp.filename ? " visibleExp" : "",
                           it->rectExpData ? " rectExp" : "", sameRow ? " [Solo row]" : "");
                if (!bar && it != solo && sameRow && (w.background || w.style == 1) && !Item_IsTextDefType(it))
                    bar = it;
            }
            // focus scripts are kept by pointer: string literals, never va()
            struct ExtraRow { const char *name, *hl, *label, *focus, *leave; };
            static const ExtraRow extra[] = {
                {customButtonName, "t5jool_custom_maps_hl", "CUSTOM MAPS",
                 "play uin_navigation_over ; setLocalVarInt ui_highlight 0 ; show t5jool_custom_maps_hl ;", "hide t5jool_custom_maps_hl ;"},
                {lanButtonName, "t5jool_lan_hl", "LAN",
                 "play uin_navigation_over ; setLocalVarInt ui_highlight 0 ; show t5jool_lan_hl ;", "hide t5jool_lan_hl ;"}};
            for (int n = 0; n < 2; ++n)
            {
            const float down = soloH * float(n + 1), downClient = solo->window.rectClient.h * float(n + 1);
            if (bar)
            {
                auto &hl = Copy(copy.owned, bar, menu);
                Ungate(hl.item);
                hl.item.window.name = extra[n].hl;
                hl.item.window.rect.y += down;
                hl.item.window.rectClient.y += down;
                hl.item.onEvent = nullptr;
                hl.item.window.dynamicFlags[0] = 0;   // hidden until the row has the focus
                copy.items.push_back(&hl.item);
            }
            auto &part = Copy(copy.owned, solo, menu);
            auto &row = part.item;
            row.window.name = extra[n].name;
            row.window.rect.y += down;
            row.window.rectClient.y += downClient;
            row.onEvent = nullptr;
            Event(part, 0, "action", "play uin_navigation_click ;");
            if (bar)
            {
                Event(part, 1, "onFocus", extra[n].focus);
                Event(part, 2, "leaveFocus", extra[n].leave);
            }
            else
            {
                // no bar found: tint the text like the code-built menus do
                Event(part, 1, "onFocus", "play uin_navigation_over ; setLocalVarInt ui_highlight 0 ; setcolor forecolor .953 .722 .212 1 ;");
                Event(part, 2, "leaveFocus", "setcolor forecolor 1 1 1 1 ;");
            }
            part.text.text = extra[n].label;
            part.text.textExpData = nullptr;
            copy.items.push_back(&row);
            }
        }
    }
    menu->items = copy.items.data(); menu->itemCount = int(copy.items.size());
}

// --- T5Jool: custom maps of all mods ------------------------------------------------------------
struct CustomMap { std::string mod, map, label; };
std::vector<CustomMap> customMaps;
bool customSplit = false;   // T5Jool: the Custom Maps list was opened from the LAN menu's split-screen row
bool CurrentMod(const std::string &mod);
Menu customMenu;
bool customRegistered = false;
std::string customNotice;
std::list<std::string> customNames;   // item names must outlive va()'s rotating buffers

bool IsMapZone(std::string name)
{
    for (auto &c : name) c = char(std::tolower((unsigned char)c));
    // T5Jool: .kbz too, the packed zones our converter makes (mod.kbz, zombie_tower.kbz)
    const size_t ext = name.size() >= 4 && !name.compare(name.size() - 3, 3, ".ff") ? 3
                     : name.size() >= 5 && !name.compare(name.size() - 4, 4, ".kbz") ? 4 : 0;
    if (!ext) return false;
    name.resize(name.size() - ext);
    if (name == "mod" || !name.compare(0, 3, "mp_") || !name.compare(0, 3, "en_") || name.find(' ') != std::string::npos)
        return false;
    for (const char *suffix : {"_load", "_patch", "_override"})
    {
        const size_t n = std::strlen(suffix);
        if (name.size() > n && !name.compare(name.size() - n, n, suffix)) return false;
    }
    // A zone that patches a stock map (Renaissance: zombie_theater_patch_override) is not a map.
    if (name.find("_patch") != std::string::npos || name.find("_override") != std::string::npos) return false;
    return bo1dir::Token(name, 31);
}
void ScanCustomMaps()
{
    customMaps.clear();
    const char *base = Dvar_GetString("fs_basepath");
    const std::string modsDir = std::string(base && *base ? base : ".") + "/mods";
    DIR *mods = opendir(modsDir.c_str());
    if (!mods) return;
    while (dirent *m = readdir(mods))
    {
        const std::string mod = m->d_name;
        if (mod.empty() || mod[0] == '.' || mod[0] == '_' || !I_stricmp(mod.c_str(), "t5save")) continue;
        DIR *files = opendir((modsDir + "/" + mod).c_str());
        if (!files) continue;
        bool hasMod = false;
        std::vector<std::string> maps;
        while (dirent *f = readdir(files))
        {
            if (!I_stricmp(f->d_name, "mod.ff") || !I_stricmp(f->d_name, "mod.kbz")) hasMod = true;
            else if (IsMapZone(f->d_name))
            {
                const std::string file = f->d_name;
                std::string map = file.substr(0, file.rfind('.'));
                // one entry per map when both its .ff and its .kbz are there
                bool seen = false;
                for (auto &m : maps) if (!I_stricmp(m.c_str(), map.c_str())) seen = true;
                if (!seen) maps.push_back(map);
            }
        }
        closedir(files);
        if (!hasMod) continue;
        // split-screen can only start on the mod already running (a mod change restarts the game)
        if (customSplit && !CurrentMod(mod)) continue;
        for (auto &map : maps)
            customMaps.push_back({mod, map, mod + "  -  " + map});
    }
    closedir(mods);
    std::sort(customMaps.begin(), customMaps.end(),
        [](const CustomMap &a, const CustomMap &b) { return I_stricmp(a.label.c_str(), b.label.c_str()) < 0; });
    if (customMaps.size() > 9) customMaps.resize(9);
}
bool CurrentMod(const std::string &mod)
{
    const char *game = Dvar_GetString("fs_game");
    if (!game || !*game) return false;
    const std::string wanted = "mods/" + mod;
    return !I_stricmp(game, wanted.c_str()) || !I_stricmp(game, mod.c_str());
}
// T5Jool: the running mod's custom maps, for the host menu (LAN and online co-op on a custom map).
std::vector<std::string> HostCustomMaps()
{
    ScanCustomMaps();
    std::vector<std::string> maps;
    for (auto &c : customMaps)
        if (CurrentMod(c.mod))
            maps.push_back(c.map);
    return maps;
}
bool IsHostCustomMap(const std::string &map)
{
    for (auto &m : HostCustomMaps())
        if (!I_stricmp(m.c_str(), map.c_str()))
            return true;
    return false;
}
void UpdateHostCustomCaption()
{
    const auto maps = HostCustomMaps();
    const char *game = Dvar_GetString("fs_game");
    if (maps.empty())
        std::snprintf(customHostCaption, sizeof(customHostCaption), "CUSTOM MAP: %s",
                      game && *game ? "none in this mod" : "choose a mod in the launcher first");
    else
        std::snprintf(customHostCaption, sizeof(customHostCaption), "CUSTOM MAP: %s  (%u in this mod, press to change)",
                      IsHostCustomMap(selectedMap) ? selectedMap.c_str() : "-", unsigned(maps.size()));
}
void CycleHostCustomMap()
{
    const auto maps = HostCustomMaps();
    if (maps.empty()) { UpdateHostCustomCaption(); return; }
    size_t next = 0;
    for (size_t i = 0; i < maps.size(); ++i)
        if (!I_stricmp(maps[i].c_str(), selectedMap.c_str())) { next = (i + 1) % maps.size(); break; }
    selectedMap = maps[next];
    std::snprintf(mapCaption, sizeof(mapCaption), "%s: %s", UI_SafeTranslateString("MENU_MAP"), selectedMap.c_str());
    hostNotice[0] = 0;
    UpdateHostCustomCaption();
}

void LaunchCustomMap(const CustomMap &entry)
{
    Com_Printf(0, "T5Jool custom maps: '%s' of mod '%s' (running mod '%s')\n", entry.map.c_str(), entry.mod.c_str(),
               Dvar_GetString("fs_game"));
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
    if (customSplit && CurrentMod(entry.mod))
    {
        // T5Jool: two players on this screen, on the running mod's map
        customSplit = false;
        Menus_CloseAll(0, &UI_GetInfo(0)->uiDC);
        CancelHostSelection();
        CL_SplitScreenResetSession();
        if (!CL_SplitScreenStartMap(entry.map.c_str()))
            Com_Printf(0, "T5Jool custom maps: split-screen cannot start '%s'\n", entry.map.c_str());
        return;
    }
#endif
    if (CurrentMod(entry.mod))
    {
        // as Solo does: a local, non-online Zombies game owned by this controller
        Menus_CloseAll(0, &UI_GetInfo(0)->uiDC);
        ResetLocalSplit();
        CancelHostSelection();
        Dvar_SetBoolByName("onlinegame", false); Dvar_SetBoolByName("systemlink", false);
        Dvar_SetStringByName("g_gametype", "zom");
        Cbuf_AddText(0, va("setclientbeingusedandprimaryandactive\nwait; wait; devmap %s\n", entry.map.c_str()));
        return;
    }
    // Another mod: the engine cannot swap its mod in place. Ask the launcher to restart the game with that
    // mod on that map (LauncherActivity reads this file when the game closes), then close.
    const char *home = Dvar_GetString("fs_homepath");
    const std::string path = std::string(home && *home ? home : ".") + "/t5jool_launch.txt";
    if (FILE *f = std::fopen(path.c_str(), "w"))
    {
        std::fprintf(f, "%s\n%s\n", entry.mod.c_str(), entry.map.c_str());
        std::fclose(f);
        Com_Printf(0, "T5Jool custom maps: asked the launcher for it in %s, closing\n", path.c_str());
        Cbuf_AddText(0, "quit\n");
    }
    else
        Com_Printf(0, "T5Jool custom maps: cannot write %s\n", path.c_str());
}
} // namespace

// T5Jool: whether a code-built menu is in the UI's list. The list is rebuilt when the menus reload (back to the
// main menu after a map), so a "registered once" flag left CUSTOM MAPS and LAN pointing at nothing: the rows
// did nothing after the first game.
static bool T5_MenuListed(UiContext *dc, const menuDef_t *m)
{
    for (int i = 0; i < dc->menuCount; ++i)
        if (dc->Menus[i] == m)
            return true;
    return false;
}

void T5_CustomMapsOpen(UiContext *dc)
{
    if (!dc) return;
    auto *source = Menus_FindByName(dc, "mods_menu");
    if (!source) return;
    const itemDef_s *text = nullptr;
    for (int i = 0; i < source->itemCount; ++i)
        if (source->items[i]->type == 3 && source->items[i]->typeData.textDef) text = source->items[i];
    if (!text) return;
    customRegistered = T5_MenuListed(dc, &customMenu.menu);
    if (!customRegistered && dc->menuCount + 1 > int(sizeof(dc->Menus) / sizeof(dc->Menus[0]))) return;
    ScanCustomMaps();
    customMenu.owned.clear(); customMenu.items.clear(); customNames.clear();
    Panel(customMenu, source, customMenuName, customSplit ? "SPLIT-SCREEN: CUSTOM MAP" : "CUSTOM MAPS");
    if (customMaps.empty())
    {
        customNotice = customSplit
            ? "Start the mod first (Mods menu), then come back here: split-screen uses the maps of the mod that is running."
            : "No custom maps found. Put a map's mod in mods/<name>/ (mod.ff and the map's .ff).";
        Control(customMenu, text, "t5jool_custom_notice", customNotice.c_str(), 48, 96, 544, 56, 1)
            .item.window.staticFlags |= 0x800000;
    }
    for (size_t i = 0; i < customMaps.size(); ++i)
    {
        customNames.push_back("t5jool_map_" + std::to_string(i));
        Control(customMenu, text, customNames.back().c_str(), customMaps[i].label.c_str(), 48, 96 + float(i) * 34, 544, 28);
    }
    Control(customMenu, text, "directory_back", "@MENU_BACK", 500, 434, 108, 28);
    customMenu.open.action = customMaps.empty() ? "setFocus directory_back ;" : "setFocus t5jool_map_0 ;";
    Finish(customMenu);
    if (!customRegistered)
    {
        dc->Menus[dc->menuCount++] = &customMenu.menu;
        customRegistered = true;
    }
    Menus_OpenByName(0, dc, customMenuName);
}

// --- T5Jool: LAN menu: host or find a game on the local network ------------------------------------
namespace
{
Menu lanMenu;
bool lanRegistered = false;
}
bool Directory_ZombiesLanMode() { return lanMode; }
void T5_LanMenuOpen(UiContext *dc)
{
    if (!dc) return;
    auto *source = Menus_FindByName(dc, "mods_menu");
    if (!source) return;
    const itemDef_s *text = nullptr;
    for (int i = 0; i < source->itemCount; ++i)
        if (source->items[i]->type == 3 && source->items[i]->typeData.textDef) text = source->items[i];
    if (!text) return;
    lanRegistered = T5_MenuListed(dc, &lanMenu.menu);
    if (!lanRegistered && dc->menuCount + 1 > int(sizeof(dc->Menus) / sizeof(dc->Menus[0]))) return;
    lanMenu.owned.clear(); lanMenu.items.clear();
    Panel(lanMenu, source, lanMenuName, "LAN");
    Control(lanMenu, text, "t5jool_lan_host", "HOST A LAN GAME", 48, 96, 544, 28);
    Control(lanMenu, text, "t5jool_lan_find", "FIND LAN GAMES", 48, 130, 544, 28);
    const bool split = !std::strcmp(Dvar_GetString("bo1_splitscreen"), "1");
    const char *game = Dvar_GetString("fs_game");
    const bool splitCustom = split && game && *game;
    if (split)
        Control(lanMenu, text, "t5jool_lan_split", "SPLIT-SCREEN (2 CONTROLLERS)", 48, 164, 544, 28);
    if (splitCustom)
        Control(lanMenu, text, "t5jool_lan_split_custom", "SPLIT-SCREEN ON A CUSTOM MAP", 48, 198, 544, 28);
    Control(lanMenu, text, "t5jool_lan_notice",
            split ? "LAN: friends on the same Wi-Fi or hotspot, same T5Jool version. Split-screen: two players on this screen."
                  : "Play with friends on the same Wi-Fi or hotspot, no internet needed. Everyone needs the same T5Jool version.",
            48, splitCustom ? 248 : split ? 214 : 180, 544, 56, 1).item.window.staticFlags |= 0x800000;
    Control(lanMenu, text, "directory_back", "@MENU_BACK", 500, 434, 108, 28);
    lanMenu.open.action = "setFocus t5jool_lan_host ;";
    Finish(lanMenu);
    if (!lanRegistered)
    {
        dc->Menus[dc->menuCount++] = &lanMenu.menu;
        lanRegistered = true;
    }
    Menus_OpenByName(0, dc, lanMenuName);
}

bool Directory_ZombiesPrepareMenus(UiContext *dc)
{
    if (!dc) return false;
    if (Menus_FindByName(dc, browserName) && Menus_FindByName(dc, hostName)
        && Menus_FindByName(dc, passwordName)) return true;
    auto *source = Menus_FindByName(dc, "mods_menu");
    if (!source || dc->menuCount + 3 > int(sizeof(dc->Menus) / sizeof(dc->Menus[0]))) return false;
    const itemDef_s *text = nullptr, *list = nullptr;
    for (int i = 0; i < source->itemCount; ++i)
    {
        auto *item = source->items[i];
        if (item->type == 3 && item->typeData.textDef) text = item;
        if (item->type == 4 && item->typeData.textDef) list = item;
    }
    if (!text || !list) return false;
    _Dvar_RegisterString("g_password", "", 0, "Server password");
    _Dvar_RegisterString("password", "", 2, "Password for joining a server");
    _Dvar_RegisterInt("bo1_zombie_maxplayers", 4, 1, 4, 1, "Maximum Zombies co-op players");
    sets.emplace_back(); auto &set = sets.back();

    Panel(set.browser, source, browserName, "@OPENBLOPS_ZOMBIES_BROWSER");
    Control(set.browser, text, "directory_counts", browserCounts, 32, 65, 576, 24, 1);
    // Native feeder 2 supplies sorting, selection and the validated directory
    // rows, exactly as in MP. SP uses text for password/type columns.
    Control(set.browser, text, "header_password", "@MENU_PASSWORD", 32, 96, 76, 24, 1);
    auto &serverHeader = Control(set.browser, text, "header_server", "@PLATFORM_SERVER_NAME_CAPS", 114, 96, 220, 24);
    serverHeader.scripts[0].action = "uiScript ServerSort 3 ;";
    auto &mapHeader = Control(set.browser, text, "header_map", "@MENU_MAP", 338, 96, 172, 24);
    mapHeader.scripts[0].action = "uiScript ServerSort 4 ;";
    auto &playersHeader = Control(set.browser, text, "header_players", "@MENU_PLAYERS", 514, 96, 90, 24);
    playersHeader.scripts[0].action = "uiScript ServerSort 5 ;";
    auto &servers = Control(set.browser, list, "browser", nullptr, 32, 124, 576, 242, 4);
    servers.list = *list->typeData.textDef->textTypeData.focusItemDef->focusTypeData.listBox;
    servers.focus.focusTypeData.listBox = &servers.list;
    servers.list.special = 2; servers.list.numColumns = 6;
    servers.list.elementHeight = 22; servers.list.elementWidth = 576;
    servers.list.cursorPos[0] = servers.list.startPos[0] = servers.list.endPos[0] = 0;
    servers.list.rows = nullptr; servers.list.rowCount = servers.list.maxRows = 0;
    servers.list.notselectable = 0; servers.list.noScrollBars = 0;
    const float x[] = {0, 0, 0, 82, 306, 482}, width[] = {0, 0, 78, 220, 172, 90};
    for (int i = 0; i < 6; ++i)
    {
        servers.list.columnInfo[i] = {};
        servers.list.columnInfo[i].maxChars = i == 3 ? 48 : 32;
        servers.list.columnInfo[i].rect = {x[i], 0, width[i], 22, 0, 0};
    }
    Event(servers, 3, "doubleClick", "uiScript JoinServer ;");
    Control(set.browser, text, "directory_status", browserStatus, 32, 374, 576, 50, 1).item.window.staticFlags |= 0x800000;
#ifdef KISAK_NX
    Control(set.browser, text, "directory_refresh", "@OPENBLOPS_ZOMBIE_REFRESH", 32, 434, 150, 28);
    Control(set.browser, text, "directory_join", "@OPENBLOPS_ZOMBIE_JOIN", 224, 434, 170, 28);
#else
    Control(set.browser, text, "directory_refresh", "@MENU_REFRESH", 32, 434, 150, 28);
    Control(set.browser, text, "directory_join", "@MENU_JOIN_SERVER_CAPS", 224, 434, 170, 28);
#endif
    Control(set.browser, text, "directory_back", "@MENU_BACK", 500, 434, 108, 28);
    set.browser.open.action = "setDvar ui_netSource 0 ; setDvar ui_serverBrowserMenu server_browser_unranked ; "
        "setDvar ui_browserGameMode 0 ; setDvar ui_browserMap 0 ; setDvar ui_joinGametype 0 ; "
        "setDvar ui_browserShowEmpty 1 ; setDvar ui_browserShowFull 1 ; setDvar ui_browserShowPassword -1 ; "
        "uiScript PopulateServers ; setFocus browser ;";
    Finish(set.browser);

    Panel(set.host, source, hostName, "@OPENBLOPS_HOST_ZOMBIES");
    Control(set.host, text, "directory_map", mapCaption, 48, 92, 544, 28, 1);
    Control(set.host, text, "directory_change_map", "@OPENBLOPS_CHANGE_MAP", 48, 130, 544, 28);
    // T5Jool: custom maps of the mod the game runs with (both players start with that mod in the launcher)
    Control(set.host, text, "t5jool_host_custom", customHostCaption, 48, 158, 544, 26);
    Field(set.host, text, "directory_server_name", "@PLATFORM_SERVER_NAME_CAPS", "bo1_directory_name", 186, 48);
    Field(set.host, text, "directory_host_password", "@MENU_PASSWORD", "g_password", 226, 32);
    Control(set.host, text, "limit_label", "@MENU_MAXIMUM_PLAYERS", 48, 266, 184, 28, 1);
    auto &limit = Control(set.host, text, "directory_maxplayers", nullptr, 242, 266, 350, 28, 10);
    limit.item.dvar = "bo1_zombie_maxplayers"; limit.focus.focusTypeData.multi = &limit.multi;
    limit.multi.count = 4;
    static const char *values[] = {"1", "2", "3", "4"};
    for (int i = 0; i < 4; ++i) { limit.multi.dvarList[i] = values[i]; limit.multi.dvarValue[i] = float(i + 1); }
    Control(set.host, text, "directory_host_notice", hostNotice, 48, 322, 544, 56, 1).item.window.staticFlags |= 0x800000;
    Control(set.host, text, "directory_start", "@MPUI_START_MATCH_CAPS", 48, 434, 200, 28);
    Control(set.host, text, "directory_back", "@MENU_BACK", 500, 434, 108, 28);
#ifdef KISAK_NX
    // A controller needs a focused item to act on (Directory_HandleControllerKey).
    set.host.open.action = "setFocus directory_change_map ;";
#endif
    Finish(set.host);

    Panel(set.password, source, passwordName, "@OPENBLOPS_SERVER_PASSWORD");
    set.password.menu.fullScreen = 0;
    Field(set.password, text, "directory_join_password", "@MENU_PASSWORD", "ui_directory_joinPassword", 200, 32);
    Event(set.password.owned.back(), 3, "onAccept", "uiScript JoinServer ;");
    Control(set.password, text, "directory_password_accept", "@MENU_JOIN_SERVER_CAPS", 242, 270, 150, 28);
    Control(set.password, text, "directory_password_cancel", "@MENU_CANCEL_CAPS", 442, 270, 150, 28);
    set.password.open.action = "setFocus directory_join_password ;";
    Finish(set.password);
    for (auto *menu : {&set.browser.menu, &set.host.menu, &set.password.menu}) dc->Menus[dc->menuCount++] = menu;
    return true;
}

// T5Jool: the Campaign pause menu has no SAVE AND QUIT here (it needs a signed-in storage device),
// but checkpoints are kept on disk and RESUME GAME continues from the last one. Say so on QUIT.
// The menu asset is shared with Zombies maps: the original label is restored there.
namespace
{
struct QuitLabel { itemDef_s *item; const char *text; textExp_s *exp; };
std::vector<QuitLabel> quitLabels;
void PatchCampaignQuit(menuDef_t *menu)
{
    if (!Named(menu->window.name, "pausedmenu")) return;
    const bool campaign = !Com_IsMenuLevel(nullptr) && !Com_IsZombieMap(Dvar_GetString("mapname"));
    for (auto &q : quitLabels)
        if (!campaign) { q.item->typeData.textDef->text = q.text; q.item->typeData.textDef->textExpData = q.exp; }
    if (!campaign) { quitLabels.clear(); return; }
    for (int i = 0; i < menu->itemCount; ++i)
    {
        itemDef_s *item = menu->items[i];
        if (!Item_IsTextDefType(item) || !item->typeData.textDef || !item->typeData.textDef->text) continue;
        const char *raw = item->typeData.textDef->text;
        const char *shown = raw[0] == '@' ? UI_SafeTranslateString(raw + 1) : raw;
        if (!shown || I_stricmp(shown, "QUIT")) continue;
        bool known = false;
        for (auto &q : quitLabels) known = known || q.item == item;
        if (!known) quitLabels.push_back({item, raw, item->typeData.textDef->textExpData});
        item->typeData.textDef->text = "QUIT (SAVED AT LAST CHECKPOINT)";
        item->typeData.textDef->textExpData = nullptr;
        Com_Printf(14, "T5Jool pause menu: QUIT item %d ('%s') relabelled\n", i, raw);
    }
    static bool listed = false;
    if (quitLabels.empty() && !listed)
    {
        // no QUIT found: list the labels once, so a log shows what the menu calls it
        listed = true;
        for (int i = 0; i < menu->itemCount; ++i)
        {
            const itemDef_s *item = menu->items[i];
            if (Item_IsTextDefType(item) && item->typeData.textDef)
                Com_Printf(14, "T5Jool pause menu item %d '%s' text '%s'%s\n", i, item->window.name ? item->window.name : "",
                           item->typeData.textDef->text ? item->typeData.textDef->text : "",
                           item->typeData.textDef->textExpData ? " (expression)" : "");
        }
    }
}
}

void Directory_MenuOpening(int localClientNum, UiContext *dc, menuDef_t *menu)
{
    if (localClientNum || !menu) return;
    PatchEntry(menu);
    PatchCampaignQuit(menu);
    if (Named(menu->window.name, "main_online") || Named(menu->window.name, "menu_xboxlive"))
        Directory_ZombiesPrepareMenus(dc);
    if (Named(menu->window.name, "main_online") && !startingHost)
    {
        configuringHost = choosingMap = false;
        Dvar_SetBoolByName("bo1_directory_publish", false);
    }
}

bool Directory_HandleMenuEvent(int localClientNum, UiContext *dc, itemDef_s *item, const char *event)
{
    if (localClientNum || !item || !item->parent) return false;
    const char *menu = item->parent->window.name;
    const bool action = Named(event, "action");
    // Native lifecycle events use a temporary item with only parent/onEvent
    // initialized. Its window and control fields must not be inspected.
    const char *name = action ? item->window.name : nullptr;
    if (Named(menu, passwordName))
    {
        if ((action && Named(name, "directory_password_accept"))
            || (Named(event, "onAccept") && Named(item->dvar, "ui_directory_joinPassword")))
            return Directory_AcceptJoinPassword();
        if (Named(event, "onClose")) Directory_CancelJoinPassword();
        if (Named(event, "onESC") || (action && Named(name, "directory_password_cancel")))
        {
            Directory_CancelJoinPassword(); Menus_CloseByName(0, dc, passwordName); return true;
        }
    }
    if (Named(menu, "levels_zombie") && choosingMap && Named(event, "onESC"))
    {
        choosingMap = false;
        Menus_CloseAll(0, dc); configuringHost = true;
        Menus_OpenByName(0, dc, hostName); return true;
    }
    if ((Named(menu, browserName) || Named(menu, hostName))
        && (Named(event, "onESC") || (action && Named(name, "directory_back"))))
    {
        Back(dc, menu); return true;
    }
    if (Named(menu, customMenuName) && (Named(event, "onESC") || (action && Named(name, "directory_back"))))
    {
        customSplit = false;
        Menus_CloseByName(0, dc, customMenuName); return true;
    }
    if (Named(menu, lanMenuName) && (Named(event, "onESC") || (action && Named(name, "directory_back"))))
    {
        Menus_CloseByName(0, dc, lanMenuName); return true;
    }
    if (!action) return false;
    if (Named(menu, "main_online") && Named(name, customButtonName)) { customSplit = false; T5_CustomMapsOpen(dc); return true; }
    if (Named(menu, "main_online") && Named(name, lanButtonName)) { T5_LanMenuOpen(dc); return true; }
    if (Named(menu, lanMenuName) && Named(name, "t5jool_lan_host"))
    {
        lanMode = true;
        Menus_CloseByName(0, dc, lanMenuName);
        OpenHost(dc); return true;
    }
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
    if (Named(menu, lanMenuName) && Named(name, "t5jool_lan_split_custom"))
    {
        CancelHostSelection();
        Menus_CloseByName(0, dc, lanMenuName);
        customSplit = true;
        T5_CustomMapsOpen(dc);
        return true;
    }
    if (Named(menu, lanMenuName) && Named(name, "t5jool_lan_split"))
    {
        CancelHostSelection();
        UI_SplitScreenBeginZombie(dc, item);
        return true;
    }
#endif
    if (Named(menu, lanMenuName) && Named(name, "t5jool_lan_find"))
    {
        lanMode = true;
        ResetLocalSplit(); CancelHostSelection();
        Menus_CloseByName(0, dc, lanMenuName);
        Dvar_SetBoolByName("bo1_directory_enabled", true);
        if (Directory_ZombiesPrepareMenus(dc)) Menus_OpenByName(0, dc, browserName);
        return true;
    }
    if (Named(menu, customMenuName) && name && !std::strncmp(name, "t5jool_map_", 11))
    {
        const int index = std::atoi(name + 11);
        if (index >= 0 && index < int(customMaps.size())) LaunchCustomMap(customMaps[index]);
        return true;
    }
    if (Named(menu, "main_online")) CancelHostSelection();
    if (Named(menu, "main_online") && Named(name, "online_button1"))
    {
        lanMode = false;
        ResetLocalSplit();
        Dvar_SetBoolByName("bo1_directory_publish", false);
        Dvar_SetBoolByName("onlinegame", false); Dvar_SetBoolByName("systemlink", false);
        Dvar_SetStringByName("ui_gametype", "zom");
        Item_RunScript(0, dc, item, "play uin_navigation_click ; setDvar menu_parent_3d_tv_name main_online ; setDvar next_menu_name menu_xboxlive ; open blackout_3d_tv ;");
        return true;
    }
    if (Named(name, "directory_zombie_browser"))
    {
        lanMode = false;
        ResetLocalSplit(); CancelHostSelection();
        Dvar_SetBoolByName("bo1_directory_enabled", true);
        if (Directory_ZombiesPrepareMenus(dc)) Menus_OpenByName(0, dc, browserName);
        return true;
    }
    if (Named(name, "directory_zombie_host")) { lanMode = false; OpenHost(dc); return true; }
    if (Named(menu, browserName))
    {
        if (Named(name, "directory_refresh")) { UI_StartServerRefresh(0, dc->contextIndex, 1); return true; }
        if (Named(name, "directory_join")) { UI_RunMenuScript_JoinServer(0, dc->contextIndex); return true; }
    }
    if (Named(menu, hostName))
    {
        if (Named(name, "directory_start")) return Directory_StartHostMatch();
        if (Named(name, "t5jool_host_custom")) { CycleHostCustomMap(); return true; }
        if (Named(name, "directory_change_map"))
        {
            choosingMap = true;
            Dvar_SetBoolByName("onlinegame", false); Dvar_SetBoolByName("systemlink", false);
            Item_RunScript(0, dc, item, "setDvar menu_parent_3d_tv_name main_online ; setDvar next_menu_name levels_zombie ; open blackout_3d_tv ;");
            return true;
        }
    }
    return false;
}

bool Directory_StartZombieMapNotify(int localClientNum, const char *notify)
{
    if (localClientNum || !choosingMap || !Named(notify, "startlevel 0")) return false;
    const std::string map = Dvar_GetString("ui_load_level");
    choosingMap = false;
    if (ValidMap(map.c_str()))
    {
        selectedMap = map;
        std::snprintf(mapCaption, sizeof(mapCaption), "%s: %s", UI_SafeTranslateString("MENU_MAP"),
            UI_GetMapDisplayName(selectedMap.c_str()));
        hostNotice[0] = 0;
    }
    else
        I_strncpyz(hostNotice, UI_SafeTranslateString("OPENBLOPS_ZOMBIES_MAP_HINT"), sizeof(hostNotice));
    // Complete native picker callbacks first; none may re-enable solo mode
    // after the co-op launch has selected its four-client memory allocation.
    auto *dc = &UI_GetInfo(0)->uiDC;
    Menus_CloseAll(0, dc); configuringHost = true;
    Menus_OpenByName(0, dc, hostName);
    return true;
}
void Directory_ApplyHostPlayerLimit(const char *, bool)
{
    const int capacity = std::clamp(Dvar_GetInt("bo1_zombie_maxplayers"), 1, 4);
    Dvar_SetIntByName("sv_maxclients", capacity);
    Dvar_SetIntByName("party_maxplayers", capacity);
}
bool Directory_StartHostMatch()
{
    if (!configuringHost || !(ValidMap(selectedMap.c_str()) || IsHostCustomMap(selectedMap))) return false;
    const std::string map = selectedMap, name = Dvar_GetString("bo1_directory_name"), password = Dvar_GetString("g_password");
    startingHost = true;
    Menus_CloseAll(0, &UI_GetInfo(0)->uiDC);
    ResetLocalSplit();
    Dvar_SetStringByName("bo1_directory_name", const_cast<char *>(name.c_str()));
    Dvar_SetStringByName("sv_hostname", const_cast<char *>(name.empty() ? "OpenBLOPS Zombies" : name.c_str()));
    Dvar_SetStringByName("g_password", const_cast<char *>(password.c_str()));
    Dvar_SetBoolByName("onlinegame", false); Dvar_SetBoolByName("systemlink", true);
    for (const char *flag : {"splitscreen", "xblive_privatematch", "xblive_rankedmatch", "xblive_wagermatch", "xblive_basictraining", "xblive_theater", "playlist_enabled", "arcademode"})
        Dvar_SetBoolByName(flag, false);
    Directory_ApplyHostPlayerLimit("zom", true);
    Dvar_SetStringByName("g_gametype", "zom");
    Dvar_SetBoolByName("bo1_directory_enabled", true);
    Dvar_SetBoolByName("bo1_directory_publish", true);
    runningHostMap = map; configuringHost = false;
    Cbuf_AddText(0, va("setclientbeingusedandprimaryandactive\nwait; wait; map %s\n", map.c_str()));
    Com_Printf(14, "Directory host: starting public Zombies on %s\n", map.c_str());
    return true;
}
void Directory_FrontendFrame()
{
    if (startingHost && Com_IsMenuLevel(nullptr)) return;
    if (startingHost && runningHostMap == Dvar_GetString("mapname")) startingHost = false;
    if (!runningHostMap.empty() && !startingHost
        && (!com_sv_running->current.enabled || Com_IsMenuLevel(nullptr)))
    {
        Dvar_SetBoolByName("bo1_directory_publish", false); runningHostMap.clear();
    }
    std::snprintf(browserStatus, sizeof(browserStatus), "%s", Directory_Status());
    int players = 0;
    for (int i = 0; i < cls.numunrankedservers; ++i) players += cls.unrankedServers[i].clients;
    std::snprintf(browserCounts, sizeof(browserCounts), UI_SafeTranslateString("OPENBLOPS_BROWSER_COUNTS"),
        players, cls.numunrankedservers);
}
#endif
