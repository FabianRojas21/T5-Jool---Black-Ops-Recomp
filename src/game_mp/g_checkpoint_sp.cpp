#include "g_checkpoint_sp.h"
#include <game/g_weapon.h>
#include <server/sv_game.h>
#include <clientscript/scr_const.h>
extern XModel *cached_models[512];   // g_utils_mp.cpp
#ifdef KISAK_SP
#include "checkpoint_archive.h"
#include "checkpoint_identity.h"
#include <clientscript/cscr_checkpoint_identity.h>
#include <qcommon/cm_load.h>
#include "g_checkpoint_records_sp.h"
#include "g_checkpoint_world_sp.h"
#include "g_checkpoint_stage_sp.h"
#include "g_checkpoint_client_sp.h"
#include "g_main_mp.h"
#include "g_cmds_mp.h"
#include "g_spawn_mp.h"
#include <clientscript/cscr_save_write.h>
#include <clientscript/cscr_vm.h>
#include <clientscript/cscr_variable.h>
#include <clientscript/cscr_stringlist.h>
#include <qcommon/common.h>
#include <qcommon/cmd.h>
#include <qcommon/threads.h>
#include <universal/dvar.h>
#include <universal/memfile.h>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <exception>
#include <cmath>
#include <client/client.h>
#include <cgame_mp/cg_main_mp.h>
#include <cgame_mp/cg_draw_mp.h>
#include <cgame_mp/cg_view_mp.h>
#include <qcommon/dobj_management.h>
#include <xanim/xanim.h>
#include <server_mp/sv_main_mp.h>
#include <server/sv_game.h>
#include <clientscript/scr_const.h>
#include <qcommon/net_chan_mp.h>
#include <qcommon/msg.h>
#include <win32/win_shared.h>
#include <Windows.h>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <thread>

