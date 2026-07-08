#pragma once

#include "ootmm/Camc.hpp"
#include "ootmm/Runtime.hpp"
#include "Rando/Types.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ootmm::twos2h {

bool LoadPcSeedFile(const std::filesystem::path& path);
[[nodiscard]] bool HasPcSeed();
void NotifyCheckCollected(const std::string& checkId);
void NotifyRandomizerCheckCollected(RandoCheckId check);
// Server /unlock-all: complete every seed check in scope ("oot", "mm", or "all") through the normal
// collection pipeline; queued local items are delivered silently so a bulk unlock does not flood
// get-item cutscenes.
void OotmmUnlockAllChecks(const std::string& scope);

// 2S2H RandoCheckId -> OoTMM checkId reverse map, filled by SyncSeedToRandoSaveChecks. Preferred over
// the 2S2H check NAME, which for checks resolved by physical identity / the curated map is not an
// OoTMM alias and silently misses (mirror of the SoH OoT-side fix).
void RegisterRcToCheckId(RandoCheckId rc, const std::string& checkId);
void ClearRcToCheckIdMap();
// 2S2H RandoCheckId -> OoTMM checkId (nullptr when the rc is not an OoTMM-owned check).
[[nodiscard]] const std::string* CheckIdForRc(RandoCheckId rc);
// The REAL OoTMM item name placed on an OoTMM-owned check (nullptr otherwise); shop textboxes show
// this instead of the cosmetic representative's native name.
[[nodiscard]] const char* OotmmShopItemName(RandoCheckId rc);
// Same, keyed by OoTMM checkId — for checks with no native RC (e.g. lottery nights 2/3).
[[nodiscard]] const char* OotmmCheckItemNameById(const char* checkId);
// The OoTMM placement behind a natively-detected check (nullptr when not OoTMM-owned).
[[nodiscard]] const ItemPlacement* OotmmPlacementForRc(RandoCheckId rc);
// What a check LOOKS like: og cloakTraps parity — traps disguise as a deterministic major
// item from the seed so the player wants to pick them up; the real item id otherwise.
[[nodiscard]] const std::string& OotmmVisualItemId(const ItemPlacement& placement, const Seed& seed);
// og OoTMM's junk classification (item_buy_fast.c isItemFastBuy): items presented without a
// textbox — just the pickup fanfare and the model flashing above Link's head. Everything else
// gets the full get-item prompt. Matched on the OoTMM item-id suffix so OOT_/MM_/SHARED_
// variants classify identically, exactly like og's per-game GI tables.
[[nodiscard]] bool OotmmIsFastBuyItemId(const std::string& itemId);
// Presentation handshake between the native check pickup (CheckQueue) and the grant adapter:
// the pickup announces the REAL OoTMM item immediately and marks the check presented; the
// grant that ootmm_core delivers a few frames later consumes the mark and applies silently,
// so no item is announced twice.
void OotmmMarkCheckPresented(const std::string& checkId);
[[nodiscard]] bool OotmmConsumeCheckPresented(const std::string& checkId);
// Exact native MM art for an OoTMM item id (SHARED_/OOT_ resolve to the MM twin), or nullopt.
// Single resolver shared by the ground draw and the decoy/prompt draw so they never disagree.
[[nodiscard]] std::optional<RandoItemId> OotmmExactDrawRI(const std::string& itemId);
// Draws the REAL foreign (OoT) model for a check whose placed item has no exact MM art (its
// stored RandoItemId is only a CAMC-category stand-in — the old "everything Major looks like a
// hookshot" bug). Returns true when it drew; caller falls through to the native draw otherwise.
[[nodiscard]] bool OotmmDrawForeignRcModel(RandoCheckId rc, struct PlayState* play);
// True when the native 2S2H rando path resolved this OoTMM check to a RandoCheckId (and thus
// detects + drops it itself). The OoTMM xflag fallback layers skip such checks: exactly one owner.
[[nodiscard]] bool CheckHasNativeRc(const std::string& checkId);
// OoTMM crossAge: true while Link is ADULT inside MM (age carried from OoT by the
// handoff, gated on the seed's crossAge setting). Drives the adult player visuals.
void SetLinkAdultInMm(bool adult);
[[nodiscard]] bool IsLinkAdultInMm();

[[nodiscard]] std::optional<uint32_t> FindNativeEntranceOverride(uint32_t entranceIndex);
// Same lookup but keeps extended (>0xFFFF) OoTMM targets; resolve them via ResolveMmEntrance.
[[nodiscard]] std::optional<uint32_t> FindMmEntranceOverrideRaw(uint32_t entranceId);
[[nodiscard]] bool QueueRemoteGiveItemJson(const std::string& jsonText);
std::size_t PumpQueuedItems(std::size_t maxItems = 16);
[[nodiscard]] std::vector<NetworkEvent> DrainOutboundEvents();
[[nodiscard]] std::vector<std::string> DrainOutboundAnchorPackets();
// Queue an already-serialized packet line (e.g. a PvP hit) for the next outbox flush.
void QueueOutboundRawPacket(std::string packet);
std::size_t PumpFilePacketBridge(const std::filesystem::path& inboxPath, const std::filesystem::path& outboxPath);
[[nodiscard]] const Runtime* ActiveRuntime();
// Mutable access for state that must persist in the runtime ledger (session values).
[[nodiscard]] Runtime* ActiveRuntimeMutable();

