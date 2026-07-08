#include "2s2h/Enhancements/Ootmm/Ootmm2s2hBoot.h"

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hEntrances.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"
#include "ootmm/BootConfig.hpp"

#include <libultraship/bridge/consolevariablebridge.h>
#include <spdlog/spdlog.h>

#include <cstdlib>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <string>

namespace ootmm::twos2h {
namespace {

bool gActive = false;
ootmm::BootConfig gBoot;

} // namespace

void InitOotmmCoordinator() {
    // Called explicitly before menu setup (so menu gating can read the boot config)
    // AND via the ShipInit registration below; only the first call may run — a second
    // pass would re-register the game hooks.
    static bool initialized = false;
    if (initialized) {
        return;
    }
    initialized = true;

    const char* configPath = std::getenv("OOTMM_BOOT_CONFIG");
    if (configPath == nullptr || configPath[0] == '\0') {
        return;
    }

    const auto config = ootmm::LoadBootConfigFromFile(std::filesystem::path(configPath));
    if (!config.has_value()) {
        return;
    }

    gBoot = *config;
    gActive = true;
    SPDLOG_INFO("[OoTMM] coordinator boot config loaded: allowDebugMenus={}", gBoot.allowDebugMenus);

    if (!gBoot.inboxPath.empty()) {
        CVarSetString("gOotmm.PacketBridgeInboxPath", gBoot.inboxPath.c_str());
    }
    if (!gBoot.outboxPath.empty()) {
        CVarSetString("gOotmm.PacketBridgeOutboxPath", gBoot.outboxPath.c_str());
    }
    // Co-op presence channel (ephemeral last-value files; empty = presence disabled).
    CVarSetString("gOotmm.PresenceOutPath", gBoot.presenceOutPath.c_str());
    CVarSetString("gOotmm.PresenceInPath", gBoot.presenceInPath.c_str());

    // Verify self-test: "verify" from the OoT stage arms MM's collect stage; this run only, never persisted.
    CVarSetString("gOotmm.SelftestReportPath", gBoot.selftestReportPath.c_str());
    CVarSetString("gOotmm.SelftestMode", gBoot.selftestMode == "verify" ? "collect"
                                         : gBoot.selftestMode.empty()  ? "audit"
                                                                       : gBoot.selftestMode.c_str());
    CVarSetInteger("gOotmm.Selftest",
                   (!gBoot.selftestReportPath.empty() && gBoot.selftestMode != "" && gBoot.selftestMode != "audit")
                       ? 1
                       : 0);

    if (!gBoot.seedPath.empty()) {
        CVarSetString("gOotmm.PCSeedPath", gBoot.seedPath.c_str());
        if (LoadPcSeedFile(std::filesystem::path(gBoot.seedPath))) {
            RestoreRuntimeStateFromFile(std::filesystem::path(gBoot.statePath));

            // Reconcile on every save load: re-run the idempotent shared/cross-game regrants against the
            // restored runtime so a completed check's cross-game/shared items are re-queued if not yet
            // present. Idempotent, so it is safe on normal loads too.
            GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSaveLoad>(
                [](s16 /*fileNum*/) { ReconcileRuntimeOnLoad(); });

            // Re-evaluate the cross-game moon condition on every scene load. A grant that
            // completes the count may not be in the ledger at grant time (it is recorded just
            // after the adapter runs), so the scene seam guarantees the gate is up to date by
            // the time the player can reach the Clock Tower top.
            GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSceneInit>(
                [](s16 /*sceneId*/, s8 /*spawnNum*/) { Ootmm2s2hEvaluateMoonCondition(); });

            // Persist the cross-game runtime ledger on every MM cycle/owl save (not only on
            // portal transitions), so an item collected for OoT and then saved-and-exited normally
            // survives the next launch. Mirrors the SoH OnSaveFile hook. AfterEndOfCycleSave is
            // MM's save-completion hook (no OnSaveFile equivalent in 2S2H).
            const std::string ledgerStatePath = gBoot.statePath;
            GameInteractor::Instance->RegisterGameHook<GameInteractor::AfterEndOfCycleSave>(
                [ledgerStatePath]() {
                    if (HasPcSeed() && !ledgerStatePath.empty()) {
                        // The .sav was just written, so every grant so far is now durable: confirm them
                        // BEFORE persisting the ledger, so the ledger never records a saved grant as an
                        // unconfirmed one (which the load-time reconcile would replay and double-grant).
                        ConfirmGrantsOnSave();
                        SaveRuntimeStateToFile(std::filesystem::path(ledgerStatePath));
                    }
                });
        }
    }
}

const std::string& RuntimeStatePath() {
    return gBoot.statePath;
}

bool CoordinatorActive() {
    return gActive;
}

bool CoordinatorAllowDebugMenus() {
    // Launcher Debug/Cheats toggle is the sole authority: debug menus stay hidden in standalone runs too.
    return gActive && gBoot.allowDebugMenus;
}

Game CoordinatorBootGame() {
    return gActive ? gBoot.bootGame : Game::Mm;
}

std::optional<uint32_t> CoordinatorBootEntrance() {
    return gActive ? gBoot.bootEntrance : std::nullopt;
}

std::optional<uint32_t> CoordinatorOotAge() {
    return gActive ? gBoot.ootAge : std::nullopt;
}

bool HandleCrossGameTransition(uint32_t fromNativeEntrance) {
    if (!gActive) {
        return false;
    }

    const auto transition = FindCrossGameTransition(fromNativeEntrance);
    if (!transition.has_value()) {
        return false;
    }

    return EmitCrossGameTransition(*transition, std::filesystem::path(gBoot.statePath),
                                   std::filesystem::path(gBoot.outboxPath));
}

} // namespace ootmm::twos2h