namespace {
const dvar_s *probe,*automatic,*exitAfterProbe,*probeCount,*deathTest,*restoreTest,*enabled,*saveCycle,*restoreCount;
unsigned int started;
unsigned int captures;
bool gameplayReady;
bool captureQueued;unsigned mapGeneration;
bool restoreQueued;unsigned restoredAt;unsigned restoreGeneration;
cmd_function_s manualSaveCommand,manualLoadCommand;
cmd_function_s verifyCommand;bool verifyQueued;
cmd_function_s restoreCommand;
cmd_function_s captureCommand;bool commandsRegistered;
void CaptureCheckpointMain_SP();
void RestoreCheckpointMain_SP();
void VerifyCheckpointMain_SP();
void ManualSaveCheckpoint_SP();
void ManualLoadCheckpoint_SP();
// T5Jool: campaign checkpoints on disk (players/campaign_checkpoint.t5ck in fs_homepath),
// so RESUME GAME continues from the last checkpoint after the game is closed, as on PC.
// The image itself has no native pointers (its resource catalog names owners by kind and
// slot); what ties it to this run is the resource table beside it. The file keeps the
// catalog kinds and the script roots' archive ids, which is all restore reads from it:
// native owners are rebuilt from the catalog, native script ids from the restored VM.
bool diskResumeArmed=false;   // RESUME GAME asked for the disk checkpoint of the next map
bool diskRestorePending=false;
int restoreLevelTime=-1;   // level.time of the last restore, -1 before any
unsigned diskRestoreReadyAt=0;
std::vector<std::pair<std::uint32_t,std::string>> diskWeapons;   // registration order of the disk checkpoint
std::vector<std::pair<std::uint32_t,std::string>> diskTables;    // and its asset index tables
std::vector<std::pair<std::string,std::string>> diskDvars;         // and its SAVED dvars, set once restored
std::mutex diskMutex;
// Persists across a full map reload, but never across application launches.
unsigned deathTestStage;
std::string deathTestMap;
std::vector<std::uint8_t> probeImage;
checkpoint::Store store;
checkpoint::Resources resources,preparedResources,committedResources;
std::vector<std::uint8_t> preparedImage,committedImage;
int nextSaveId=1,requestedId=0,preparedId=0,committedId=0;bool requestPending=false,commitRequested=false,lastSaveSuccessful=false;
const dvar_s* verify;
// The checkpoint committed before the current one. Saves are no longer
// staged at save time (see checkpoint::verifyRoundTrip), so if restore's
// preflight rejects the newest checkpoint, the player goes back to this one
// instead of restarting the level.
std::vector<std::uint8_t> fallbackImage;checkpoint::Resources fallbackResources;int fallbackId=0;float fallbackOrigin[3]{};
// Encoding the image (copies and checksums of ~7 MB) runs on a worker thread;
// G_CheckpointFrame_SP finishes the save when it is done. The job owns all the
// data it touches.
struct EncodeJob{checkpoint::Image image;checkpoint::Identity identity;std::vector<std::uint8_t> bytes;std::string error;bool ok=false;
    std::atomic<bool> done{false};HANDLE thread=nullptr;unsigned generation=0;checkpoint::Resources refs;float origin[3]{};unsigned time=0;};
std::unique_ptr<EncodeJob> encodeJob;
DWORD WINAPI EncodeJobMain(LPVOID param){
    auto* job=static_cast<EncodeJob*>(param);
    try{job->ok=checkpoint::Encode(job->image,job->bytes,job->error);}catch(const std::exception& e){job->ok=false;job->error=e.what();}
    job->image.sections.clear();job->image.sections.shrink_to_fit();
    job->done.store(true,std::memory_order_release);return 0;
}
std::string requestedName;unsigned loadedWallTime=0;unsigned cycleStage=0,cycleTime=0,completedRestores=0;int cycleId=0;float testOrigin[3]{},preparedOrigin[3]{},committedOrigin[3]{};
}
namespace {
void ReportCheckpointSaveFailure_SP(const char* error){
    lastSaveSuccessful=false;requestPending=false;
    Com_Printf(15,"CHECKPOINT_SAVE_ERROR %s\n",error);
    Com_Printf(15,"CHECKPOINT_SAVE_RETAINED {\"id\":%i,\"available\":%s}\n",
        committedId,committedImage.empty()?"false":"true");
}
constexpr std::uint32_t kDiskMagic=0x4B433554u;   // "T5CK"
constexpr std::uint32_t kDiskVersion=4u;   // 2: weapon order, 3: asset index tables, 4: saved dvars
std::string DiskCheckpointPath_SP(){
    const char* home=Dvar_GetString("fs_homepath");
    std::filesystem::path dir=home&&*home?std::filesystem::path(home):std::filesystem::path(".");
    dir/="players";std::error_code ec;std::filesystem::create_directories(dir,ec);
    return (dir/"campaign_checkpoint.t5ck").string();
}
struct DiskCheckpoint_SP {
    std::string map;std::int32_t skill=1;float origin[3]{};
    std::vector<std::uint32_t> kinds;std::vector<std::uint16_t> scriptRoots;std::vector<std::uint8_t> image;
    // Weapons are numbered as a level registers them, and the checkpoint keeps numbers (the player's
    // weapons, ammo, held weapons). A weapon picked up during play is registered later than the
    // level's own, so a fresh load numbers it differently: index and base name of each, in order.
    std::vector<std::pair<std::uint32_t,std::string>> weapons;
    // The same holds for the other tables a level fills as it registers things (models, effects,
    // materials, localized strings, tags, shell shocks): configstring index and text of each entry.
    std::vector<std::pair<std::uint32_t,std::string>> tables;
    // Dvars with the SAVED flag (SetSavedDvar: the HUD, the compass, aim and move speeds a level
    // changes as it goes). Retail kept them in its save game; a fresh load has the level's
    // opening values (Cuba: no HUD, slow turning), so they are put back after the restore.
    std::vector<std::pair<std::string,std::string>> dvars;
};
// [first, count) ranges of the index tables in the configstrings (entry 0 of each is unused).
constexpr std::uint32_t kIndexTables[][2]={{515,1023},{1568,512},{2080,196},{2532,16},{3115,32},{0xA14,144}};
template<class T>bool Put_SP(std::FILE* f,const T& v){return std::fwrite(&v,sizeof(T),1,f)==1;}
template<class T>bool Get_SP(std::FILE* f,T& v){return std::fread(&v,sizeof(T),1,f)==1;}
// Header only (map, skill) when image is null: RESUME GAME's check, no need to read megabytes.
bool ReadDiskCheckpoint_SP(DiskCheckpoint_SP& out,bool full){
    std::lock_guard<std::mutex> lock(diskMutex);
    std::FILE* f=std::fopen(DiskCheckpointPath_SP().c_str(),"rb");if(!f)return false;
    std::uint32_t magic=0,version=0,mapLen=0,kindCount=0,rootCount=0,imageSize=0;
    bool ok=Get_SP(f,magic)&&magic==kDiskMagic&&Get_SP(f,version)&&version==kDiskVersion&&Get_SP(f,mapLen)&&mapLen&&mapLen<64;
    if(ok){out.map.resize(mapLen);ok=std::fread(out.map.data(),1,mapLen,f)==mapLen&&Get_SP(f,out.skill)&&std::fread(out.origin,sizeof(out.origin),1,f)==1
        &&Get_SP(f,kindCount)&&kindCount<=65535u&&Get_SP(f,rootCount)&&rootCount<=65535u&&Get_SP(f,imageSize)&&imageSize&&imageSize<=(256u<<20);}
    if(ok&&full){
        out.kinds.resize(kindCount);out.scriptRoots.resize(rootCount);out.image.resize(imageSize);
        ok=(!kindCount||std::fread(out.kinds.data(),sizeof(std::uint32_t),kindCount,f)==kindCount)
          &&(!rootCount||std::fread(out.scriptRoots.data(),sizeof(std::uint16_t),rootCount,f)==rootCount)
          &&std::fread(out.image.data(),1,imageSize,f)==imageSize;
        std::uint32_t weaponCount=0;ok=ok&&Get_SP(f,weaponCount)&&weaponCount<=4096u;
        for(std::uint32_t i=0;ok&&i<weaponCount;++i){std::uint32_t index=0,len=0;ok=Get_SP(f,index)&&Get_SP(f,len)&&len&&len<128;
            if(ok){std::string name(len,'\0');ok=std::fread(name.data(),1,len,f)==len;out.weapons.emplace_back(index,std::move(name));}}
        std::uint32_t tableCount=0;ok=ok&&Get_SP(f,tableCount)&&tableCount<=4096u;
        for(std::uint32_t i=0;ok&&i<tableCount;++i){std::uint32_t index=0,len=0;ok=Get_SP(f,index)&&index<MAX_CONFIGSTRINGS&&Get_SP(f,len)&&len&&len<1024;
            if(ok){std::string text(len,'\0');ok=std::fread(text.data(),1,len,f)==len;out.tables.emplace_back(index,std::move(text));}}
        std::uint32_t dvarCount=0;ok=ok&&Get_SP(f,dvarCount)&&dvarCount<=4096u;
        for(std::uint32_t i=0;ok&&i<dvarCount;++i){std::uint32_t nameLen=0,valueLen=0;ok=Get_SP(f,nameLen)&&nameLen&&nameLen<128&&Get_SP(f,valueLen)&&valueLen<1024;
            if(ok){std::string name(nameLen,'\0'),value(valueLen,'\0');ok=std::fread(name.data(),1,nameLen,f)==nameLen&&(!valueLen||std::fread(value.data(),1,valueLen,f)==valueLen);
                out.dvars.emplace_back(std::move(name),std::move(value));}}
    }
    std::fclose(f);return ok;
}
void WriteDiskCheckpoint_SP(std::shared_ptr<DiskCheckpoint_SP> save){
    std::lock_guard<std::mutex> lock(diskMutex);
    const std::string path=DiskCheckpointPath_SP(),tmp=path+".tmp";
    std::FILE* f=std::fopen(tmp.c_str(),"wb");
    if(!f){Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"write\",\"ok\":false,\"reason\":\"cannot open %s\"}\n",tmp.c_str());return;}
    const std::uint32_t mapLen=static_cast<std::uint32_t>(save->map.size()),kindCount=static_cast<std::uint32_t>(save->kinds.size()),
        rootCount=static_cast<std::uint32_t>(save->scriptRoots.size()),imageSize=static_cast<std::uint32_t>(save->image.size());
    bool ok=Put_SP(f,kDiskMagic)&&Put_SP(f,kDiskVersion)&&Put_SP(f,mapLen)&&std::fwrite(save->map.data(),1,mapLen,f)==mapLen&&Put_SP(f,save->skill)
        &&std::fwrite(save->origin,sizeof(save->origin),1,f)==1&&Put_SP(f,kindCount)&&Put_SP(f,rootCount)&&Put_SP(f,imageSize)
        &&(!kindCount||std::fwrite(save->kinds.data(),sizeof(std::uint32_t),kindCount,f)==kindCount)
        &&(!rootCount||std::fwrite(save->scriptRoots.data(),sizeof(std::uint16_t),rootCount,f)==rootCount)
        &&std::fwrite(save->image.data(),1,imageSize,f)==imageSize;
    const std::uint32_t weaponCount=static_cast<std::uint32_t>(save->weapons.size());ok=ok&&Put_SP(f,weaponCount);
    for(const auto& w:save->weapons){const std::uint32_t len=static_cast<std::uint32_t>(w.second.size());
        ok=ok&&Put_SP(f,w.first)&&Put_SP(f,len)&&std::fwrite(w.second.data(),1,len,f)==len;}
    const std::uint32_t tableCount=static_cast<std::uint32_t>(save->tables.size());ok=ok&&Put_SP(f,tableCount);
    for(const auto& t:save->tables){const std::uint32_t len=static_cast<std::uint32_t>(t.second.size());
        ok=ok&&Put_SP(f,t.first)&&Put_SP(f,len)&&std::fwrite(t.second.data(),1,len,f)==len;}
    const std::uint32_t dvarCount=static_cast<std::uint32_t>(save->dvars.size());ok=ok&&Put_SP(f,dvarCount);
    for(const auto& d:save->dvars){const std::uint32_t nameLen=static_cast<std::uint32_t>(d.first.size()),valueLen=static_cast<std::uint32_t>(d.second.size());
        ok=ok&&Put_SP(f,nameLen)&&Put_SP(f,valueLen)&&std::fwrite(d.first.data(),1,nameLen,f)==nameLen&&(!valueLen||std::fwrite(d.second.data(),1,valueLen,f)==valueLen);}
    ok=std::fclose(f)==0&&ok;
    std::error_code ec;if(ok)std::filesystem::rename(tmp,path,ec);if(!ok||ec)std::filesystem::remove(tmp,ec);
    Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"write\",\"ok\":%s,\"map\":\"%s\",\"bytes\":%u}\n",ok&&!ec?"true":"false",save->map.c_str(),imageSize);
}
bool CampaignLevel_SP(){
    const char* map=Dvar_GetString("mapname");
    return map&&*map&&!Com_IsMenuLevel(map)&&!(zombiemode&&zombiemode->current.enabled);
}
// Every committed checkpoint goes to disk, like retail's, on a worker so the game does not
// wait on storage. Writes are serialized by diskMutex and the last one wins.
void QueueDiskCheckpoint_SP(){
    if(!CampaignLevel_SP()||(automatic&&automatic->current.enabled)||(saveCycle&&saveCycle->current.enabled)||(restoreTest&&restoreTest->current.enabled))return;
    auto save=std::make_shared<DiskCheckpoint_SP>();
    save->map=Dvar_GetString("mapname");save->skill=Dvar_GetInt("g_gameskill");std::memcpy(save->origin,committedOrigin,sizeof(save->origin));
    for(const auto& entry:committedResources.entries)save->kinds.push_back(static_cast<std::uint32_t>(entry.kind));
    for(const auto& ref:committedResources.scriptReferences)save->scriptRoots.push_back(ref.archiveId);
    save->image=committedImage;
    for(unsigned index=1;index<BG_GetNumWeapons();++index){const WeaponVariantDef* def=BG_GetWeaponVariantDef(index);
        if(def&&def->iVariantCount>=0&&def->szInternalName)save->weapons.emplace_back(index,def->szInternalName);}
    for(const auto& range:kIndexTables)for(std::uint32_t i=1;i<range[1];++i){const std::uint32_t index=range[0]+i;
        const unsigned str=sv.configstrings[index];if(!str||str==scr_const._)break;
        const char* text=SL_ConvertToString(str,SCRIPTINSTANCE_SERVER);if(text&&*text&&std::strlen(text)<1024)save->tables.emplace_back(index,text);}
    Dvar_ForEach([](const dvar_s* dvar,void* user){
        if(!dvar||!(dvar->flags&0x1000)||!dvar->name)return;
        const char* value=Dvar_DisplayableValue(dvar);if(!value||std::strlen(value)>=1024||std::strlen(dvar->name)>=128)return;
        static_cast<DiskCheckpoint_SP*>(user)->dvars.emplace_back(dvar->name,value);},save.get());
    std::thread(WriteDiskCheckpoint_SP,std::move(save)).detach();
}
void DeleteDiskCheckpoint_SP(const char* why){
    std::lock_guard<std::mutex> lock(diskMutex);std::error_code ec;
    if(std::filesystem::remove(DiskCheckpointPath_SP(),ec))Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"deleted\",\"reason\":\"%s\"}\n",why);
}
// Put the disk checkpoint of this map in place of the (empty) committed one. The native ids of
// the script roots only matter to staging, which never dereferences them: the archive id
// stands in for both. Restore binds the real native ids from the VM it loads.
bool LoadDiskCheckpoint_SP(){
    DiskCheckpoint_SP save;
    if(!ReadDiskCheckpoint_SP(save,true)){Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"load\",\"ok\":false,\"reason\":\"unreadable\"}\n");return false;}
    if(I_stricmp(save.map.c_str(),Dvar_GetString("mapname"))){Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"load\",\"ok\":false,\"reason\":\"saved on %s\"}\n",save.map.c_str());return false;}
    // The identity check (map collision, compiled scripts) is the restore's own preflight: the
    // scripts are not compiled yet when the game initializes. A save that does not match
    // fails there and the level starts from its beginning.
    std::vector<checkpoint::ResourceKind> kinds;for(auto kind:save.kinds)kinds.push_back(static_cast<checkpoint::ResourceKind>(kind));
    committedResources={};committedResources.Declare(kinds);
    committedResources.stringName=[](std::uint16_t id){return SL_ConvertToString(id,SCRIPTINSTANCE_SERVER);};
    for(auto root:save.scriptRoots)if(root)committedResources.BindScript(root,root);
    committedImage=std::move(save.image);std::memcpy(committedOrigin,save.origin,sizeof(committedOrigin));committedId=nextSaveId++;
    diskWeapons=std::move(save.weapons);diskTables=std::move(save.tables);diskDvars=std::move(save.dvars);
    Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"load\",\"ok\":true,\"map\":\"%s\",\"bytes\":%u,\"resources\":%u}\n",save.map.c_str(),
        static_cast<unsigned>(committedImage.size()),static_cast<unsigned>(kinds.size()));
    return true;
}
}
bool G_CheckpointDiskSave_SP(char* map,int mapSize,int* skill){
    DiskCheckpoint_SP save;if(!ReadDiskCheckpoint_SP(save,false))return false;
    if(map&&mapSize>0)I_strncpyz(map,save.map.c_str(),mapSize);if(skill)*skill=save.skill;return true;
}
void G_CheckpointArmDiskResume_SP(){diskResumeArmed=true;}
// A level restart after a death is waiting to load the checkpoint: the level's intro movie is skipped meanwhile
bool G_CheckpointDiskResumePending_SP(){return diskResumeArmed||diskRestorePending;}
// After G_SetupWeaponDef, before the level's scripts register their weapons: register the saved
// checkpoint's weapons first, in its order, so every saved weapon number means the same weapon.
void G_CheckpointRegisterSavedWeapons_SP(){
    if(!diskRestorePending)return;
    int mismatched=0;
    // Index tables first: weapon registration adds models and effects, and must find them at the
    // saved numbers. Nothing is connected yet, so this sends nothing; the game state carries it.
    for(const auto& t:diskTables){const unsigned now=sv.configstrings[t.first];
        const char* existing=now&&now!=scr_const._?SL_ConvertToString(now,SCRIPTINSTANCE_SERVER):"";
        if(existing&&*existing&&I_stricmp(existing,t.second.c_str())){++mismatched;
            Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"table\",\"index\":%u,\"saved\":\"%s\",\"now\":\"%s\"}\n",t.first,t.second.c_str(),existing);continue;}
        if(!existing||!*existing)SV_SetConfigstring(t.first,const_cast<char*>(t.second.c_str()));
        if(t.first>1568&&t.first<1568+512)cached_models[t.first-1568]=SV_XModelGet(const_cast<char*>(t.second.c_str()));}
    Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"tables\",\"count\":%u,\"mismatched\":%i}\n",static_cast<unsigned>(diskTables.size()),mismatched);
    diskTables.clear();
    for(const auto& w:diskWeapons){const int index=G_GetWeaponIndexForName(const_cast<char*>(w.second.c_str()));
        if(index!=static_cast<int>(w.first)){++mismatched;Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"weapon\",\"name\":\"%s\",\"saved\":%u,\"now\":%i}\n",w.second.c_str(),w.first,index);}}
    Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"weapons\",\"count\":%u,\"mismatched\":%i}\n",static_cast<unsigned>(diskWeapons.size()),mismatched);
    // A weapon that does not get its saved number would restore as another weapon: start the level over.
    if(mismatched){diskRestorePending=false;Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"load\",\"ok\":false,\"reason\":\"asset or weapon numbers\"}\n");}
    diskWeapons.clear();
}
void G_CheckpointInit_SP(){
    enabled=_Dvar_RegisterBool("campaign_checkpoints",true,0,"In-memory solo campaign checkpoints");
    if(encodeJob){if(encodeJob->thread){WaitForSingleObject(encodeJob->thread,INFINITE);CloseHandle(encodeJob->thread);}encodeJob.reset();}
    fallbackImage.clear();fallbackResources={};fallbackId=0;
    requestPending=false;requestedId=preparedId=committedId=0;lastSaveSuccessful=true;loadedWallTime=0;preparedImage.clear();committedImage.clear();preparedResources={};committedResources={};
    ++mapGeneration;captureQueued=false;restoreQueued=false;restoredAt=0;verifyQueued=false;G_CheckpointClearLiveReferences_SP();
    if(!commandsRegistered){Cmd_AddCommandInternal("checkpoint_capture_main",CaptureCheckpointMain_SP,&captureCommand);Cmd_AddCommandInternal("checkpoint_restore_main",RestoreCheckpointMain_SP,&restoreCommand);Cmd_AddCommandInternal("checkpoint_verify_main",VerifyCheckpointMain_SP,&verifyCommand);Cmd_AddCommandInternal("checkpoint_save",ManualSaveCheckpoint_SP,&manualSaveCommand);Cmd_AddCommandInternal("checkpoint_load",ManualLoadCheckpoint_SP,&manualLoadCommand);commandsRegistered=true;}
    probe=_Dvar_RegisterBool("checkpoint_probe",false,0,"Capture a diagnostic script snapshot at a safe server-frame boundary");
    automatic=_Dvar_RegisterBool("checkpoint_probe_auto",false,0,"Capture diagnostic checkpoints at ten-second gameplay intervals");
    exitAfterProbe=_Dvar_RegisterBool("checkpoint_probe_exit",false,0,"Exit after the opt-in automated checkpoint probe");
    probeCount=_Dvar_RegisterInt("checkpoint_probe_count",1,1,10,0,"Number of automatic checkpoint probes before stopping");
    verify=_Dvar_RegisterBool("checkpoint_verify",false,0,"Read back, stage and validate every checkpoint when it is saved (slow: about 1 s per save on Switch). Restore always validates");
    deathTest=_Dvar_RegisterBool("checkpoint_test_death",false,0,"Automation only: kill the campaign player after capture and verify map restart");
    restoreTest=_Dvar_RegisterBool("checkpoint_test_restore",false,0,"Automation only: restore captured checkpoint after campaign death");
    saveCycle=_Dvar_RegisterBool("checkpoint_test_save_cycle",false,0,"Automation only: verify prepare, commit, death and checkpoint recovery");cycleStage=cycleTime=completedRestores=0;cycleId=0;restoreCount=_Dvar_RegisterInt("checkpoint_test_restore_count",1,1,5,0,"Automation only: number of deaths against the same checkpoint");
    if(!deathTest->current.enabled){deathTestStage=0;deathTestMap.clear();}
    else if(deathTestStage==1){
        if(deathTestMap==Dvar_GetString("mapname")){
            deathTestStage=2;Com_Printf(15,"CHECKPOINT_DEATH {\"stage\":\"map_reinitialized\"}\n");
        }else{
            deathTestStage=3;Com_Printf(15,"CHECKPOINT_DEATH {\"stage\":\"wrong_map\"}\n");Cbuf_AddText(0,"quit\n");
        }
    }
    started=static_cast<unsigned int>(level.time);captures=0;gameplayReady=false;probeImage.clear();store.Reset();resources=checkpoint::Resources{};
    diskRestorePending=false;diskRestoreReadyAt=0;restoreLevelTime=-1;
    if(CampaignLevel_SP()&&enabled->current.enabled){
        const bool resume=diskResumeArmed;diskResumeArmed=false;
        if(resume&&LoadDiskCheckpoint_SP())diskRestorePending=true;
        // A mission started any other way (new game, mission select, the next mission, a
        // restart) replaces the saved one, as on PC; so does a save that cannot be used.
        else DeleteDiskCheckpoint_SP(resume?"resume failed":"new mission");
    }
}
int G_CheckpointRequest_SP(const char* name,bool commit){
    if(!enabled||!enabled->current.enabled||automatic->current.enabled||probe->current.enabled||requestPending||restoreQueued||zombiemode->current.enabled||Com_IsMenuLevel(Dvar_GetString("mapname"))||Dvar_GetInt("g_reloading")||!g_entities[0].client||g_entities[0].health<=0)return -1;
    if(saveCycle&&saveCycle->current.enabled&&std::strcmp(name?name:"","checkpoint_lifecycle_test"))return -1;
    requestedId=nextSaveId++;requestedName=name&&*name?name:"auto";if(requestedName.size()>128)requestedName.resize(128);requestPending=true;commitRequested=commit;lastSaveSuccessful=false;
    Com_Printf(15,"CHECKPOINT_SAVE {\"stage\":\"requested\",\"id\":%i,\"time\":%i}\n",requestedId,level.time);return requestedId;
}
bool G_CheckpointCommit_SP(int id){
    if(id==committedId&&id>0)return true;
    if(requestPending&&id==requestedId){commitRequested=true;return true;}
    // T5Jool: a checkpoint is captured while its save is still in progress, so the level's script commits it a
    // few seconds after a restore, under the number it had in the session that saved it. Loaded from disk, it
    // has a new number here: that commit is the restored checkpoint's own, already committed.
    if(id>0&&id!=preparedId&&!requestPending&&committedId>0&&restoreLevelTime>=0&&level.time-restoreLevelTime<15000){
        Com_Printf(15,"CHECKPOINT_SAVE {\"stage\":\"restored_commit\",\"id\":%i,\"as\":%i}\n",id,committedId);return true;}
    if(id<=0||id!=preparedId)return false;
    std::string error;if(!store.Commit(error,checkpoint::verifyRoundTrip))return false;
    if(!committedImage.empty()&&committedId!=id){fallbackImage=std::move(committedImage);fallbackResources=std::move(committedResources);fallbackId=committedId;std::memcpy(fallbackOrigin,committedOrigin,sizeof(fallbackOrigin));}
    committedImage=preparedImage;committedResources=preparedResources;committedId=id;std::memcpy(committedOrigin,preparedOrigin,sizeof(committedOrigin));
    Com_Printf(15,"CHECKPOINT_SAVE {\"stage\":\"committed\",\"id\":%i,\"time\":%i}\n",id,level.time);
    QueueDiskCheckpoint_SP();
    if(requestedName=="manual")SV_GameSendServerCommand(-1,SV_CMD_RELIABLE,va("g \"%cCheckpoint saved\"",21));return true;
}
bool G_CheckpointSaveSuccessful_SP(){return enabled&&enabled->current.enabled&&lastSaveSuccessful&&!requestPending;}
int G_CheckpointRestoreLevelTime_SP(){return restoreLevelTime;}
bool G_CheckpointRecentlyLoaded_SP(){return loadedWallTime&&static_cast<unsigned>(Sys_Milliseconds())-loadedWallTime<5000u;}
bool G_CheckpointTryLoad_SP(){
    if(restoreQueued)return true;
    if(restoreTest&&restoreTest->current.enabled){if(probeImage.empty())return false;}
    else if(!enabled||!enabled->current.enabled||committedImage.empty()){
        Com_Printf(15,"CHECKPOINT_LOAD_UNAVAILABLE reason=%s committed_id=%i\n",
            !enabled||!enabled->current.enabled?"disabled":"no_committed_checkpoint",committedId);
        return false;
    }
    Com_Printf(15,"CHECKPOINT_LOAD_SELECTED id=%i\n",restoreTest&&restoreTest->current.enabled?0:committedId);
    restoreQueued=true;Cbuf_AddText(0,va("checkpoint_restore_main %u\n",mapGeneration));return true;
}
namespace {
// Completes a save whose image was encoded on the worker thread. Returns false
// while the worker is still running.
bool FinishEncodeJob_SP(){
    if(!encodeJob)return true;
    if(!encodeJob->done.load(std::memory_order_acquire))return false;
    if(encodeJob->thread){WaitForSingleObject(encodeJob->thread,INFINITE);CloseHandle(encodeJob->thread);}
    auto job=std::move(encodeJob);
    if(job->generation!=mapGeneration||!requestPending)return true;
    std::string error=job->error;
    const bool prepared=job->ok&&store.PrepareEncoded(job->bytes,job->identity,error);
    if(prepared){preparedId=requestedId;preparedImage=std::move(job->bytes);preparedResources=std::move(job->refs);std::memcpy(preparedOrigin,job->origin,sizeof(preparedOrigin));lastSaveSuccessful=true;}else lastSaveSuccessful=false;
    requestPending=false;if(prepared&&commitRequested)G_CheckpointCommit_SP(requestedId);
    Com_Printf(15,"CHECKPOINT_SAVE {\"stage\":\"prepared\",\"ok\":%s,\"id\":%i,\"time\":%u}\n",prepared?"true":"false",requestedId,job->time);
    if(!prepared)ReportCheckpointSaveFailure_SP(error.c_str());
    return true;
}
}
// T5Jool: after a restore, log once a second for 8 seconds what the server and the client are doing, to find
// restores that leave the game frozen (Payback's helicopter section): which side stops advancing.
void G_CheckpointWatch_SP(bool server){
    static unsigned lastServer=0,lastClient=0;
    if(!loadedWallTime)return;
    const unsigned now=static_cast<unsigned>(Sys_Milliseconds());
    if(now-loadedWallTime>20000u)return;
    unsigned& last=server?lastServer:lastClient;
    if(last>=loadedWallTime&&now-last<1000u)return;
    last=now;
    if(server){
        const gentity_s& p=g_entities[0];
        const bool ok=p.r.inuse&&p.client;
        const client_t& c=svs.clients[0];
        Com_Printf(15,"CHECKPOINT_WATCH {\"side\":\"server\",\"ms\":%u,\"level_time\":%i,\"svs_time\":%i,\"next_snap\":%i,\"last_snap\":%i,\"delta_msg\":%i,\"out_seq\":%i,\"state\":%i,\"last_cmd\":%i,\"health\":%i,\"pm_type\":%i,\"vehicle_type\":%i,\"reloading\":%i,\"sv_paused\":%i}\n",
            now-loadedWallTime,level.time,svs.time,c.nextSnapshotTime,c.lastSnapshotTime,c.header.deltaMessage,c.header.netchan.outgoingSequence,
            c.header.state,c.lastUsercmd.serverTime,ok?p.health:-1,ok?p.client->ps.pm_type:-1,ok?p.client->ps.vehicleType:-1,
            Dvar_GetInt("g_reloading"),Dvar_GetInt("sv_paused"));
    }else{
        const cg_s* game=CG_GetLocalClientGlobals(0);
        const clientConnection_t* conn=CL_GetLocalClientConnection(0);const clientActive_t& cl=*CL_GetLocalClientGlobals(0);
        Com_Printf(15,"CHECKPOINT_WATCH {\"side\":\"client\",\"ms\":%u,\"cg_time\":%i,\"cg_snap\":%i,\"cl_snap\":%i,\"cl_snap_msg\":%i,\"server_msg_seq\":%i,\"in_seq\":%i,\"cl_time\":%i,\"state\":%i,\"catchers\":%i,\"paused\":%i,\"timescale\":%.2f}\n",
            now-loadedWallTime,game?game->time:-1,game&&game->snap?game->snap->serverTime:-1,cl.snap.serverTime,cl.snap.messageNum,
            conn->serverMessageSequence,conn->netchan.incomingSequence,cl.serverTime,
            clientUIActives[0].connectionState,clientUIActives[0].keyCatchers,Dvar_GetInt("cl_paused"),Com_GetTimeScale());
    }
}
void G_CheckpointFrame_SP(){
    G_CheckpointWatch_SP(true);
    if(!FinishEncodeJob_SP())return;
    if(restoredAt){
        if(static_cast<unsigned>(level.time)-restoredAt>=5000u){
            if(!verifyQueued){verifyQueued=true;Cbuf_AddText(0,va("checkpoint_verify_main %u\n",mapGeneration));}
        }return;
    }
    if(!probe||(!diskRestorePending&&!requestPending&&!probe->current.enabled&&!automatic->current.enabled&&!saveCycle->current.enabled))return;
    if(zombiemode->current.enabled||Com_IsMenuLevel(Dvar_GetString("mapname")))return;
    gentity_s* readyPlayer=nullptr;
    for(int i=0;i<level.maxclients;++i){auto& entity=g_entities[i];
        if(entity.r.inuse&&entity.client&&entity.health>0&&entity.client->sess.connected==CON_CONNECTED&&entity.client->sess.sessionState==SESS_STATE_PLAYING){readyPlayer=&entity;break;}
    }
    // Server simulation can advance while the local client is still loading a
    // replacement map. Start the automation clock only after a real live spawn.
    if(!gameplayReady&&readyPlayer){
        gameplayReady=true;started=static_cast<unsigned>(level.time);
        if(automatic->current.enabled)Com_Printf(15,"CHECKPOINT_READY {\"health\":%i,\"time\":%i}\n",readyPlayer->health,level.time);
    }
    // RESUME GAME: restore the disk checkpoint once the player is really in, with a short
    // margin for the level's first frames (the same in-place restore as after a death).
    if(diskRestorePending&&readyPlayer&&gameplayReady){
        if(!diskRestoreReadyAt)diskRestoreReadyAt=static_cast<unsigned>(level.time);
        if(static_cast<unsigned>(level.time)-diskRestoreReadyAt>=1500u){diskRestorePending=false;Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"resume\",\"id\":%i}\n",committedId);G_CheckpointTryLoad_SP();}
        return;
    }
    if(saveCycle->current.enabled&&readyPlayer&&gameplayReady){
        if(cycleStage==0&&static_cast<unsigned>(level.time)-started>=10000u){cycleId=G_CheckpointRequest_SP("checkpoint_lifecycle_test",false);if(cycleId>0)cycleStage=1;}
        else if(cycleStage==1&&preparedId==cycleId&&G_CheckpointSaveSuccessful_SP()){cycleStage=2;cycleTime=level.time;}
        else if(cycleStage==2&&static_cast<unsigned>(level.time)-cycleTime>=1000u){if(G_CheckpointCommit_SP(cycleId)){cycleStage=3;cycleTime=level.time;}else{Com_Printf(15,"CHECKPOINT_SAVE_ERROR lifecycle commit failed\n");Cbuf_AddText(0,"quit\n");}}
        else if(cycleStage==3&&static_cast<unsigned>(level.time)-cycleTime>=1000u){cycleStage=4;readyPlayer->client->ps.origin[0]+=128.0f;readyPlayer->r.currentOrigin[0]+=128.0f;Cmd_Kill_f(readyPlayer);Com_Printf(15,"CHECKPOINT_DEATH {\"stage\":\"killed\",\"health\":%i}\n",readyPlayer->health);}
    }
    const bool autoReady=automatic->current.enabled&&readyPlayer&&gameplayReady&&captures<static_cast<unsigned>(probeCount->current.integer)&&static_cast<unsigned int>(level.time)-started>=10000u;
    if(!probe->current.enabled&&!autoReady&&!(requestPending&&readyPlayer))return;
    if(!captureQueued){captureQueued=true;Cbuf_AddText(0,va("checkpoint_capture_main %u\n",mapGeneration));}
}
namespace {
void ManualSaveCheckpoint_SP(){
    Com_SyncThreads();if(!com_sv_running->current.enabled||!Dvar_GetBool("sv_cheats"))return;
    if(G_CheckpointRequest_SP("manual",true)<0)Com_Printf(15,"Checkpoint save unavailable in the current state.\n");
}
void ManualLoadCheckpoint_SP(){
    Com_SyncThreads();if(!com_sv_running->current.enabled||!Dvar_GetBool("sv_cheats"))return;
    if(!G_CheckpointTryLoad_SP())Com_Printf(15,"No committed checkpoint is available.\n");
}
bool HasAnimatedPose_SP(const DObj* object){
    if(!object||!object->tree)return false;
    struct Node {unsigned short index;float weight;};std::vector<Node> pending;
    if(object->tree->children)pending.push_back({object->tree->children,1.0f});
    unsigned visited=0;
    while(!pending.empty()&&++visited<4096){const auto node=pending.back();pending.pop_back();const auto& info=*GetAnimInfo(node.index);
        if(info.next)pending.push_back({info.next,node.weight});
        const float weight=node.weight*info.state.weight;
        if(weight>0.0001f){if(!info.children&&info.animToModel)return true;if(info.children)pending.push_back({info.children,weight});}
    }return false;
}
void VerifyCheckpointMain_SP(){
    if(static_cast<unsigned>(std::strtoul(Cmd_Argv(1),nullptr,10))!=mapGeneration)return;
    Com_SyncThreads();auto& cg=*CG_GetLocalClientGlobals(0);
    const int clientHealth=cg.snap?cg.snap->ps.stats[0]:0;
    unsigned animatedActors=0,unposedActors=0;
    for(int i=0;i<level.num_entities;++i){const auto& ent=g_entities[i];if(!ent.r.inuse||ent.s.eType!=ET_ACTOR)continue;const auto* object=Com_GetClientDObj(i,0);if(!object)continue;
        if(HasAnimatedPose_SP(object))++animatedActors;else if(HasAnimatedPose_SP(Com_GetServerDObj(i)))++unposedActors;
    }
    const bool visible=animatedActors>0&&!unposedActors&&CG_GetScreenFadeState_SP(0).currentAlpha<0.99f&&!Dvar_GetBool("hud_missionFailed")&&Com_GetTimeScale()>0.5f;
    const bool healthy=visible&&g_entities[0].r.inuse&&g_entities[0].client&&g_entities[0].health>0&&Dvar_GetInt("g_reloading")==0&&cg.snap&&clientHealth>0&&cg.time>=static_cast<int>(restoredAt)+3000&&mapGeneration==restoreGeneration;
    Com_Printf(15,"CHECKPOINT_RESTORE {\"stage\":\"continued\",\"ok\":%s,\"time\":%i,\"health\":%i,\"generation\":%u,\"client_time\":%i,\"client_health\":%i,\"fade_alpha\":%.4f,\"time_scale\":%.4f,\"animated_actors\":%u,\"unposed_actors\":%u,\"animation_time\":%i}\n",healthy?"true":"false",level.time,g_entities[0].health,mapGeneration,cg.time,clientHealth,CG_GetScreenFadeState_SP(0).currentAlpha,Com_GetTimeScale(),animatedActors,unposedActors,cg.lastAppliedAnimCommandTime);
    restoredAt=0;verifyQueued=false;++completedRestores;
    if(healthy&&completedRestores<static_cast<unsigned>(restoreCount->current.integer)){
        g_entities[0].client->ps.origin[0]+=128.0f;g_entities[0].r.currentOrigin[0]+=128.0f;Cmd_Kill_f(&g_entities[0]);Com_Printf(15,"CHECKPOINT_DEATH {\"stage\":\"killed\",\"health\":%i}\n",g_entities[0].health);
    }else Cbuf_AddText(0,"quit\n");
}
void RestoreCheckpointMain_SP(){
    if(static_cast<unsigned>(std::strtoul(Cmd_Argv(1),nullptr,10))!=mapGeneration)return;
    restoreQueued=false;Com_SyncThreads();std::string error;checkpoint::Image image;
    checkpoint::Identity expected{checkpoint::MapIdentity(Dvar_GetString("mapname"),cm.checksum),Scr_CheckpointIdentity_SP(SCRIPTINSTANCE_SERVER),2};
    const checkpoint::Section* client=nullptr;unsigned relocated=0;
    const bool snapshotTest=restoreTest->current.enabled;const bool test=snapshotTest||saveCycle->current.enabled;const auto& savedBytes=snapshotTest?probeImage:committedImage;const auto& savedRefs=snapshotTest?resources:committedResources;
    auto preflight=[&]{
        image=checkpoint::Image{};client=nullptr;relocated=0;error.clear();
        bool ok=checkpoint::Decode(savedBytes,expected,image,error)&&G_CheckpointValidateStaging_SP(image,savedRefs,relocated,error);
        if(ok){for(const auto& section:image.sections)if(section.id==checkpoint::SectionId::Client)client=&section;ok=client&&G_CheckpointCanApplyServer_SP(image,savedRefs,error)&&G_CheckpointValidateClient_SP(client->bytes,error);}
        return ok;
    };
    bool valid=preflight();
    if(!valid&&!test&&!fallbackImage.empty()){
        // The newest checkpoint was not staged when saved; go back to the one before it.
        Com_Printf(15,"CHECKPOINT_RESTORE_ERROR preflight: %s; using previous checkpoint %i\n",error.c_str(),fallbackId);
        committedImage=std::move(fallbackImage);committedResources=std::move(fallbackResources);committedId=fallbackId;std::memcpy(committedOrigin,fallbackOrigin,sizeof(committedOrigin));
        fallbackImage.clear();fallbackResources={};fallbackId=0;
        valid=preflight();
    }
    if(!valid){Com_Printf(15,"CHECKPOINT_RESTORE_ERROR preflight: %s\n",error.c_str());Cbuf_AddText(0,test?"quit\n":"fast_restart\n");return;}
    restoreGeneration=mapGeneration;Com_Printf(15,"CHECKPOINT_RESTORE_PHASE client_retire\n");
    // Discard packets and reliable commands from the abandoned timeline while
    // preserving monotonically increasing transport sequence numbers.
    std::vector<unsigned char> packet(65536);msg_t message{};message.data=packet.data();message.maxsize=static_cast<int>(packet.size());netadr_t from{};
    while(NET_GetLoopPacket(NS_SERVER,&from,&message)){}while(NET_GetLoopPacket(NS_CLIENT1,&from,&message)){}
    auto* connection=CL_GetLocalClientConnection(0);auto& serverClient=svs.clients[0];
    connection->serverCommandSequence=connection->lastExecutedServerCommand=serverClient.reliableSequence;CG_GetLocalClientStaticGlobals(0)->serverCommandSequence=serverClient.reliableSequence;
    serverClient.reliableAcknowledge=serverClient.reliableSent=serverClient.reliableSequence;serverClient.lastClientCommand=connection->reliableSequence;connection->reliableAcknowledge=connection->reliableSequence;
    if(test){
        // Reproduce the retained native death presentation independently of
        // mission timing; healthy snapshots alone cannot catch a black screen.
        CG_FadeScreen_SP(0,0,0,0,255,static_cast<int>(Sys_Milliseconds()),0,false);
        CG_StartTimeScale_SP(0,0,0.1f,0.1f);Com_SetTimeScale(0.1f);Dvar_SetBoolByName("hud_missionFailed",true);
    }
    G_CheckpointRetireClient_SP();
    const bool applied=G_CheckpointApplyServer_SP(image,savedRefs,error)&&G_CheckpointApplyClient_SP(client->bytes,error);
    float originError=0;for(int i=0;i<3;++i)originError+=std::fabs(level.clients[0].ps.origin[i]-(snapshotTest?testOrigin[i]:committedOrigin[i]));
    Com_Printf(15,"CHECKPOINT_RESTORE {\"stage\":\"applied\",\"ok\":%s,\"time\":%i,\"health\":%i,\"generation\":%u,\"origin_error\":%.4f,\"checkpoint_id\":%i}\n",applied?"true":"false",level.time,g_entities[0].health,mapGeneration,originError,snapshotTest?0:committedId);
    if(!applied){Com_Printf(15,"CHECKPOINT_RESTORE_ERROR apply: %s\n",error.c_str());Cbuf_AddText(0,"quit\n");return;}
    if(!diskDvars.empty()){int set=0;for(const auto& d:diskDvars)if(const dvar_s* dv=Dvar_FindVar(d.first.c_str());dv&&(dv->flags&0x1000)){
            Dvar_SetFromStringByNameFromSource(d.first.c_str(),const_cast<char*>(d.second.c_str()),DVAR_SOURCE_SCRIPT,0);++set;}
        Com_Printf(15,"CHECKPOINT_DISK {\"stage\":\"dvars\",\"set\":%i}\n",set);diskDvars.clear();}loadedWallTime=static_cast<unsigned>(Sys_Milliseconds());restoreLevelTime=level.time;if(test)restoredAt=static_cast<unsigned>(level.time);
    // Retail SP 0x0046BE71: the level's save-restored callbacks run on the world entity once
    // the game is back, so missions can re-apply what the save does not hold (client dvars,
    // extra cameras, vision sets).
    if(g_scr_data.saverestored)Scr_FreeThread(Scr_ExecEntThread(&g_entities[ENTITYNUM_WORLD],g_scr_data.saverestored,0),SCRIPTINSTANCE_SERVER);
}
void CaptureCheckpointMain_SP(){
    if(static_cast<unsigned>(std::strtoul(Cmd_Argv(1),nullptr,10))!=mapGeneration)return;
    captureQueued=false;
    // Capture only for a pending save or an enabled probe. A second queued
    // command used to capture the whole level again (~0.75 s) after a save
    // had already completed, and nothing used the result.
    if(encodeJob||(!requestPending&&!probe->current.enabled&&!automatic->current.enabled))return;
    checkpoint::verifyRoundTrip=verify->current.enabled||probe->current.enabled||automatic->current.enabled||deathTest->current.enabled||restoreTest->current.enabled||saveCycle->current.enabled;
    Com_SyncThreads();iassert(Sys_IsMainThread());
    if(!com_sv_running->current.enabled||zombiemode->current.enabled||Com_IsMenuLevel(Dvar_GetString("mapname")))return;
    gentity_s* readyPlayer=nullptr;
    for(int i=0;i<level.maxclients;++i){auto& entity=g_entities[i];if(entity.r.inuse&&entity.client&&entity.health>0&&entity.client->sess.connected==CON_CONNECTED&&entity.client->sess.sessionState==SESS_STATE_PLAYING){readyPlayer=&entity;break;}}
    auto &pub=gScrVarPub[SCRIPTINSTANCE_SERVER];auto &vm=gScrVmPub[SCRIPTINSTANCE_SERVER];
    // Never serialize the VM while a native callback/script invocation is active.
    if(level.initializing||vm.function_count||vm.inparamcount||vm.outparamcount||!pub.levelId||!pub.gameId)return;
    Dvar_SetBool(const_cast<dvar_s*>(probe),false);++captures;started=static_cast<unsigned>(level.time);
    probeImage.clear();if(readyPlayer)for(int i=0;i<3;++i)testOrigin[i]=readyPlayer->client->ps.origin[i];
    bool success=false;
    try{
    constexpr std::size_t capacity=8u*1024u*1024u;
    std::vector<std::uint8_t> bytes(capacity);auto memory=std::make_unique<MemoryFile>();
    MemFile_InitForWriting(memory.get(),static_cast<int>(bytes.size()),bytes.data(),false,false);
    resources=checkpoint::Resources{};
    Scr_PrepareSave(SCRIPTINSTANCE_SERVER);G_CheckpointPrepareRecordRoots_SP(resources);Scr_SaveVariables(SCRIPTINSTANCE_SERVER,memory.get());
    MemFile_StartSegment(memory.get(),-1);
    if(memory->memoryOverflow){
        Com_Printf(15,"CHECKPOINT_PROBE {\"ok\":false,\"reason\":\"script archive overflow\"}\n");
    }else{
        bytes.resize(memory->bytesUsed);checkpoint::Image image;
        const char* map=Dvar_GetString("mapname");
        image.identity.map=checkpoint::MapIdentity(map,cm.checksum);
        image.identity.script=Scr_CheckpointIdentity_SP(SCRIPTINSTANCE_SERVER);image.identity.schema=2;
        if(!Scr_CheckpointSourceCount_SP(SCRIPTINSTANCE_SERVER))throw std::runtime_error("checkpoint source identity is empty");
        image.time=static_cast<unsigned int>(level.time);
        image.sections.push_back({checkpoint::SectionId::Script,std::move(bytes)});
        std::string error;checkpoint::Image decoded;
        CheckpointCaptureStats_SP stats;std::vector<std::uint8_t> entityBytes,playerBytes,actorBytes;
        const bool recordsOk=G_CheckpointCaptureRecords_SP(resources,entityBytes,playerBytes,stats,error);
        if(recordsOk){image.sections.push_back({checkpoint::SectionId::Entities,std::move(entityBytes)});image.sections.push_back({checkpoint::SectionId::Players,std::move(playerBytes)});}
        const bool actorsOk=recordsOk&&G_CheckpointCaptureActors_SP(resources,actorBytes,stats,error);
        if(actorsOk)image.sections.push_back({checkpoint::SectionId::Actors,std::move(actorBytes)});
        CheckpointWorldStats_SP worldStats;std::vector<std::uint8_t> worldBytes;
        const bool worldOk=actorsOk&&G_CheckpointCaptureWorld_SP(resources,worldBytes,worldStats,error);
        if(worldOk)image.sections.push_back({checkpoint::SectionId::World,std::move(worldBytes)});
        CheckpointClientStats_SP clientStats;std::vector<std::uint8_t> clientBytes;
        const bool clientOk=worldOk&&G_CheckpointCaptureClient_SP(clientBytes,clientStats,error);
        if(clientOk)image.sections.push_back({checkpoint::SectionId::Client,std::move(clientBytes)});
        if(clientOk&&requestPending&&!checkpoint::verifyRoundTrip){
            // Normal play: encode on a worker and finish the save in
            // G_CheckpointFrame_SP. Restore stages and validates the image
            // before applying it, so the save-time staging is skipped.
            auto job=std::make_unique<EncodeJob>();job->identity=image.identity;job->time=image.time;job->generation=mapGeneration;
            job->refs=resources;std::memcpy(job->origin,testOrigin,sizeof(job->origin));job->image=std::move(image);
            auto* raw=job.get();encodeJob=std::move(job);
            raw->thread=CreateThread(nullptr,0,EncodeJobMain,raw,0,nullptr);
            if(!raw->thread)EncodeJobMain(raw);
            return;
        }
        const bool encoded=clientOk&&checkpoint::Encode(image,probeImage,error)&&checkpoint::Decode(probeImage,image.identity,decoded,error);
        unsigned relocated=0;const bool ok=encoded&&G_CheckpointValidateStaging_SP(decoded,resources,relocated,error);
        success=ok;
        bool committed=false;
        if(requestPending){
            const bool prepared=ok&&G_CheckpointCanApplyServer_SP(image,resources,error)&&G_CheckpointValidateClient_SP(image.sections.back().bytes,error)&&store.Prepare(image,error);
            // A failed new candidate never touches the last committed image/resources.
            if(prepared){preparedId=requestedId;preparedImage=probeImage;preparedResources=resources;std::memcpy(preparedOrigin,testOrigin,sizeof(preparedOrigin));lastSaveSuccessful=true;}else lastSaveSuccessful=false;
            requestPending=false;if(prepared&&commitRequested)committed=G_CheckpointCommit_SP(requestedId);
            Com_Printf(15,"CHECKPOINT_SAVE {\"stage\":\"prepared\",\"ok\":%s,\"id\":%i,\"time\":%u}\n",prepared?"true":"false",requestedId,image.time);
            if(!prepared)ReportCheckpointSaveFailure_SP(error.c_str());
        }
        Com_Printf(15,"CHECKPOINT_PROBE {\"ok\":%s,\"restorable\":%s,\"objects\":%u,\"bytes\":%u,\"time\":%u,\"section_mask\":%u,\"entities\":%u,\"players\":%u,\"resources\":%u,\"actors\":%u,\"sentients\":%u,\"tags\":%u,\"scripted_animations\":%u,\"dobjs\":%u,\"animation_nodes\":%u,\"map_identity\":%u,\"script_identity\":%u,\"script_sources\":%u,\"turrets\":%u,\"vehicles\":%u,\"destructibles\":%u,\"path_nodes\":%u,\"physics_bodies\":%u,\"hud_elements\":%u,\"relocated_resources\":%u,\"client_objects\":%u,\"client_bytes\":%u,\"client_identity\":%u}\n",
            ok?"true":"false",committed?"true":"false",pub.savecount,
            static_cast<unsigned int>(probeImage.size()),image.time,checkpoint::Mask(image),stats.entities,stats.players,static_cast<unsigned int>(resources.entries.size()),stats.actors,stats.sentients,stats.tags,stats.scripted,stats.dobjs,stats.animationNodes,image.identity.map,image.identity.script,Scr_CheckpointSourceCount_SP(SCRIPTINSTANCE_SERVER),worldStats.turrets,worldStats.vehicles,worldStats.destructibles,worldStats.nodes,worldStats.bodies,worldStats.hud,relocated,clientStats.objects,clientStats.bytes,clientStats.identity);
        if(!ok)Com_Printf(15,"CHECKPOINT_RECORD_ERROR %s\n",error.c_str());
    }
    }catch(const std::exception& error){
        Com_Printf(15,"CHECKPOINT_PROBE {\"ok\":false,\"reason\":\"native capture exception\"}\n");
        Com_Printf(15,"CHECKPOINT_RECORD_ERROR %s\n",error.what());
    }
    if(requestPending)ReportCheckpointSaveFailure_SP("capture did not produce a prepared checkpoint");
    if((deathTest->current.enabled||restoreTest->current.enabled)&&success){
        if(deathTestStage==0){
            gentity_s* player=readyPlayer;
            if(player&&Dvar_GetBool("sv_cheats")){
                deathTestMap=Dvar_GetString("mapname");if(restoreTest->current.enabled){player->client->ps.origin[0]+=128.0f;player->r.currentOrigin[0]+=128.0f;}Cmd_Kill_f(player);
                if(player->health<=0){
                    deathTestStage=1;Com_Printf(15,"CHECKPOINT_DEATH {\"stage\":\"killed\",\"health\":%i}\n",player->health);return;
                }
            }
            Com_Printf(15,"CHECKPOINT_DEATH {\"stage\":\"kill_failed\"}\n");Cbuf_AddText(0,"quit\n");return;
        }
        if(deathTestStage==2){
            deathTestStage=3;
            const int health=g_entities[0].r.inuse&&g_entities[0].client?g_entities[0].health:0;
            Com_Printf(15,"CHECKPOINT_DEATH {\"stage\":\"recovered\",\"health\":%i,\"reloading\":%i}\n",health,Dvar_GetInt("g_reloading"));
        }
    }
    if((deathTest->current.enabled||restoreTest->current.enabled)&&deathTestStage==1)return;
    if(exitAfterProbe->current.enabled&&(!automatic->current.enabled||captures>=static_cast<unsigned>(probeCount->current.integer)))Cbuf_AddText(0,"quit\n");
}
}
#endif