// Filesystem-safe, per-seed identifier (settings hash, else seed id; <=32 chars).
// Empty when no PC seed is loaded. Used to scope the save folder per seed so each
// OoTMM seed keeps its own MM save files (mirror of the SoH side).
[[nodiscard]] std::string ActiveSeedTag();

// --- Cross-game coordinator support ---------------------------------------
// Mirror of the SoH side: carry shared OoTMM progress across a save-and-relaunch
// handoff and signal the coordinator when the player crosses a load zone back
// into OoT.
void RestoreRuntimeStateFromFile(const std::filesystem::path& statePath);
void SaveRuntimeStateToFile(const std::filesystem::path& statePath);

// Re-run the idempotent shared / cross-game regrants against the current in-memory runtime, AND replay any
// grant not yet confirmed by a native save (recovering an item the save lost). Call on every save load.
void ReconcileRuntimeOnLoad();

// Persistence for seeds loaded WITHOUT the launcher: restores saves/ootmm-<tag>/state.json and
// registers the coordinator's ledger hooks; no-op when the coordinator is active. Call after a manual seed load.
void EnableStandalonePersistence();

// True (and consumes one) while grants queued by the load-time reconcile are still draining;
// the grant adapter applies them silently — they are re-deliveries the player already saw.
[[nodiscard]] bool OotmmConsumeSilentReplayGrant();
void OotmmClearSilentReplayBudget();
void OotmmAddSilentReplayBudget(std::size_t count);

// Mark all grants applied since the last save as durable. MUST be called right after a native save writes
// gSaveContext and BEFORE the ledger is persisted, so the ledger never records a saved grant as pending.
void ConfirmGrantsOnSave();
[[nodiscard]] std::optional<CrossGameTransition> FindCrossGameTransition(uint32_t fromNativeId);
[[nodiscard]] bool EmitCrossGameTransition(const CrossGameTransition& transition,
                                           const std::filesystem::path& statePath,
                                           const std::filesystem::path& outboxPath);

// Marks every MM-side OoTMM check as shuffled in 2S2H's RANDO_SAVE_CHECKS (with a
// placeholder item) so 2S2H's native check-detection recognizes them; ootmm_core then
// delivers the real item. Call on file create / save load (after SAVETYPE_RANDO is set).
void SyncSeedToRandoSaveChecks();

// Translates the OoTMM seed's MM-side gameplay settings into 2S2H's native rando options
// / save flags / behavior CVars (moon access, pre-activated owls, moon-crash save, cleared
// dungeon state, stray-fairy reward gate), mirroring the SoH RSK_ translation on the OoT
// side. Call on save load (idempotent; covers both the cross-game boot and normal loads).
void ApplyOotmmWorldSettings();

// Cross-game moon-access condition (specialConds.MOON). Satisfied() counts the enabled item
// families from the runtime ledger (items collected in either game); Evaluate() re-applies
// the native moon gate from it — call after each grant so the moon opens without a reload.
[[nodiscard]] bool Ootmm2s2hMoonConditionSatisfied();
void Ootmm2s2hEvaluateMoonCondition();

// Clock shuffle (Ootmm2s2hClocks.cpp): refresh the cached owned-half-day mask after a
// clock item grant so the time gate honors it immediately.
void InvalidateClockOwnership();

// og progressiveClock naming: the display name of the half-day a clock grant unlocks
// ("Clock (Night 1)"). Call from ApplyGrant BEFORE the grant is recorded; empty when the
// id is not a clock or no seed is active.
[[nodiscard]] std::string ResolveGrantedClockName(const std::string& itemId);

// CSMC agony gate (og OoTMM csmc=agony, mirroring the OoT side): before the Stone of Agony
// is obtained every container renders as MAJOR ("could be anything" gold); once obtained the
// texture matches contents. Identity for csmc=always/never or non-OoTMM saves. Evaluated
// live at draw time so obtaining the stone mid-session reveals immediately.
[[nodiscard]] RandoItemType Ootmm2s2hCsmcEffectiveType(RandoItemType nativeType);

// og csmc NORMAL rule: once contents are revealed, junk-category checks render as the fully
// VANILLA container (og never highlights junk). False during the gold-until-agony phase and
// for non-OoTMM saves/checks — callers then use their normal CSMC texture path.
[[nodiscard]] bool Ootmm2s2hCheckIdIsVanillaJunk(const std::string& checkId);
[[nodiscard]] bool Ootmm2s2hRcIsVanillaJunk(RandoCheckId rc);

// og csmc_chest.c csmcEnabledActor: contents-reveal active (csmc=always, or agony WITH the
// stone; never/Moon Goron Trial excluded).
[[nodiscard]] bool Ootmm2s2hChestCsmcActive(int16_t sceneId);
// Gold "could be anything" phase (csmc=agony pre-stone). Project rule: ALL containers,
// chests included, read MAJOR gold until the Stone of Agony reveals contents.
[[nodiscard]] bool Ootmm2s2hChestGoldPhase(int16_t sceneId);
// The og chest-art category of the OoTMM placement behind a native rc; nullopt when the rc
// is not an OoTMM-owned check (native/vanilla behavior applies).
[[nodiscard]] std::optional<ootmm::CamcCategory> Ootmm2s2hChestCamc(RandoCheckId rc);

} // namespace ootmm::twos2h