static void RegisterOotmmCoordinator() {
    ootmm::twos2h::InitOotmmCoordinator();
}

static RegisterShipInitFunc initFuncOotmmCoordinator(RegisterOotmmCoordinator);

// --- Cross-game boot-into-entrance -----------------------------------------
// When the coordinator hands this MM launch a boot entrance (a save-and-relaunch
// handoff from OoT through the Mask Shop <-> Clock Tower portal), boot straight
// into Play at that entrance instead of stopping at the title / file-select menu.
// Mirrors the proven BootToWarpPoint flow (DeveloperTools/WarpPoint.cpp): build the
// OoTMM rando save in memory and load directly into the world at the handoff
// entrance. Shared OoTMM progress (checks/items) is already restored by
// InitOotmmCoordinator via the runtime state file. The decomp headers are included
// here, after all the C++ above, so they don't affect that code.
extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "overlays/gamestates/ovl_select/z_select.h"
#include "overlays/gamestates/ovl_title/z_title.h"
extern PlayState* gPlayState;
extern SaveContext gSaveContext;
extern GameState* gGameState;
}

namespace ootmm::twos2h {

void FlushGameSave() {
    // Persist MM-local progress to the owl-save slot so the next return to MM (a fresh
    // process boot) can reload it instead of starting from a wiped save. Mirrors the
    // native owl-save sequence (z_message.c MSGMODE_OWL_SAVE_0). 2S2H's flashrom write is
    // synchronous — when this returns the JSON is on disk — so the launcher needs no
    // completion handshake (it learns of the handoff only from the transition packet, which
    // EmitCrossGameTransition appends AFTER this call). Pass an EXPLICIT slot 0 (FILE_1)
    // rather than indexing the page tables by gSaveContext.fileNum, so this path stays correct
    // no matter what sentinel the boot leaves in fileNum.
    if (gPlayState == nullptr) {
        return;
    }
    gSaveContext.save.isOwlSave = true;
    // 2S2H's SaveManager only persists an owl save whose file magic (newf) is "ZELDA3"
    // (IS_VALID_FILE); for any other value it ERASES the slot instead of writing it. The OoTMM
    // boot builds the save via Sram_InitNewSave, whose default playerData leaves newf all-zero
    // (the magic is normally written only by the file-select create path the boot bypasses) — so
    // without this stamp the owl save was silently deleted and MM reset on every return. Stamp it
    // BEFORE func_8014546C, which copies the save into the SRAM buffer AND recomputes the checksum.
    gSaveContext.save.saveInfo.playerData.newf[0] = 'Z';
    gSaveContext.save.saveInfo.playerData.newf[1] = 'E';
    gSaveContext.save.saveInfo.playerData.newf[2] = 'L';
    gSaveContext.save.saveInfo.playerData.newf[3] = 'D';
    gSaveContext.save.saveInfo.playerData.newf[4] = 'A';
    gSaveContext.save.saveInfo.playerData.newf[5] = '3';
    Play_SaveCycleSceneFlags(gPlayState);
    func_8014546C(&gPlayState->sramCtx);
    Sram_SetFlashPagesOwlSave(&gPlayState->sramCtx, gFlashOwlSaveStartPages[0], gFlashOwlSaveNumPages[0]);
    Sram_StartWriteToFlashOwlSave(&gPlayState->sramCtx);
}

} // namespace ootmm::twos2h

