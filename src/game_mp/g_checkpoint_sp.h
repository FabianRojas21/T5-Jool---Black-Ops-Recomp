#pragma once
#ifdef KISAK_SP
void G_CheckpointInit_SP();
void G_CheckpointFrame_SP();
bool G_CheckpointTryLoad_SP();
int G_CheckpointRequest_SP(const char* name,bool commit);
bool G_CheckpointCommit_SP(int id);
bool G_CheckpointSaveSuccessful_SP();
bool G_CheckpointRecentlyLoaded_SP();
int G_CheckpointRestoreLevelTime_SP();   // level.time of the last restore, -1 before any
// T5Jool: campaign checkpoint on disk. DiskSave reports its map and skill; ArmDiskResume makes
// the next campaign map restore it once the player is in.
bool G_CheckpointDiskSave_SP(char* map,int mapSize,int* skill);
void G_CheckpointArmDiskResume_SP();
bool G_CheckpointDiskResumePending_SP();
void G_CheckpointRegisterSavedWeapons_SP();
#endif
