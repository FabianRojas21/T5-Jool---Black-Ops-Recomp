#include "directory_engine.h"
#if defined(OPENBLOPS_NO_STEAM_AUTH)
#include "directory_client.h"
#include <atomic>
#include <chrono>
#include <client/cl_main.h>
#include <cgame/cg_main.h>
#include <client/client.h>
#include <client/splitscreen.h>
#include <client_mp/cl_main_mp.h>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <qcommon/cmd.h>
#include <qcommon/common.h>
#include <qcommon/net_chan_mp.h>
#include <server_mp/sv_init_mp.h>
#include <server_mp/sv_main_mp.h>
#include <stringed/stringed_hooks.h>
#include <ui/ui_feeders.h>
#include <ui/keycodes.h>
#include <ui/ui_main.h>
#include <ui/ui_server.h>
#include <ui/ui_shared.h>
#include <ui/ui_utils.h>
#include <ui_mp/ui_main_mp.h>
#include <universal/dvar.h>
#include <win32/win_net.h>
#ifdef KISAK_NX
#include <switch.h>
#include <ui/ui_keyboard.h>
#else
#include <wincrypt.h>
#endif
#ifndef BO1_DIRECTORY_DEFAULT
#define BO1_DIRECTORY_DEFAULT ""
#endif
#ifdef T5_POSIX
#include <t5jool_version.h>
#endif
#ifndef T5JOOL_DIRECTORY
#define T5JOOL_DIRECTORY ""
#endif
namespace
{
using namespace bo1dir;
#ifdef KISAK_SP
constexpr GameMode gameMode = GameMode::Zombies;
#else
constexpr GameMode gameMode = GameMode::Multiplayer;
#endif
// T5Jool: up to two directories (bo1_directory, bo1_directory2). Both are
// queried and their lists merged; a published match goes to both.
constexpr int kDirs = 2;
std::unique_ptr<Client> dirClients[kDirs];
const dvar_t *enabled, *publish, *address, *address2, *cohort, *relay, *forceRelay, *publicName;
std::string selectedAddress, selectedAddress2, selectedCohort, lastStatus, shownStatus;
std::string lastClientStatus[kDirs];
// Merged browser rows: (directory, row in that directory).
struct RowRef
{
    int dir;
    size_t row;
};
std::vector<RowRef> merged;
uint64_t mergedFrom = ~0ull;
// T5Jool: games on the local network. The browser broadcasts a query on the
// game ports; a host answers with the same JSON it sends to the directories.
// LAN rows are listed first (merged dir index kLan) and joined directly.
constexpr int kLan = kDirs;
constexpr unsigned short kLanPortFirst = 3074, kLanPorts = 10;
constexpr int kLanQueryBursts = 5;
constexpr uint64_t kLanQueryIntervalMs = 250;
constexpr uint64_t kLanSearchDurationMs = 2500;
struct LanGame
{
    Row row;
    Endpoint address;
    int ping = -1;
};
std::vector<LanGame> lanGames;
unsigned lanRevision = 0;
uint64_t lanQueryAt = 0;
int lanQueriesSent = 0;
bool lanSearching = false;
bool PrivateAddress(const Endpoint &e)
{
    const auto &a = e.ip;
    return a[0] == 10 || (a[0] == 172 && (a[1] & 0xF0) == 16) || (a[0] == 192 && a[1] == 168) ||
           (a[0] == 169 && a[1] == 254) || a[0] == 127;
}
bool AnyClient()
{
    for (auto &c : dirClients)
        if (c)
            return true;
    return false;
}
bool AnyRefreshing()
{
    if (lanSearching)
        return true;
    for (auto &c : dirClients)
        if (c && c->Refreshing())
            return true;
    return false;
}
uint64_t RevisionSum()
{
    uint64_t r = 0;
    for (int i = 0; i < kDirs; ++i)
        r |= uint64_t(dirClients[i] ? dirClients[i]->Revision() + 1u : 0u) << (32 * i);
    // the LAN menu's list differs from the online one: switching rebuilds the rows
    return r ^ (uint64_t(lanRevision) * 0x9E3779B97F4A7C15ull) ^ (Directory_ZombiesLanMode() ? 0x5A5A5A5A00000001ull : 0);
}
bool SameMatch(const Row &a, const Row &b)
{
    return a.name == b.name && a.map == b.map && a.gametype == b.gametype && a.mod == b.mod &&
           a.players == b.players && a.capacity == b.capacity && a.password == b.password;
}
// Our own directory first. A T5Jool host is listed on both, so a row of the
// other directory that matches one of ours (one for one) is shown once.
void Merge()
{
    const bool lanOnly = Directory_ZombiesLanMode();
    const uint64_t rev = RevisionSum();
    if (rev == mergedFrom)
        return;
    mergedFrom = rev;
    merged.clear();
    for (size_t i = 0; i < lanGames.size(); ++i)
        merged.push_back({kLan, i});
    if (lanOnly)
        return;   // the LAN menu lists the local network only
    auto onLan = [](const Row &r) {
        for (const auto &g : lanGames)
            if (SameMatch(g.row, r))
                return true;
        return false;
    };
    std::vector<bool> used;
    if (dirClients[1])
    {
        used.assign(dirClients[1]->Rows().size(), false);
        for (size_t i = 0; i < dirClients[1]->Rows().size(); ++i)
            if (!onLan(dirClients[1]->Rows()[i]))
                merged.push_back({1, i});
    }
    if (dirClients[0])
        for (size_t i = 0; i < dirClients[0]->Rows().size(); ++i)
        {
            const Row &r = dirClients[0]->Rows()[i];
            bool dup = false;
            for (size_t k = 0; k < used.size() && !dup; ++k)
                if (!used[k] && SameMatch(dirClients[1]->Rows()[k], r))
                    used[k] = dup = true;
            if (!dup && !onLan(r))
                merged.push_back({0, i});
        }
}
const Row &MergedRow(size_t i)
{
    if (merged[i].dir == kLan)
        return lanGames[merged[i].row].row;
    return dirClients[merged[i].dir]->Rows()[merged[i].row];
}
// T5Jool: the rows the server list shows, by identity. The merged list is rebuilt whenever a directory
// page or a LAN answer arrives, so its order can change between drawing the list and pressing Join: the
// shown index then picked another game. Join and the password prompt map the shown row back by this key.
std::vector<std::string> shownKeys;
size_t MergedCount();
std::string MergedKey(size_t i)
{
    if (merged[i].dir == kLan)
        return "lan:" + lanGames[merged[i].row].address.Text();
    return std::to_string(merged[i].dir) + ":" + MergedRow(i).id;
}
// The merged index of the row shown at `index`, or -1 when that game is no longer listed.
int ShownToMerged(int index)
{
    const size_t count = MergedCount();
    if (index < 0 || (size_t)index >= shownKeys.size())
        return -1;
    for (size_t i = 0; i < count; ++i)
        if (MergedKey(i) == shownKeys[index])
            return (int)i;
    return -1;
}
size_t MergedCount()
{
    Merge();
    return merged.size();
}
std::string passwordJoinId;
unsigned passwordJoinGeneration = 0;
uint64_t lastRevision = ~0ull;
unsigned lastGeneration = 0;
std::atomic<unsigned> generation{1};
std::atomic<uint64_t> pinnedDirectory{0}, pinnedDirectory2{0};
uint64_t Packed(Endpoint e)
{
    return (uint64_t(e.ip[0]) << 40) | (uint64_t(e.ip[1]) << 32) | (uint64_t(e.ip[2]) << 24) |
           (uint64_t(e.ip[3]) << 16) | e.port;
}
struct Packet
{
    Endpoint from;
    std::string bytes;
    unsigned generation;
};
std::mutex inboxMutex;
std::deque<Packet> inbox;
std::deque<std::string> connectionNotices;
bool browserRequested = false;
bool frameRunning = false;
std::string lastHostSummary;
uint64_t browserRequestedAt = 0;
cmd_function_s browserCommand, cancelCommand, statusCommand;
uint64_t Now();
void OpenBrowser()
{
    browserRequested = true;
    browserRequestedAt = Now();
}
void Cancel()
{
    Directory_CancelJoin();
    Directory_CancelRefresh();
}
void PrintStatus()
{
    Com_Printf(14, "Directory: %s\n", Directory_Status());
    Com_Printf(14, "Directory state: enabled=%d publish=%d server=%d state=%d map='%s' source=%d rows=%d\n",
               enabled ? enabled->current.enabled : 0, publish ? publish->current.enabled : 0,
               com_sv_running->current.enabled, (int)sv.state, Dvar_GetString("mapname"),
               Dvar_GetInt("ui_netSource"), (int)MergedCount());
    for (int i = 0; i < kDirs; ++i)
        if (dirClients[i])
            Com_Printf(14, "Directory %d: %s rows=%d (%s)\n", i + 1, i ? selectedAddress2.c_str() : "community",
                       (int)dirClients[i]->Rows().size(), dirClients[i]->Status().c_str());
}
uint64_t Now()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
netadr_t Native(Endpoint e)
{
    netadr_t n{};
    n.type = NA_IP;
    std::memcpy(n.ip, e.ip.data(), 4);
    n.port = BigShort(e.port);
    n.addrHandleIndex = -1;
    return n;
}
Endpoint Portable(const netadr_t &n)
{
    Endpoint e;
    std::memcpy(e.ip.data(), n.ip, 4);
    e.port = (unsigned short)BigShort(n.port);
    return e;
}
std::string Random()
{
    unsigned char bytes[12];
#ifdef KISAK_NX
    randomGet(bytes, sizeof(bytes));
#else
    HCRYPTPROV provider = 0;
    if (!CryptAcquireContextA(&provider, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
        return {};
    const bool ok = CryptGenRandom(provider, sizeof(bytes), bytes) != FALSE;
    CryptReleaseContext(provider, 0);
    if (!ok)
        return {};
#endif
    static const char hex[] = "0123456789abcdef";
    std::string s;
    for (unsigned b : bytes)
    {
        s += hex[b >> 4];
        s += hex[b & 15];
    }
    return s;
}
void Send(const Endpoint &e, const std::string &s)
{
    netadr_t n = Native(e);
    NET_SendPacket(NS_CLIENT1, (unsigned)s.size(), (unsigned char *)s.data(), n);
}
std::string ModTag(const char *raw)
{
    std::string value = raw;
    if (value.compare(0, 5, "mods/") == 0 || value.compare(0, 5, "mods\\") == 0)
        value.erase(0, 5);
    return value;
}
std::string DisplayName(const char *s)
{
    std::string name;
    for (; *s && name.size() < 48; ++s)
        if (*s >= 32 && *s <= 126 && *s != '\\' && *s != '"' && *s != ';')
            name += *s;
    return name.empty() ? "OpenBLOPS match" : name;
}
// The directory address is the build's (BO1_DIRECTORY_DEFAULT, from
// OPENBLOPS_DIRECTORY_DEFAULT) and is not saved to the player's config. Older
// builds archived it, so their configs still hold a
// 'seta bo1_directory "..."' line, and seta archives the dvar again whenever a
// config runs. Such a value is dropped back to the build's default and the
// archive flag cleared, at registration and before each config write
// (Directory_BeforeConfigWrite), so the line is not written again. A
// '+set bo1_directory ...' override is not archived and stays.
void ForgetSavedAddress()
{
    dvar_s *dvar = const_cast<dvar_s *>(Dvar_FindVar("bo1_directory"));
    if (!dvar || !(dvar->flags & 1))
        return;
    dvar->flags &= ~1;
    Dvar_SetString(dvar, BO1_DIRECTORY_DEFAULT);
    Com_Printf(14, "Directory: dropped the directory address saved in the config\n");
}
void Initialize()
{
    if (enabled)
        return;
    enabled = _Dvar_RegisterBool("bo1_directory_enabled", true, 1,
                                 "Use the community multiplayer server directory");
    address = _Dvar_RegisterString("bo1_directory", BO1_DIRECTORY_DEFAULT, 0,
                                   "Directory numeric IPv4:UDP-port (no blocking DNS)");
    ForgetSavedAddress();
    address2 = _Dvar_RegisterString("bo1_directory2", T5JOOL_DIRECTORY, 0,
                                    "Second directory numeric IPv4:UDP-port (T5Jool), empty = off");
#ifdef KISAK_SP
    const char *defaultCohort = "openblops-zombies-v1";
#else
    const char *defaultCohort = "openblops-direct-v1";
#endif
    cohort = _Dvar_RegisterString("bo1_directory_compat", defaultCohort, 1,
                                  "Compatible game/content cohort");
    publish = _Dvar_RegisterBool("bo1_directory_publish", false, 0,
                                 "Opt in to publicly listing this running match");
    relay = _Dvar_RegisterBool("bo1_directory_relay", true, 1, "Fall back to the directory UDP relay");
    forceRelay =
        _Dvar_RegisterBool("bo1_directory_force_relay", false, 0, "Use relay immediately for testing");
    publicName = _Dvar_RegisterString("bo1_directory_name", "OpenBLOPS match", 1,
                                      "Public match label (not a player roster)");
    _Dvar_RegisterString("bo1_directory_status", SEH_GetPortString("OPENBLOPS_DIR_READY"), 0x40, "Community directory status");
    Cmd_AddCommandInternal("directory_browser", OpenBrowser, &browserCommand);
    Cmd_AddCommandInternal("directory_cancel", Cancel, &cancelCommand);
    Cmd_AddCommandInternal("directory_status", PrintStatus, &statusCommand);
}
void UpdateRows()
{
    if (!AnyClient() || lastRevision == RevisionSum())
        return;
    lastRevision = RevisionSum();
    cls.numunrankedservers = (int)MergedCount();
    shownKeys.clear();
    for (int i = 0; i < cls.numunrankedservers; ++i)
    {
        const Row &r = MergedRow(i);
        shownKeys.push_back(MergedKey(i));
        auto &s = cls.unrankedServers[i];
        s = {};
        s.adr.type = NA_BAD;
        s.adr.addrHandleIndex = -1;
        s.ping = -1;
        s.gotInfo = 1;
        s.dirty = 1;
        if (merged[i].dir == kLan)
        {
            I_strncpyz(s.hostName, ("LAN: " + r.name).c_str(), sizeof(s.hostName));
            s.ping = lanGames[merged[i].row].ping;
        }
        else
            I_strncpyz(s.hostName, r.name.c_str(), sizeof(s.hostName));
        I_strncpyz(s.mapName, r.map.c_str(), sizeof(s.mapName));
        I_strncpyz(s.gameType, r.gametype.c_str(), sizeof(s.gameType));
        I_strncpyz(s.game, r.mod.empty() ? "" : ("mods/" + r.mod).c_str(), sizeof(s.game));
        s.clients = (unsigned char)r.players;
        s.maxClients = (unsigned char)r.capacity;
        s.bPassword = r.password;
        s.mod = !r.mod.empty();
        s.licensetype = 5;
    }
}
bool TryOpenBrowser()
{
    auto *ui = UI_GetInfo(0);
    // PC MP has a 2D frontend: mapname is empty and sv_running is false.
    // A menu map is required only when a local server is actually running.
    if (!ui || (com_sv_running->current.enabled && !Com_IsMenuLevel(nullptr)))
        return false;
#ifdef KISAK_SP
    if (!Directory_ZombiesPrepareMenus(&ui->uiDC)) return false;
#endif
    if (!Menus_FindByName(&ui->uiDC, "server_browser_unranked"))
        return false;
    for (const char *name : {"server_browser_ranked", "server_browser_wager"})
    {
        auto *menu = Menus_FindByName(&ui->uiDC, name);
        if (menu && Window_IsVisible(ui->uiDC.contextIndex, &menu->window))
            Menus_CloseByName(0, &ui->uiDC, name);
    }
    Dvar_SetIntByName("ui_netSource", 0);
    Menus_OpenByName(0, &ui->uiDC, "server_browser_unranked");
    // Its stock onOpen can already have called PopulateServers.
    if (!AnyRefreshing() && !MergedCount())
        UI_StartServerRefresh(0, ui->uiDC.contextIndex, 1);
    Com_Printf(14, "Directory: opened community Unranked browser\n");
    return true;
}
void SendLanQuery()
{
    const std::string query = "T5LQ1 " + selectedCohort;
    for (unsigned short i = 0; i < kLanPorts; ++i)
    {
        netadr_t n{};
        n.type = NA_BROADCAST;
        n.port = BigShort(kLanPortFirst + i);
        n.addrHandleIndex = -1;
        NET_SendPacket(NS_CLIENT1, (unsigned)query.size(), (unsigned char *)query.data(), n);
    }
    ++lanQueriesSent;
}
void StartLanSearch(uint64_t now)
{
    lanGames.clear();
    ++lanRevision;
    lanQueriesSent = 0;
    lanQueryAt = now;
    lanSearching = true;
    SendLanQuery();
    Com_Printf(14, "Directory LAN: searching UDP ports %u-%u on the local network\n",
               (unsigned)kLanPortFirst, (unsigned)(kLanPortFirst + kLanPorts - 1));
}
// Broadcasts can be lost on Wi-Fi: retry promptly while keeping the existing scan window.
void LanSearchFrame(uint64_t now)
{
    if (!lanSearching)
        return;
    if (lanQueriesSent < kLanQueryBursts &&
        now - lanQueryAt >= kLanQueryIntervalMs * uint64_t(lanQueriesSent))
        SendLanQuery();
    if (now - lanQueryAt >= kLanSearchDurationMs)
    {
        lanSearching = false;
        Com_Printf(14, "Directory LAN: %d game(s) found after %d broadcast(s)\n",
                   int(lanGames.size()), lanQueriesSent);
    }
}
void LanAnswerReceived(const Endpoint &from, const std::string &bytes, uint64_t now)
{
    if (!lanSearching)
        return;
    Json json;
    Row row;
    if (!Parse(bytes.data() + 6, bytes.size() - 6, json) || !ReadRow(json, row, selectedCohort, false, gameMode))
        return;
    row.id = "lan:" + from.Text();
    for (auto &g : lanGames)
        if (g.address == from)
        {
            g.row = row;
            ++lanRevision;
            return;
        }
    if (lanGames.size() >= 32)
        return;
    lanGames.push_back({row, from, int(std::max<uint64_t>(1, now - lanQueryAt))});
    ++lanRevision;
    Com_Printf(14, "Directory LAN: found %s on %s\n", row.map.c_str(), from.Text().c_str());
}
} // namespace
void Directory_Init()
{
    Initialize();
}
void Directory_BeforeConfigWrite()
{
    ForgetSavedAddress();
}
bool Directory_Source(int source)
{
    return enabled && enabled->current.enabled && source == 0;
}

#ifdef KISAK_NX
static bool EditDirectoryText(const char *dvar, bool password, int limit)
{
    UiNxTextRequest request;
    request.header = SEH_GetPortString(password ? "OPENBLOPS_SERVER_PASSWORD" : "OPENBLOPS_SERVER_NAME", true);
    request.headerIsUtf8 = true;
    request.initialText = Dvar_GetString(dvar);
    request.maxChars = limit;
    request.password = password;
    char text[256];
    if (!UI_NX_EditText(request, text, sizeof(text)))
        return false;
    Dvar_SetStringByName(dvar, text);
    return true;
}
#endif

bool Directory_HandleControllerKey(int localClientNum, UiContext *dc, menuDef_t *menu, int key)
{
    if (localClientNum || !menu->window.name)
        return false;
#ifdef KISAK_NX
    if (Directory_UpdateControllerKey(localClientNum, dc, menu, key))
        return true;
#endif

    const char *name = menu->window.name;
    const bool browser = !I_stricmp(name, "server_browser_unranked") && Directory_Source(Dvar_GetInt("ui_netSource"));
    const bool passwordPrompt = !I_stricmp(name, "join_password_popmenu") && Directory_HasPasswordPrompt();
#ifdef KISAK_NX
    if (key == K_BUTTON_A && (passwordPrompt || !I_stricmp(name, "openblops_zombie_host") || !I_stricmp(name, "server_settings")))
    {
        const int cursor = Menu_GetCursorItem(dc->contextIndex, menu);
        if (cursor >= 0 && cursor < menu->itemCount)
        {
            auto *item = menu->items[cursor];
            const char *dvar = item->dvar;
            if (dvar && Item_IsTextField(item) && Window_HasFocus(dc->contextIndex, &item->window))
            {
                const bool password = !I_stricmp(dvar, "ui_directory_joinPassword") || !I_stricmp(dvar, "g_password");
                if (password || !I_stricmp(dvar, "bo1_directory_name"))
                {
                    // In the join prompt, confirming the keyboard joins (no need
                    // to move down to JOIN afterwards).
                    if (EditDirectoryText(dvar, password, password ? 32 : 48) && passwordPrompt
                        && !I_stricmp(dvar, "ui_directory_joinPassword") && Dvar_GetString(dvar)[0])
                        Directory_AcceptJoinPassword();
                    return true;
                }
            }
            // JOIN / CANCEL: the Zombies prompt is built in code and its buttons
            // did not react to A; run their action here.
            if (passwordPrompt && !Item_IsTextField(item)
                && Directory_HandleMenuEvent(localClientNum, dc, item, "action"))
                return true;
        }
    }
#endif
    // The Zombies host setup menu is built in code (directory_zombies.cpp):
    // with a controller nothing focused its items, so A did nothing. Up/down
    // move between them and A runs the focused one; left/right stay native
    // (MAX PLAYERS cycles its values).
    // Switch only; the PC keeps its mouse/native handling.
#ifdef KISAK_NX
    // T5Jool: the CUSTOM MAPS list is built the same way
    const bool zombieHost = !I_stricmp(name, "openblops_zombie_host") || !I_stricmp(name, "t5jool_custom_maps_menu")
                            || !I_stricmp(name, "t5jool_lan_menu");
#else
    const bool zombieHost = false;
#endif
    if (!browser && !passwordPrompt && !zombieHost)
        return false;
    if (zombieHost)
    {
        if (key == K_BUTTON_A)
        {
            const int cursor = Menu_GetCursorItem(dc->contextIndex, menu);
            if (cursor >= 0 && cursor < menu->itemCount
                && Directory_HandleMenuEvent(localClientNum, dc, menu->items[cursor], "action"))
                return true;
            return false;   // fields and values: native
        }
        const bool zUp = key == K_UPARROW || key == K_DPAD_UP || key == K_APAD_UP;
        const bool zDown = key == K_DOWNARROW || key == K_DPAD_DOWN || key == K_APAD_DOWN;
        if (zUp)
            Menu_SetPrevCursorItem(localClientNum, dc, menu, 1);
        else if (zDown)
            Menu_SetNextCursorItem(localClientNum, dc, menu, 0, 1);
        else
            return false;
        return true;
    }

    if (browser && key == K_BUTTON_X)
    {
        UI_StartServerRefresh(localClientNum, dc->contextIndex, 1);
        return true;
    }
    const bool up = key == K_UPARROW || key == K_DPAD_UP || key == K_APAD_UP;
    const bool down = key == K_DOWNARROW || key == K_DPAD_DOWN || key == K_APAD_DOWN;
    if (browser)
    {
        auto *item = Menu_FindItemByName(menu, "browser");
        if (item && Window_HasFocus(dc->contextIndex, &item->window))
        {
            if (up || down)
            {
                Item_ListBox_HandleKey(localClientNum, dc, item, up ? K_UPARROW : K_DOWNARROW, 1, 1);
                return true;
            }
            if (key == K_BUTTON_A)
            {
                auto *list = Item_GetListBoxDef(item);
                if (!list)
                    return true;
                const int count = UI_FeederCount(localClientNum, dc->contextIndex, list->special, list);
                const int row = list->cursorPos[dc->contextIndex];
                if (row >= 0 && row < count)
                {
                    UI_FeederSelection(localClientNum, dc->contextIndex, list->special, row);
                    UI_RunMenuScript_JoinServer(localClientNum, dc->contextIndex);
                }
                return true;
            }
        }
    }

#ifdef KISAK_NX
    if (browser && (key == K_LEFTARROW || key == K_RIGHTARROW))
        return false;
#endif
    if (up || key == K_LEFTARROW || key == K_DPAD_LEFT || key == K_APAD_LEFT)
        Menu_SetPrevCursorItem(localClientNum, dc, menu, 1);
    else if (down || key == K_RIGHTARROW || key == K_DPAD_RIGHT || key == K_APAD_RIGHT)
        Menu_SetNextCursorItem(localClientNum, dc, menu, 0, 1);
    else
        return false; // Native A on a button and B/Back continue through Menu_HandleKey.
    return true;
}

bool Directory_UpdateBrowserCounts()
{
    if (!AnyClient() || !cls.uiStarted || !Directory_Source(Dvar_GetInt("ui_netSource"))) return false;
    int players = 0;
    for (size_t i = 0; i < MergedCount(); ++i) players += MergedRow(i).players;
    Dvar_SetStringByName("ui_browserPlayerCount", UI_ReplaceConversionInt(
        UI_SafeTranslateString("PLATFORM_PLAYERS_ONLINE"), players));
    Dvar_SetStringByName("ui_browserDedicatedServerCount", UI_ReplaceConversionInt(
        UI_SafeTranslateString("PLATFORM_ALL_SERVERS"), int(MergedCount())));
    return true;
}
bool Directory_IsRow(int source, int index)
{
    return Directory_Source(source) && AnyClient() && index >= 0 && index < (int)MergedCount() &&
           index < cls.numunrankedservers;
}
// T5Jool: how this game reached its host, for the scoreboard: "Direct", "Relay", "LAN", "Host" or "".
static const char *s_connectionVia = "";
const char *Directory_ConnectionLabel()
{
    if (com_sv_running && com_sv_running->current.enabled)
        return "Host";
    return s_connectionVia;
}

const char *Directory_Status()
{
    const std::string &status = AnyClient() ? shownStatus : lastStatus;
    const char *localized = SEH_LocalizePortText(status.c_str());
    if (localized != status.c_str())
        return localized;
    constexpr char hostPrefix[] = "Public host registered: ";
    if (status.starts_with(hostPrefix))
        return va(SEH_GetPortString("OPENBLOPS_DIR_HOST_LISTED"), status.c_str() + sizeof(hostPrefix) - 1);
    if (AnyClient() && status.ends_with(" public multiplayer hosts"))
        return va(SEH_GetPortString("OPENBLOPS_DIR_HOST_COUNT"), static_cast<int>(MergedCount()));
    constexpr char responsePrefix[] = "Directory: ";
    if (status.starts_with(responsePrefix))
        return va(SEH_GetPortString("OPENBLOPS_DIR_RESPONSE"), status.c_str() + sizeof(responsePrefix) - 1);
    return localized;
}
void Directory_TransportReset()
{
    generation.fetch_add(1, std::memory_order_relaxed);
}
bool Directory_Packet(const netadr_t &from, const unsigned char *bytes, int size)
{
    // T5Jool LAN query/answer: only from private addresses, never relayed.
    const bool lanQuery = size >= 6 && !std::memcmp(bytes, "T5LQ1 ", 6);
    const bool lanAnswer = size >= 6 && !std::memcmp(bytes, "T5LR1 ", 6);
    if (lanQuery || lanAnswer)
    {
        if (size <= 1200 && from.type == NA_IP && PrivateAddress(Portable(from)))
        {
            std::lock_guard<std::mutex> lock(inboxMutex);
            if (inbox.size() < 64)
                inbox.push_back({Portable(from), std::string((const char *)bytes, size),
                                 generation.load(std::memory_order_relaxed)});
        }
        return true;
    }
    const bool json = size >= 6 && !std::memcmp(bytes, "T5IX1 ", 6);
    const bool ack = size >= 6 && !std::memcmp(bytes, "T5RA1 ", 6);
    if ((size >= 4 && !std::memcmp(bytes, "T5P1", 4)) || (size >= 6 && !std::memcmp(bytes, "T5RB1 ", 6)))
        return true;
    if (!json && !ack)
        return false;
    const Endpoint peer = Portable(from);
    const uint64_t packed = Packed(peer);
    bool known = false;
    for (const uint64_t pinned : {pinnedDirectory.load(std::memory_order_relaxed),
                                  pinnedDirectory2.load(std::memory_order_relaxed)})
        known = known || (pinned && ((json && packed == pinned) || (ack && (packed >> 16) == (pinned >> 16))));
    if (size <= 1200 && from.type == NA_IP && known)
    {
        std::lock_guard<std::mutex> lock(inboxMutex);
        if (inbox.size() < 64)
            inbox.push_back({Portable(from), std::string((const char *)bytes, size),
                             generation.load(std::memory_order_relaxed)});
    }
    return true;
}
const char *Directory_BrowserMenu(const char *name)
{
#ifdef KISAK_NX
    // Out of date: the browser and the host menus open the update popup.
    name = Directory_UpdateGateMenu(name);
#endif
    if (!name || !Directory_Source(0))
        return name;
    for (const char *legacy : {"server_browser_ranked", "server_browser_wager", "server_browser_friends",
                               "server_browser_favorites", "server_browser_history"})
        if (!std::strcmp(name, legacy))
            return "server_browser_unranked";
    return name;
}
bool Directory_PopulateServers(int localClientNum, int contextIndex)
{
    if (!Directory_Source(0))
        return false;
    const int source = Dvar_GetInt("ui_netSource");
    if (source == 0)
    {
        // Native focus/reopen scripts also call PopulateServers. They must not
        // discard a completed directory snapshot or restart a pending request.
        if (AnyRefreshing())
            return true;
        if (MergedCount())
        {
            auto *ui = UI_UIContext_GetInfo(contextIndex);
            if (!sharedUiInfo.serverStatus.numDisplayServers)
                UI_BuildServerDisplayList(localClientNum, ui, 1);
            else
                UI_UpdateDisplayServers(localClientNum, ui);
        }
        else
            UI_StartServerRefresh(localClientNum, contextIndex, 1);
    }
    else if (source == 1 || source == 2)
        OpenBrowser(); // Explicitly move legacy defaults to Unranked.
    else
        Com_Printf(14, "Community directory discovery supports Unranked only.\n");
    return true;
}
// Check session selection as well as guest admission: loading a local match
// must never briefly publish before player two has joined.
static bool Directory_IsSplitScreenHost()
{
#ifdef KISAK_EXPERIMENTAL_SPLITSCREEN
    if (CL_SplitScreenSessionRequested() || CL_IsSplitGuest(1))
        return true;
#endif
    return Dvar_GetBool("splitscreen");
}
static bool Directory_IsCompatibleHostMap()
{
#ifdef KISAK_SP
    // Campaign, Dead Ops and frontend servers never enter the co-op list.
    return Com_IsZombieMap(Dvar_GetString("mapname")) && !Dvar_GetBool("zombietron");
#else
    return true;
#endif
}

void Directory_Frame()
{
    if (frameRunning)
        return;
    frameRunning = true;
    struct FrameGuard
    {
        ~FrameGuard()
        {
            frameRunning = false;
        }
    } guard;
    Initialize();
#ifdef KISAK_NX
    Directory_UpdateFrame();
#endif
    Directory_FrontendFrame();
    const unsigned gen = generation.load(std::memory_order_relaxed);
    const bool changed = lastGeneration != gen || selectedAddress != address->current.string ||
                         selectedAddress2 != address2->current.string || selectedCohort != cohort->current.string;
    if (changed || !enabled->current.enabled)
    {
        pinnedDirectory.store(0, std::memory_order_relaxed);
        pinnedDirectory2.store(0, std::memory_order_relaxed);
        if (AnyClient())
        {
            for (auto &c : dirClients)
            {
                if (c && lastGeneration == gen)
                    c->Stop();
                c.reset();
            }
            cls.waitdwfindsessionsresponse = 0;
            cls.numunrankedservers = 0;
        }
        selectedAddress = address->current.string;
        selectedAddress2 = address2->current.string;
        selectedCohort = cohort->current.string;
        lastGeneration = gen;
        lastRevision = ~0ull;
        mergedFrom = ~0ull;
        merged.clear();
        for (auto &st : lastClientStatus)
            st.clear();
    }
    if (!enabled->current.enabled)
        return;
    if (!AnyClient())
    {
        Endpoint endpoints[kDirs];
        bool valid[kDirs] = {Endpoint::Parse(selectedAddress, endpoints[0]),
                             Endpoint::Parse(selectedAddress2, endpoints[1])};
        if (valid[0] && valid[1] && endpoints[0] == endpoints[1])
            valid[1] = false;
        if ((!valid[0] && !valid[1]) || !Token(selectedCohort, 32))
        {
            if (lastStatus != "Invalid directory IPv4:port or compatibility tag")
            {
                lastStatus = "Invalid directory IPv4:port or compatibility tag";
                Com_PrintWarning(14, "%s\n", lastStatus.c_str());
                Dvar_SetStringByName("bo1_directory_status", const_cast<char *>(Directory_Status()));
            }
            return;
        }
#ifdef KISAK_NX
        const char *platform = "switch";
#else
        const char *platform = "pc";
#endif
        for (int i = 0; i < kDirs; ++i)
            if (valid[i])
            {
                dirClients[i].reset(new Client(endpoints[i], selectedCohort, Send, Random, platform, gameMode));
                (i ? pinnedDirectory2 : pinnedDirectory).store(Packed(endpoints[i]), std::memory_order_relaxed);
            }
        shownStatus = "Ready";
    }
    const uint64_t now = Now();
    if (browserRequested)
    {
        // Clear before opening: native onOpen scripts may request a refresh.
        browserRequested = false;
        if (!TryOpenBrowser())
        {
            if (now - browserRequestedAt <= 20000)
                browserRequested = true;
            else
            {
                auto *ui = UI_GetInfo(0);
                Com_PrintWarning(
                    14, "Directory: could not open Unranked browser (menus=%d server=%d map='%s')\n",
                    ui ? ui->uiDC.menuCount : 0, com_sv_running->current.enabled, Dvar_GetString("mapname"));
            }
        }
    }
    std::deque<Packet> packets;
    std::deque<std::string> notices;
    {
        std::lock_guard<std::mutex> lock(inboxMutex);
        packets.swap(inbox);
        notices.swap(connectionNotices);
    }
    // Each client ignores packets that are not from its own directory/relay.
    std::vector<Endpoint> lanQueries;
    for (auto &p : packets)
    {
        if (p.bytes.compare(0, 6, "T5LQ1 ") == 0)
        {
            if (p.bytes.compare(6, std::string::npos, selectedCohort) == 0 && lanQueries.size() < 16)
                lanQueries.push_back(p.from);
            continue;
        }
        if (p.bytes.compare(0, 6, "T5LR1 ") == 0)
        {
            LanAnswerReceived(p.from, p.bytes, now);
            continue;
        }
        if (p.generation == gen)
            for (auto &c : dirClients)
                if (c)
                    c->Receive(p.from, p.bytes.data(), p.bytes.size(), now);
    }
    LanSearchFrame(now);
    for (const auto &notice : notices)
    {
        Endpoint e;
        const bool cancel = notice.empty() || !Endpoint::Parse(notice, e);
        for (auto &c : dirClients)
            if (c && c->Joining())
            {
                if (cancel)
                    c->CancelJoin();
                else
                    c->ConnectionStarted(e);
            }
    }
    Row host;
    const bool localSplitScreen = Directory_IsSplitScreenHost();
    bool hosting = !localSplitScreen && publish->current.enabled && com_sv_running->current.enabled && sv.state == SS_GAME &&
                   svs.clients && !Com_IsMenuLevel(nullptr) && Directory_IsCompatibleHostMap();
    if (hosting)
    {
        host.name = DisplayName(publicName->current.string);
        host.map = Dvar_GetString("mapname");
#ifdef KISAK_SP
        host.gametype = "zom";
#else
        host.gametype = Dvar_GetString("g_gametype");
#endif
        host.mod = ModTag(Dvar_GetString("fs_game"));
        host.capacity = sv_maxclients->current.integer;
        host.password = Dvar_GetString("g_password")[0] != 0;
        for (int i = 0; i < host.capacity; ++i)
            if (svs.clients[i].header.state >= CS_CONNECTED)
                ++host.players;
        Json check;
        const std::string raw = HostJson(host, selectedCohort, "pc", gameMode);
        Row validated;
        hosting = Parse(raw.data(), raw.size(), check) && ReadRow(check, validated, selectedCohort, false, gameMode);
    }
    if (publish->current.enabled)
    {
        std::string summary;
        if (localSplitScreen)
            summary = "publication blocked: local split-screen match";
        else if (hosting)
            summary = "advertising " + host.map + " " + host.gametype + " (" + std::to_string(host.players) +
                      "/" + std::to_string(host.capacity) + ")";
        else if (com_sv_running->current.enabled && sv.state == SS_GAME && !Com_IsMenuLevel(nullptr))
            summary = "publication blocked: invalid metadata map='" + host.map + "' gametype='" +
                      host.gametype + "' mod='" + host.mod + "' capacity=" + std::to_string(host.capacity);
        else
            summary = "waiting for a running match";
        if (summary != lastHostSummary)
        {
            lastHostSummary = summary;
            Com_Printf(14, "Directory host: %s\n", summary.c_str());
        }
    }
    else
        lastHostSummary.clear();
    // A LAN game answers on the local network only and stays out of the online lists.
    for (auto &c : dirClients)
        if (c)
            c->SetHost(hosting && !Directory_ZombiesLanMode(), host, now);
    if (hosting)
        for (const auto &to : lanQueries)
            Send(to, "T5LR1 " + HostJson(host, selectedCohort, "pc", gameMode));
    // A frontend listen client is already CA_ACTIVE; it must not count as
    // success before the queued remote connect command actually starts.
    bool connected = false;
    if (!com_sv_running->current.enabled && CL_GetLocalClientConnectionState(0) >= CA_CONNECTED)
        connected = true;
    for (auto &c : dirClients)
        if (c)
            c->Tick(now, connected);
    UpdateRows();
    Directory_UpdateBrowserCounts();
    cls.waitdwfindsessionsresponse = AnyRefreshing() ? 1 : 0;
    // Shown status: the latest change of either directory; host counts are
    // the merged list's once both are done refreshing.
    for (int i = 0; i < kDirs; ++i)
        if (dirClients[i] && dirClients[i]->Status() != lastClientStatus[i])
        {
            lastClientStatus[i] = dirClients[i]->Status();
            shownStatus = lastClientStatus[i];
            Com_Printf(14, "Directory%s: %s\n", i ? " 2" : "", lastClientStatus[i].c_str());
        }
    bool joining = false;
    for (auto &c : dirClients)
        joining = joining || (c && c->Joining());
    if (!joining && !AnyRefreshing() &&
        (shownStatus.ends_with(" public multiplayer hosts") || shownStatus == "No public multiplayer hosts"))
        shownStatus = MergedCount() ? std::to_string(MergedCount()) + " public multiplayer hosts"
                                    : "No public multiplayer hosts";
    if (Directory_ZombiesLanMode() && !joining)
        shownStatus = lanSearching ? "Searching the local network..."
                      : lanGames.empty() ? "No LAN games found (same Wi-Fi and same T5Jool version needed)"
                      : std::to_string(lanGames.size()) + " LAN game(s)";
    if (shownStatus != lastStatus)
    {
        lastStatus = shownStatus;
        Dvar_SetStringByName("bo1_directory_status", const_cast<char *>(Directory_Status()));
    }
    bool disconnect = false;
    for (auto &c : dirClients)
        if (c && c->TakeDisconnect())
            disconnect = true;
    if (disconnect && CL_GetLocalClientConnectionState(0) >= CA_CONNECTING)
        CL_Disconnect(0, 1);
    Endpoint destination;
    for (auto &c : dirClients)
        if (c && c->TakeConnect(destination))
        {
            s_connectionVia = c->ConnectViaRelay() ? "Relay" : "Direct";
            // Text is constructed only from validated numeric address components.
            Cbuf_AddText(0, va("set onlinegame 0; set systemlink 1; set xblive_basictraining 0; connect %s\n",
                               destination.Text().c_str()));
            break;
        }
}
bool Directory_Refresh(int source)
{
    Directory_Init();
    if (!AnyClient())
        Directory_Frame();
    if (!enabled || !enabled->current.enabled)
        return false;
    cls.waitdwfindsessionsresponse = 0;
    if (source != 0)
    {
        serverInfo_t *servers = nullptr;
        int *count = nullptr;
        if (source >= 0 && source < 6 && CL_GetServerList(source, &servers, &count) && count)
            *count = 0;
        Com_Printf(14, "Community directory is available in Unranked only.\n");
        return true;
    }
    if (AnyClient())
    {
        StartLanSearch(Now());
        if (!Directory_ZombiesLanMode())
            for (auto &c : dirClients)
                if (c)
                    c->Refresh(Now());
        UpdateRows();
        cls.waitdwfindsessionsresponse = 1;
        cls.pingUpdateSource = 0;
    }
    return true;
}
void Directory_CancelRefresh()
{
    if (AnyClient())
    {
        for (auto &c : dirClients)
            if (c)
                c->CancelRefresh();
        lanSearching = false;
        cls.waitdwfindsessionsresponse = 0;
    }
}
void Directory_CancelJoin()
{
    std::lock_guard<std::mutex> lock(inboxMutex);
    if (connectionNotices.size() < 16)
        connectionNotices.emplace_back();
}
void Directory_ConnectionStarted(const char *address)
{
    std::lock_guard<std::mutex> lock(inboxMutex);
    if (connectionNotices.size() < 16)
        connectionNotices.emplace_back(address);
}
// The popup owns a directory ID, never a display-list position: refresh/sort
// changes must not redirect the entered password to another game host.
bool Directory_PromptJoinPassword(int source, int index)
{
    if (!Directory_IsRow(source, index)) return false;
    index = ShownToMerged(index);   // T5Jool: the game that was shown, wherever it is in the list now
    if (index < 0 || !MergedRow(index).password) return false;
    // The ID is per directory; the directory number keeps it unique.
    passwordJoinId = std::to_string(merged[index].dir) + ":" + MergedRow(index).id;
    passwordJoinGeneration = generation.load(std::memory_order_relaxed);
    _Dvar_RegisterString("ui_directory_joinPassword", "", 0, "Pending server password");
    Dvar_SetStringByName("ui_directory_joinPassword", "");
    Dvar_SetStringByName("password", "");
    auto *ui = UI_GetInfo(0);
    Menus_OpenByName(0, &ui->uiDC, "join_password_popmenu");
    return true;
}
bool Directory_HasPasswordPrompt() { return !passwordJoinId.empty(); }
void Directory_CancelJoinPassword()
{
    if (passwordJoinId.empty()) return;
    passwordJoinId.clear();
    Dvar_SetStringByName("ui_directory_joinPassword", "");
    Dvar_SetStringByName("password", "");
}
bool Directory_AcceptJoinPassword()
{
    if (passwordJoinId.empty()) return false;
    const std::string id = passwordJoinId, entered = Dvar_GetString("ui_directory_joinPassword");
    const unsigned selectedGeneration = passwordJoinGeneration;
    passwordJoinId.clear(); // Closing an accepted popup must not cancel its password.
    Dvar_SetStringByName("ui_directory_joinPassword", "");
    auto *ui = UI_GetInfo(0);
    Menus_CloseByName(0, &ui->uiDC, "join_password_popmenu");
    if (AnyClient() && selectedGeneration == generation.load(std::memory_order_relaxed))
    {
        for (size_t i = 0; i < MergedCount(); ++i)
            if (std::to_string(merged[i].dir) + ":" + MergedRow(i).id == id && Directory_IsRow(0, int(i)))
            {
                Dvar_SetStringByName("password", const_cast<char *>(entered.c_str()));
                CG_SetThirdPerson(0);
                Dvar_SetStringByName("ui_mapname", const_cast<char *>(MergedRow(i).map.c_str()));
                Directory_Join(0, int(i));
                return true;
            }
    }
    Dvar_SetStringByName("password", "");
    Dvar_SetStringByName("ui_errorMessage", UI_SafeTranslateString("OPENBLOPS_SERVER_GONE"));
    Menus_OpenByName(0, &ui->uiDC, "error_popmenu");
    return true;
}
bool Directory_Join(int source, int index)
{
    if (!Directory_IsRow(source, index))
        return false;
    // T5Jool: join the game that was shown and selected, not whatever sits at that place in the list now
    index = ShownToMerged(index);
    if (index < 0)
    {
        Com_PrintWarning(14, "Directory: the selected game is no longer listed\n");
        Dvar_SetStringByName("ui_errorMessage", "That game is no longer available. Refresh the list and try again.");
        return true;
    }
    const Row &row = MergedRow(index);
    if (row.map.size() >= sizeof(cls.unrankedServers[0].mapName) ||
        row.gametype.size() >= sizeof(cls.unrankedServers[0].gameType))
    {
        Com_PrintWarning(14, "Directory row cannot fit this build's map/gametype fields\n");
        return true;
    }
    // T5Jool: mod folder names compared without case (the same mod is often unpacked as "Zombie_X" on one
    // phone and "zombie_x" on another), and the reason logged.
    if (I_stricmp(row.mod.c_str(), ModTag(Dvar_GetString("fs_game")).c_str()))
    {
        Com_PrintWarning(14, "Directory: the host runs mod '%s', this game runs '%s'\n", row.mod.c_str(),
                         ModTag(Dvar_GetString("fs_game")).c_str());
        Dvar_SetStringByName("ui_errorMessage", UI_SafeTranslateString("OPENBLOPS_SERVER_OTHER_MOD"));
        Com_PrintWarning(14, "Directory: select the host's mod before joining\n");
        return true;
    }
    if (!row.password) Dvar_SetStringByName("password", "");
    const RowRef ref = merged[index];
    // One join at a time: cancel a pending one on the other directory.
    for (int i = 0; i < kDirs; ++i)
        if (dirClients[i] && i != ref.dir)
            dirClients[i]->CancelJoin();
    if (ref.dir == kLan)
    {
        // Same network: connect straight to the host, no directory or relay.
        const Endpoint to = lanGames[ref.row].address;
        Com_Printf(14, "Directory LAN: joining %s\n", to.Text().c_str());
        s_connectionVia = "LAN";
        Cbuf_AddText(0, va("set onlinegame 0; set systemlink 1; set xblive_basictraining 0; connect %s\n",
                           to.Text().c_str()));
        return true;
    }
    dirClients[ref.dir]->Join(ref.row, relay->current.enabled, forceRelay->current.enabled, Now());
    return true;
}
#endif