namespace {

void OotmmBootIntoEntrance(std::optional<uint32_t> rawEntranceId) {
    // Boot-time path (gPlayState == NULL): load the persisted MM save if one exists,
    // otherwise manufacture a fresh save, then load straight into Play at the handoff
    // entrance. Mirrors WarpPoint::Warp()'s boot branch.
    //
    // rawEntranceId empty = coordinator boot without a handoff target: boot straight into the save
    // at its own entrance (the MM main menu must never appear in an OoTMM session).
    //
    // Loading is what makes "switching OoT<->MM saves MM" work: FlushGameSave wrote the full
    // SaveContext to the owl-save slot on the way out; the owl-save read returns 0 when a
    // valid save exists (-1 = first-ever MM entry). The buffer must be static — SAVE_BUFFER_SIZE
    // is 128 KB.
    static u8 sBootSaveBuf[SAVE_BUFFER_SIZE];
    bool loaded = false;
    if (SysFlashrom_ReadData(sBootSaveBuf, gFlashOwlSaveStartPages[0], gFlashOwlSaveNumPages[0]) == 0) {
        // The owl save persists exactly offsetof(SaveContext, fileNum) bytes (everything in
        // .save + eventInf, up to but excluding fileNum). Restore them; everything after
        // fileNum (gameMode, sceneLayer, cycleSceneFlags) is reconstructed below.
        memcpy(&gSaveContext, sBootSaveBuf, offsetof(SaveContext, fileNum));
        // Only adopt the persisted save if it is an OoTMM rando save. This guards against
        // loading a leftover vanilla 2S2H owl save from the shared file-1 slot; per-seed save
        // folders (which would fully isolate OoTMM saves) are a separate follow-up. When
        // rejected we fall through to the fresh setup, which overwrites these bytes.
        if (gSaveContext.save.shipSaveInfo.saveType == SAVETYPE_RANDO) {
            gSaveContext.save.isOwlSave = false; // force-spawn at the handoff entrance, not an owl warp
            loaded = true;
        }
    }

    if (!loaded) {
        // First MM entry for this session: fresh save with the rando day/time/form defaults.
        Sram_InitNewSave();
        // Sram_InitNewSave's default playerData leaves newf all-zero, which 2S2H's SaveManager
        // treats as an invalid file (it would refuse + erase the owl save on flush). Stamp the
        // valid "ZELDA3" magic so this manufactured save is a real file from creation.
        gSaveContext.save.saveInfo.playerData.newf[0] = 'Z';
        gSaveContext.save.saveInfo.playerData.newf[1] = 'E';
        gSaveContext.save.saveInfo.playerData.newf[2] = 'L';
        gSaveContext.save.saveInfo.playerData.newf[3] = 'D';
        gSaveContext.save.saveInfo.playerData.newf[4] = 'A';
        gSaveContext.save.saveInfo.playerData.newf[5] = '3';
        gSaveContext.save.time = CLOCK_TIME(8, 0);
        gSaveContext.save.day = 1;
        gSaveContext.save.cutsceneIndex = 0;
        gSaveContext.save.playerForm = PLAYER_FORM_HUMAN;
        gSaveContext.save.linkAge = 0;
        for (size_t i = 0; i < ARRAY_COUNT(gSaveContext.eventInf); i++) {
            gSaveContext.eventInf[i] = 0;
        }
    }

    // Always reconstruct the live cycle scene flags from the persisted permanents — this is
    // exactly what native Sram_OpenSave does (the owl save folds in-cycle progress INTO the
    // permanents and does not store cycleSceneFlags, so this restores progress rather than
    // clobbering it). Runtime-only fields after fileNum are set here, not via the memcpy.
    gSaveContext.gameMode = GAMEMODE_NORMAL;
    gSaveContext.sceneLayer = 0;
    // og OoTMM's Play_FastInit force-zeroes the pending cutscene on EVERY MM boot (play.c:
    // gSave.cutscene = 0; nextCutscene = 0). A stale/pending cutscene index here (fresh save
    // OR a loaded one) drives the Termina first-entry camera pan and other entry cutscenes.
    gSaveContext.save.cutsceneIndex = 0;
    gSaveContext.nextCutsceneIndex = 0;
    for (size_t i = 0; i < ARRAY_COUNT(gSaveContext.cycleSceneFlags); i++) {
        gSaveContext.cycleSceneFlags[i].chest = gSaveContext.save.saveInfo.permanentSceneFlags[i].chest;
        gSaveContext.cycleSceneFlags[i].switch0 = gSaveContext.save.saveInfo.permanentSceneFlags[i].switch0;
        gSaveContext.cycleSceneFlags[i].switch1 = gSaveContext.save.saveInfo.permanentSceneFlags[i].switch1;
        gSaveContext.cycleSceneFlags[i].clearedRoom = gSaveContext.save.saveInfo.permanentSceneFlags[i].clearedRoom;
        gSaveContext.cycleSceneFlags[i].collectible = gSaveContext.save.saveInfo.permanentSceneFlags[i].collectible;
    }

    // OoTMM crossAge: keep Link's OoT age inside MM. Only when the seed enables crossAge;
    // otherwise MM stays child (vanilla semantics). The age rides the handoff packet ->
    // BootConfig; while inside MM it cannot change, so a boot-time latch is sufficient.
    if (const std::optional<uint32_t> age = ootmm::twos2h::CoordinatorOotAge(); age.has_value()) {
        bool crossAge = false;
        if (const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime()) {
            if (const ootmm::Seed* seed = runtime->ActiveSeed()) {
                crossAge = seed->GetBoolSetting("crossAge");
            }
        }
        ootmm::twos2h::SetLinkAdultInMm(crossAge && *age == 0);
    }

    // The handoff target may be an OoTMM EXTENDED entrance (a shuffled grotto entry/exit in
    // MM). Resolve it now — after the save restore above so the grotto respawn/content side
    // effects land on the final SaveContext — into the native entrance the load below uses.
    // No handoff target -> the save's own stored entrance (fresh saves get OnFileCreate's seed-start entrance).
    const uint32_t entranceId =
        rawEntranceId.has_value()
            ? static_cast<uint32_t>(static_cast<uint16_t>(ootmm::twos2h::ResolveMmEntrance(*rawEntranceId, nullptr)))
            : static_cast<uint32_t>(static_cast<uint16_t>(gSaveContext.save.entrance));

    // Dummy file num (0xFE) bypasses MapSelect's debug-save wipe (it only re-inits when
    // fileNum == 0xFF). Then fire the hooks: ONLY on a fresh save do we run OnSaveInit, which
    // triggers OoTMM's OnFileCreate (SAVETYPE_RANDO + first-cycle world setup that also strips
    // sword & shield and resets the entrance) — running it on a loaded save would wipe restored
    // progress. Both paths fire OnSaveLoad to (idempotently) re-mark the OoTMM checks shuffled.
    gSaveContext.fileNum = 0xFE;
    MapSelect_LoadGame((MapSelectState*)gGameState, entranceId, 0);
    // Land on the REAL file-1 slot, not the 0xFF debug sentinel: 0xFF makes every native
    // persistence path no-op AND SavingEnhancements_CanSave() hard-fail (its debug-save guard),
    // which killed the whole pause-save prompt (B on the pause menu did nothing). Slot 0 is
    // the same slot FlushGameSave targets explicitly, and the per-seed save folder isolates it
    // from any vanilla 2S2H saves.
    gSaveContext.fileNum = 0;
    if (!loaded) {
        GameInteractor_ExecuteOnSaveInit(gSaveContext.fileNum);
    }
    GameInteractor_ExecuteOnSaveLoad(gSaveContext.fileNum);

    // Land at the cross-game handoff entrance (Clock Tower from Clock Town) regardless of
    // where the loaded save or OnFileCreate would otherwise spawn; entrance-less boots keep that spawn.
    if (rawEntranceId.has_value()) {
        gSaveContext.save.entrance = (s32)entranceId;
    }
}

} // namespace

