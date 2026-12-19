/*
===========================================================================

Return to Castle Wolfenstein single player GPL Source Code
Copyright (C) 1999-2010 id Software LLC, a ZeniMax Media company. 

This file is part of the Return to Castle Wolfenstein single player GPL Source Code (RTCW SP Source Code).  

RTCW SP Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

RTCW SP Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with RTCW SP Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the RTCW SP Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the RTCW SP Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/



// g_survival.h

#ifndef __G_SURVIVAL_H__
#define __G_SURVIVAL_H__

// Everything related to the score system
void Survival_AwardScore(gentity_t *player, int amount);
void Survival_AwardScoreType(gentity_t *player, int amount, qboolean isHit);
void Survival_AddKillScore(gentity_t *attacker, gentity_t *victim, int meansOfDeath);
void Survival_AddHeadshotBonus(gentity_t *attacker, gentity_t *victim);
void Survival_AddPainScore(gentity_t *attacker, gentity_t *victim, int damage);
void Survival_PickupTreasure(gentity_t *other);
qboolean Survival_TrySpendMG42Points(gentity_t *player);

// Purchase system
void Use_Target_buy(gentity_t *ent, gentity_t *other, gentity_t *activator);
qboolean Survival_HandleRandomPerkBox(gentity_t *ent, gentity_t *activator, char **itemName, int *itemIndex);
qboolean Survival_HandleAmmoPurchase(gentity_t *ent, gentity_t *activator, int price);
qboolean Survival_HandleWeaponOrGrenade(gentity_t *ent, gentity_t *activator, gitem_t *item, int price);
qboolean Survival_HandleWeaponUpgrade(gentity_t *ent, gentity_t *activator, int price) ;
qboolean Survival_HandleArmorPurchase(gentity_t *activator, gitem_t *item, int price);
qboolean Survival_HandlePerkPurchase(gentity_t *activator, gitem_t *item, int price);
int Survival_GetDefaultWeaponPrice(int weapon);
int Survival_GetDefaultPerkPrice(int perk);
void Touch_objective_info ( gentity_t * ent , gentity_t * other , trace_t * trace ) ;

#define PERK_CHOICE_TIMEOUT 8000
#define PERK_CHOICE_PROXIMITY_GRACE 1000

// Misc stuff
void TossClientItems_Survival(gentity_t *self, gentity_t *attacker);
void TossClientPowerups(gentity_t *self, gentity_t *attacker);
gentity_t *SelectSpawnPoint_AI ( gentity_t *player, gentity_t *ent, vec3_t origin, vec3_t angles ) ;
void AICast_TickSurvivalWave( void );
void AICast_SpawnGenericSurvivalPool( void );
void Survival_CheckWipe( void );
void Survival_TickExfil( void );
int Survival_CountActivePlayers( void );
void Survival_SetTimedMode( qboolean enabled );
void Survival_WarpToWave( int wave );

// Game-over sequence (all players fallen); see Survival_TickGameOver() in ai_cast_survival.c
typedef enum
{
	GAMEOVER_PHASE_NONE,
	GAMEOVER_PHASE_LINGER,   // let the death-fall play out; GAME OVER text + music start here
	GAMEOVER_PHASE_CAM1,
	GAMEOVER_PHASE_CAM2,
	GAMEOVER_PHASE_CAM3,     // holds here; restart countdown ticks on this angle
	GAMEOVER_PHASE_RESTART   // countdown hit 0, map_restart fired - latch so we don't refire
} gameOverPhase_t;

// Which flavor of the shared end-of-match sequence (Survival_TickGameOver) is playing.
typedef enum
{
	ENDING_NONE,
	ENDING_WIPE,     // all players fell - "GAME OVER"
	ENDING_EXFIL     // extraction countdown completed - "Successful Exfil!"
} endingType_t;

void Survival_TickGameOver( void );

// Friendly AI reinforcement call (func_invisible_user CALLS_REINFORCEMENTS spawnflag, see g_mover.c)
qboolean AICast_ReinforceAvailable( void );
void AICast_CallReinforcements( void );

// Mapper-configurable special-wave enemy pool (set via the "specialWaveType" key
// on the game_manager entity, e.g. "loper_special zombie_ghost")
#define MAX_SPECIAL_WAVE_TYPES 4
void Survival_ParseSpecialWaveTypes( const char *str );
qboolean AICast_IsSpecialWaveChar( int aiChar );

// Weapon-name lookup (survWeaponNames[] in g_survival_config.c) and a parser that turns a
// space-separated name list into a weapon_t[] pool; shared by .surv and per-box pool overrides.
qboolean Survival_WeaponNameToId( const char *name, weapon_t *out );
int Survival_ParseWeaponPool( const char *str, weapon_t *outPool, int maxCount, const char *sourceForLog );

// ---------------------------------------------------------------------------
// Wave table: per-map roster/weapon script for the new wave flow (see
// maps/sv_castle.survwave for an example). Loaded by Survival_LoadWaveTable()
// in g_survival_config.c, applied every wave by AICast_ApplyWaveTableComposition()
// in ai_cast_survival.c. Entirely optional - a map with no .survwave file gets
// numRows==0 and every character keeps using the legacy AICast_UpdateMaxActiveAI()
// ramp exactly as before. File syntax (one row per line, COM_ParseExt tokens):
//
//   wave <N>  <char>:<pct>:<weapons>  [<char>:<pct>:<weapons>] ...   // composition row
//   wave <N>  singletype <char>:0:<weapons>  [<char>:0:<weapons>] ...  // picks ONE at random
//   wave <N>  boss <char>:<count>[:<weapons>]  escort:<char>:<count>:<weapons>
//   default         <char>:<pct>:<weapons> ...          // post-table normal wave
//   singletype_pool <char>:0:<weapons>  ...              // post-table single-type roll
//   bossroll        protosoldier:<min>:<max>[:<weapons>]  escort:<char>:<count>:<weapons>
//
// <weapons> is a comma-separated weapon name list (see survWeaponNames[] in
// g_survival_config.c, e.g. "mauser,mp40"); a character's pool is just whatever that
// row lists - e.g. venom only needs "flamethrower" added starting from the wave it
// should unlock, no separate variant mechanism needed: giveweaponfull (reused as-is
// for this) already picks one name at random from the list. Omitting <weapons>
// entirely (just "char:count") leaves that character's existing .ai-script weapon
// alone instead of overriding it.
// ---------------------------------------------------------------------------
#define MAX_WAVE_ROWS           24
#define MAX_ROSTER_PER_ROW       6
#define MAX_WEAPONS_PER_ENTRY    4

typedef enum
{
	WAVEROW_COMPOSITION,   // weighted roster (pct of the global cap), like a normal wave
	WAVEROW_SINGLETYPE,    // this wave is 100% one random character out of its roster
	WAVEROW_BOSS           // fixed headcounts (not weighted): roster[0]=boss, roster[1]=escort
} waveRowKind_t;

typedef struct survRosterEntry_s
{
	AICharacters_t character;
	int amount;                                 // COMPOSITION: percent 0-100. BOSS: fixed headcount.
	weapon_t weapons[MAX_WEAPONS_PER_ENTRY];
	int numWeapons;
} survRosterEntry_t;

typedef struct survWaveRow_s
{
	int wave;                 // 1-based fixed wave number this row applies to (unused for defaultRow)
	waveRowKind_t kind;
	survRosterEntry_t roster[MAX_ROSTER_PER_ROW];
	int numRoster;
} survWaveRow_t;

typedef struct survWaveTable_s
{
	survWaveRow_t rows[MAX_WAVE_ROWS];
	int numRows;
	int maxFixedWave;              // highest "wave N" row loaded; waveCount beyond this is "post-table"

	survWaveRow_t defaultRow;      // post-table normal-wave composition ("default" line); kind is WAVEROW_COMPOSITION
	qboolean hasDefaultRow;

	survWaveRow_t singleTypePoolRow;   // post-table single-type roll pool ("singletype_pool" line); kind is WAVEROW_SINGLETYPE
	qboolean hasSingleTypePool;

	AICharacters_t bossEscortChar;
	weapon_t bossEscortWeapons[MAX_WEAPONS_PER_ENTRY];
	int numBossEscortWeapons;
	int bossProtoMin, bossProtoMax;
	weapon_t bossProtoWeapons[MAX_WEAPONS_PER_ENTRY];
	int numBossProtoWeapons;
	qboolean hasBossRoll;
} survWaveTable_t;

extern survWaveTable_t survWaves;

void Survival_LoadWaveTable( void );
const survWaveRow_t *Survival_FindFixedWaveRow( int wave );
void AICast_ApplyWaveTableComposition( void );
// struct cast_state_s (not the cast_state_t typedef) so this header doesn't need ai_cast.h -
// several files that include g_survival.h (g_main.c, g_items.c, g_combat.c, ...) don't.
void Survival_GiveWaveWeapons( gentity_t *ent, struct cast_state_s *cs );

// Per-character health/speed-scaling curve used by AICast_ApplySurvivalAttributes(); leave runSpeedCap at 0 to skip speed scaling for a character.
typedef struct survCharCurve_s
{
	int healthBaseEarly;
	int healthPerStep;
	int healthGrowthBase;
	float healthGrowthRate;
	int healthCap;      // 0 = no cap configured (still gated by g_survivalAiHealthCap)

	float runSpeedBase, runSpeedPerStep, runSpeedCap;
	float sprintSpeedBase, sprintSpeedPerStep, sprintSpeedCap;
	float crouchSpeedBase, crouchSpeedPerStep, crouchSpeedCap;
} survCharCurve_t;

// One g_survivalDifficulty tier of a character's AI skill values, used by BG_SetBehaviorForSurvival().
typedef struct survCharSkillTier_s
{
	float aimSkillBase, aimSkillCap;
	float aimAccuracyBase, aimAccuracyCap;
	float attackSkillBase, attackSkillCap;
	float aggressionBase, aggressionCap;
	float reactionTimeBase, reactionTimeFloor;
} survCharSkillTier_t;

typedef struct survCharSkill_s
{
	survCharSkillTier_t easy;   // g_survivalDifficulty 0
	survCharSkillTier_t hard;   // g_survivalDifficulty 1
} survCharSkill_t;

// One "model/skin:head" choice in a character's .surv skin pool (see survConfig_s.skinPool).
#define MAX_SURV_SKIN_POOL 16
typedef struct survSkinPair_s
{
	char skin[MAX_QPATH];
	char head[MAX_QPATH];
} survSkinPair_t;

// Survival balance config, loaded server-side only from maps/survival_default.surv + maps/<mapname>.surv - see g_survival_config.c.
typedef struct survConfig_s
{
	int prepareTime;
	int intermissionTime;
	int initialKillCountReq;
	int friendlySpawnTime;

	// % more enemies-alive-at-once and kills-required per connected player beyond the first; 0 = no player-count scaling.
	int playerScalePerExtraPct;

	int waveEliteGuard;
	int waveTrench;
	int waveBlackguard;
	int waveVenom;
	int waveProto;
	int waveWarriors;
	int waveHelga;
	int waveHeinrich;
	int waveLopers;
	int waveFlamers;
	int wavePriests;
	int waveXshepherds;

	int initialSoldiers;
	int initialTrench;
	int initialZombies;
	int initialFlamers;
	int initialWarriors;
	int initialProtos;
	int initialElites;
	int initialBlackguards;
	int initialVenoms;
	int initialLopers;
	int initialHelgas;
	int initialHeinrichs;
	int initialPriests;
	int initialXshepherds;

	int maxSoldiers, soldiersIncrease;
	int maxZombies, zombiesIncrease;
	int maxFlamers, flamersIncrease;
	int maxWarriors, warriorsIncrease;
	int maxElites, elitesIncrease;
	int maxTrench, trenchIncrease;
	int maxBlackguards, blackguardsIncrease;
	int maxHelgas, helgasIncrease;
	int maxHeinrichs, heinrichsIncrease;
	int maxLopers, lopersIncrease;
	int maxVenoms, venomsIncrease;
	int maxProtos, protosIncrease;
	int maxPriests, priestsIncrease;
	int maxXshepherds, xshepherdsIncrease;

	int specialWaveChance;
	int specialWaveMinStart;
	int specialWaveMinGap;
	int specialWaveMaxGap;
	int specialWaveCountInitial;
	int specialWaveCountIncrease;
	int specialWaveCountMax;

	// Global concurrent-AI cap for wave-table-governed characters (survWaveTable_t); unused
	// (falls back to the legacy per-type ramp) on a map with no .survwave file.
	int globalCapBase;             // alive at once for 1 player
	int globalCapPerPlayer;        // + this many per additional player

	// Post-table (wave > survWaves.maxFixedWave) random rotations - independent of the
	// loper specialWave* cooldown above. "Boss" wins when both would roll the same wave.
	int singleTypeRollMinGap, singleTypeRollMaxGap, singleTypeRollChancePct;
	int bossRollMinGap, bossRollMaxGap, bossRollChancePct;
	int bossEscortCount;          // escort headcount for a boss wave, fixed regardless of player count

	int ghostTeleportMinRange;
	int ghostTeleportMaxRange;
	int ghostTeleportDelay;

	int perksLimit;
	int perksLimitEngineer;
	int priceArmor;
	int priceWeaponUpgrade;
	int priceAmmoUpgraded;
	int priceRandomWeapon;
	int priceRandomPerk;

	int rwbSpinDuration;
	int rwbSpinIntervalMin;
	int rwbSpinIntervalMax;
	int rwbDecisionTime;
	int rwbBlinkStart;
	int rwbBlinkInterval;
	int rwbFloatHeight;
	int rwbBobHeight;
	int rwbBobSpeed;

	// Wave count where each character's health formula switches from linear to exponential; also used for the hard-mode rawSteps bonus below.
	int growthCurveWaveThreshold;

	// g_survivalDifficulty==1 padding added to rawSteps before the health formula runs: rawSteps += base + rawSteps/divisor.
	int hardStepsBonusBaseEarly, hardStepsBonusDivisorEarly;
	int hardStepsBonusBaseLate, hardStepsBonusDivisorLate;

	// Per-character health/speed curves, indexed by AICharacters_t; set via "<charname>.<field>" keys, e.g. "zombie_ghost.health_cap 300".
	survCharCurve_t charCurve[NUM_CHARACTERS];

	// Per-character AI skill tiers, indexed by AICharacters_t; set via "<charname>.easy_<field>"/"<charname>.hard_<field>" keys.
	survCharSkill_t charSkill[NUM_CHARACTERS];

	// Generic survival AI pool (see AICast_SpawnGenericSurvivalPool, ai_cast_survival.c). Set via
	// "<charname>.ainame <name>" and "<charname>.skins "skin1:head1 skin2:head2 ..."; empty = not opted in.
	char survAiName[NUM_CHARACTERS][MAX_QPATH];
	survSkinPair_t skinPool[NUM_CHARACTERS][MAX_SURV_SKIN_POOL];
	int numSkinPool[NUM_CHARACTERS];

	// -1 = no override; set via "weapon_price.<name> <price>" / "perk_price.<name> <price>".
	int weaponPrice[WP_NUM_WEAPONS];
	int perkPrice[NUM_PERKS];

	// Map-wide pool override; set via "random_weapon_pool". numRandomWeaponPool 0 = no override (see Survival_RandomBox_GetPool).
	weapon_t randomWeaponPool[MAX_RANDOM_WEAPON_POOL];
	int numRandomWeaponPool;

	// Game-over sequence (all players fallen), see gameOverPhase_t below.
	int gameoverLingerTime;        // ms, death-fall/GAME OVER text linger before cams start
	int gameoverCamHoldTime;       // ms, hold time on cam1 and cam2 each
	int gameoverCam3HoldTime;      // ms, hold on cam3 before the restart countdown begins
	int gameoverFadeTime;          // ms, screen fade to/from black on each camera cut
	int gameoverCountdown;         // seconds counted down on cam3 before map_restart
	char gameoverMusic[MAX_QPATH]; // mu_play track on wipe; empty = no music
	char exfilMusic[MAX_QPATH];    // mu_play track on a successful extraction (trigger_exfil); empty = no music
} survConfig_t;

extern survConfig_t survCfg;

// Loads survCfg; call once before anything reads it (currently: top of AICast_InitSurvival).
void Survival_LoadConfig( void );


// Survival parameters
typedef struct svParams_s
{
	// not loaded
	int activeAI[NUM_CHARACTERS];
	int survivalKillCount;
	int maxActiveAI[NUM_CHARACTERS];
	int waveCount;
	int waveKillCount;
	int killCountRequirement;

	// Lopers' own private wave tally - increments on every wave transition, counted or
	// not, so their cooldown/count-scaling stays based on elapsed game time even though
	// an uncounted loper wave itself never advances waveCount. See AICast_TickSurvivalWave.
	int lopersWaveTally;

	int playerCount;          // connected, non-spectator, non-bot clients - snapshotted at wave start
	float playerCountScale;   // 1.0 + (playerCount-1) * playerScalePerExtraPct/100 - snapshotted at wave start

	int spawnedThisWave;
	int spawnedThisWaveFriendly;
	qboolean wavePending;
    int waveChangeTime;
	qboolean waveInProgress;
	qboolean timedMode;
	qboolean waveWarpPending;

	// Stall watchdog (g_survivalDebug) - see AICast_SurvivalWatchdog() in ai_cast_survival.c.
	int lastProgressTime;     // level.time a wave kill was last registered; reset on wave start and on every kill
	int nextStallDumpTime;    // level.time the watchdog may next dump state, 0 = ready now

	qboolean specialWaveActive;
	int lastSpecialWave;
	qboolean forceSpecialWaveNext;       // dev/test override, set by "forcespecialwave" client command

	int specialWaveTypes[MAX_SPECIAL_WAVE_TYPES];  // AICharacters_t pool, mapper-configurable
	int numSpecialWaveTypes;
	int currentSpecialWaveType;                    // AICharacters_t featured in the active special wave

	// True for the duration of an uncounted loper special wave: waveCount/PERS_WAVES are
	// frozen (see AICast_TickSurvivalWave) and the HUD shows "SPECIAL" instead of a number.
	qboolean waveIsUncounted;

	// The wave-table row resolved for the CURRENT wave (fixed 1-N row, or whichever of
	// default/singletype/boss the post-table roll picked) - resolved once per wave start
	// in AICast_TickSurvivalWave, read by both AICast_ApplyWaveTableComposition() and
	// Survival_GiveWaveWeapons() so every spawn this wave sees the same roster/weapons.
	survWaveRow_t currentWaveRow;
	qboolean hasCurrentWaveRow;

	// Post-table rotations (see survWaveTable_t) - independent bookkeeping from the
	// specialWave*/loper fields above, so none of these three systems shares a budget.
	qboolean singleTypeRollActive;
	AICharacters_t currentSingleTypeRollChar;
	int lastSingleTypeRoll;

	qboolean bossRollActive;
	int currentBossProtoCount;
	int lastBossRoll;

	qboolean waveGameOver;              // all players died mid-wave, game over triggered

	// trigger_exfil extraction (Survival_TickExfil); endingType picks the game-over sequence's text/music
	endingType_t endingType;
	qboolean exfilActive;              // extraction countdown currently running
	qboolean exfilRequireAll;          // triggering brush had the ALLPLAYERS spawnflag - every active player must be in a zone
	int exfilStartTime;                // level.time the countdown began
	int exfilDuration;                 // ms, taken from the triggering brush's "wait" key
	int exfilCountdownShown;           // last whole-second centerprinted during the countdown, -1 = none yet
	int exfilWaitShown;                // last in-zone count we printed an ALLPLAYERS "waiting" message for, -1 = none
	int exfilPlayersInZone;            // players holding a zone as of the last tick
	char exfilBanner[768];             // "Successful Exfil! / Survived: ..." text, built once on completion
	gitem_t *exfilItem;
	qboolean exfilItemMissingShown;
	qboolean exfilNeedActivation;
	int exfilPromptTime;
	qboolean exfilReturnShown;

	// Game-over sequence state, see gameOverPhase_t and Survival_TickGameOver().
	gameOverPhase_t gameOverPhase;
	int gameOverPhaseTime;              // level.time the current phase started
	int gameOverCountdownShown;         // last whole-second value centerprinted on cam3, -1 = none yet
	vec3_t gameOverCamOrigin;           // active camera origin/angles for the current phase (CAM1-CAM3)
	vec3_t gameOverCamAngles;
	qboolean gameOverCamValid;          // qfalse if the map has no gameover_camN ent for this phase - skip the view-lock, just hold the timer
	qboolean gameOverFadeInSent;        // one-shot latch: has the fade-back-from-black been sent for the current cam phase yet
	qboolean gameOverFadeOutSent;       // one-shot latch: has the fade-to-black-before-the-next-cut been sent for the current cam phase yet (CAM1/CAM2 only)
	int gameOverMsgRefreshTime;         // level.time the "All players have fallen" centerprint was last (re)sent, 0 = not sent yet this sequence

	float soldierExplosiveDmgBonus;

} svParams_t;

extern svParams_t svParams;

#endif // __G_SURVIVAL_H__