static bool sBooted = false;

static void RegisterOotmmBootIntoEntrance() {
    // Re-arm the boot across in-process resets: the moon crash ends on the title flow, and
    // og semantics restart the cycle — the next console-logo visit must boot the seed again
    // (the owl save written by MoonCrashSave carries the progress; the day>=4 recovery in
    // Ootmm2s2hClocks lands it on the first owned half-day). Cleared only once gameplay is
    // actually running so the logo state can never double-boot within one visit.
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnGameStateUpdate>([]() {
        if (gPlayState != nullptr) {
            sBooted = false;
        }
    });
    COND_HOOK(OnConsoleLogoUpdate, true, []() {
        if (sBooted || !ootmm::twos2h::CoordinatorActive()) {
            return;
        }
        // MM main menu is never reachable in an OoTMM session: boot into the handoff entrance, or the save's own spawn.
        const std::optional<uint32_t> entrance = ootmm::twos2h::CoordinatorBootEntrance();
        // Wait for the console logo to finish fading before swapping gamestate.
        ConsoleLogoState* consoleLogoState = (ConsoleLogoState*)gGameState;
        if (!consoleLogoState->exit) {
            return;
        }
        sBooted = true;
        // Normally seeded by the opening / Play_Init, which we skip.
        Rand_Seed(osGetTime());
        gSaveContext.seqId = NA_BGM_DISABLED;
        gSaveContext.ambienceId = AMBIENCE_ID_DISABLED;
        OotmmBootIntoEntrance(entrance);
    });
}

static RegisterShipInitFunc initFuncOotmmBootIntoEntrance(RegisterOotmmBootIntoEntrance);
