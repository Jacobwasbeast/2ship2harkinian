// OoTMM clock shuffle (settings.clocks): the six half-days (Day/Night 1-3) are ITEMS
// (MM_CLOCK1..MM_CLOCK6). Time only flows through half-days whose clock the player owns;
// entering an un-owned half-day SKIPS time forward to the next owned one, and past the
// last owned clock the day becomes 4 — the natural moon crash (moonCrash=cycle then
// restarts the cycle without resetting items). Faithful port of OoTMM's
// mm/ovl/actors/En_Test4/En_Test4.c EnTest4_TimeSkip / EnTest4_CheckTimeSkip; ownership
// is derived from the shared runtime ledger (grant counts of MM_CLOCK1..6), so it is
// durable and survives reboots and cross-game handoffs with no extra save plumbing.

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hEntrances.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"

#include "ootmm/Runtime.hpp"

#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>
#include <vector>

extern "C" {
#include "z64actor.h"
#include "variables.h"
#include "functions.h"
void Interface_NewDay(PlayState* play, s32 day);
void Environment_NewDay(EnvironmentContext* envCtx);
void Interface_StartMoonCrash(PlayState* play);
// Player_InCsMode comes from functions.h (bool return).
}

extern "C" PlayState* gPlayState;

namespace {

const char* const kClockItemIds[6] = {
    "MM_CLOCK1", "MM_CLOCK2", "MM_CLOCK3", "MM_CLOCK4", "MM_CLOCK5", "MM_CLOCK6",
};

// Cached owned-half-day bitmask (bit i == half-day i owned). 0x3f when the seed does
// not shuffle clocks (all time open, vanilla behavior). Invalidated on load and on grant.
uint8_t gHalfDaysMask = 0x3f;
bool gHalfDaysDirty = true;

uint8_t OwnedHalfDays() {
    if (gHalfDaysDirty) {
        gHalfDaysDirty = false;
        gHalfDaysMask = 0x3f;
        const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
        if (seed != nullptr && seed->GetBoolSetting("clocks", false)) {
            // og OoTMM semantics (oot/save.c + item/progressive.c): unless clocks are
            // 'separate' items, the player STARTS owning one half-day — Day 1 for ascending,
            // Night 3 for descending (that's why only five clocks are in the pool) — and each
            // progressive MM_CLOCK grants the next un-owned half-day in that direction.
            // Deriving 0 owned half-days on a fresh save skipped time straight to day 4 on
            // the first frame in MM: a permanent frozen final-day limbo.
            const std::string mode = seed->GetStringSetting("progressiveClocks", "ascending");
            const bool descending = mode == "descending";
            uint8_t mask = 0;
            if (mode != "separate") {
                mask = descending ? 0x20 : 0x01;
            }
            // Separate clocks (and safety: any explicitly-granted per-half-day clock).
            for (int i = 0; i < 6; ++i) {
                if (runtime->CountGrantedItemId(kClockItemIds[i]) > 0) {
                    mask |= static_cast<uint8_t>(1 << i);
                }
            }
            // Progressive clocks: N grants own the next N half-days in mode order.
            for (int granted = runtime->CountGrantedItemId("MM_CLOCK"); granted > 0; --granted) {
                if (descending) {
                    for (int i = 5; i >= 0; --i) {
                        if (!(mask & (1 << i))) {
                            mask |= static_cast<uint8_t>(1 << i);
                            break;
                        }
                    }
                } else {
                    for (int i = 0; i < 6; ++i) {
                        if (!(mask & (1 << i))) {
                            mask |= static_cast<uint8_t>(1 << i);
                            break;
                        }
                    }
                }
            }
            gHalfDaysMask = mask;
        }
    }
    return gHalfDaysMask;
}

bool IsNightTime(u16 time) {
    return (time < 0x4000) || (time >= 0xc000);
}

u16 sPrevTime = 0;
bool sPrevTimeValid = false;

// Port of EnTest4_TimeSkip: when the CURRENT half-day's clock is not owned, jump to the
// next owned half-day (or day 4 == moon crash when none remain). Returns true on a skip.
bool TimeSkip(u8* day, u16* time) {
    int currentHalfDay;
    if (*day >= 4) {
        return false;
    }
    if (*day < 1) {
        currentHalfDay = 0;
    } else {
        currentHalfDay = (*day - 1) * 2;
        if (*time < 0x4000 || *time >= 0xc000) {
            currentHalfDay++;
        }
    }

    const uint8_t halfDays = OwnedHalfDays();
    if (halfDays & (1 << currentHalfDay)) {
        return false; // this half-day's clock is owned — time flows normally
    }

    int nextHalfDay = 6;
    for (int i = currentHalfDay + 1; i < 6; ++i) {
        if (halfDays & (1 << i)) {
            nextHalfDay = i;
            break;
        }
    }

    *day = static_cast<u8>((nextHalfDay / 2) + 1);
    *time = (nextHalfDay & 1) ? 0xc000 : 0x4000;
    return true;
}

// Port of EnTest4_CheckTimeSkip, run every player frame. Uses a one-minute lookahead and a
// night->day crossing check exactly like OoTMM so the skip lands on the same frame the
// un-owned half-day would begin.
void CheckTimeSkip() {
    if (gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) {
        return;
    }
    PlayState* play = gPlayState;
    if (play->envCtx.sceneTimeSpeed == 0 || Player_InCsMode(play)) {
        sPrevTimeValid = false;
        return;
    }

    u8 day = gSaveContext.save.day;
    u16 time = static_cast<u16>(gSaveContext.save.time + CLOCK_TIME(0, 1));
    if (sPrevTimeValid && IsNightTime(sPrevTime) && !IsNightTime(time)) {
        day++;
    }

    if (day < 4 && TimeSkip(&day, &time)) {
        // Past the LAST owned half-day: og semantics — this IS the natural moon crash. Run the
        // real crash (BeforeMoonCrash fires MoonCrashSave when moonCrash=cycle, so progress
        // survives; the reload lands on the first owned half-day via the day>=4 recovery in
        // OnSaveLoad) instead of parking the game in a frozen day-4 limbo.
        if (day >= 4) {
            SPDLOG_INFO("[OoTMM] clock gate: no owned half-day remains -> moon crash (halfDays=0x{:02x})",
                        OwnedHalfDays());
            Interface_StartMoonCrash(play);
            sPrevTimeValid = false;
            return;
        }
        gSaveContext.save.day = day;
        gSaveContext.save.time = time;
        SPDLOG_INFO("[OoTMM] clock gate: skipped to day {} time 0x{:04x} (halfDays=0x{:02x})", day, time,
                    OwnedHalfDays());

        // Honey & Darling resets its minigame per day — reload the scene like OoTMM does.
        if (play->sceneId == SCENE_BOWLING) {
            Player* player = GET_PLAYER(play);
            Play_SetRespawnData(play, RESPAWN_MODE_DOWN, gSaveContext.save.entrance, play->roomCtx.curRoom.num, 0xdff,
                                &player->actor.world.pos, player->actor.shape.rot.y);
            gSaveContext.respawnFlag = 2;
            gSaveContext.nextCutsceneIndex = 0;
            play->nextEntrance = gSaveContext.save.entrance;
            play->transitionTrigger = TRANS_TRIGGER_START;
            play->transitionType = TRANS_TYPE_FADE_BLACK;
            sPrevTimeValid = false;
            return;
        }

        if (time == 0x4000) {
            // Landing on a dawn: step the day back and let the natural dawn rollover run the
            // full new-day sequence (interface, skybox, day counter) next frame.
            gSaveContext.save.day--;
        } else {
            // Landing on a night: the engine does not refresh the day UI for night starts, but
            // we may have crossed one or more full days — force the refresh.
            Interface_NewDay(play, gSaveContext.save.day);
            Environment_NewDay(&play->envCtx);
        }
        sPrevTime = static_cast<u16>(time - CLOCK_TIME(0, 1));
        sPrevTimeValid = true;
        return;
    }

    sPrevTime = gSaveContext.save.time;
    sPrevTimeValid = true;
}

} // namespace

namespace ootmm::twos2h {

// Called by the grant adapter when a clock item lands so the cached mask refreshes.
void InvalidateClockOwnership() {
    gHalfDaysDirty = true;
}

// og item/progressive.c progressiveClock: the display name of the half-day a clock grant
// unlocks ("Clock (Night 1)"), never the generic pool name. For the progressive MM_CLOCK the
// half-day is the next un-owned one in mode order BEFORE this grant is recorded (PortBridge
// calls the adapter's ApplyGrant before Runtime::RecordGrant); explicit MM_CLOCK1..6 name
// their fixed half-day. Empty when no seed is active or the id isn't a clock.
std::string ResolveGrantedClockName(const std::string& itemId) {
    static const char* const kHalfDayNames[6] = {
        "Clock (Day 1)", "Clock (Night 1)", "Clock (Day 2)",
        "Clock (Night 2)", "Clock (Day 3)", "Clock (Night 3)",
    };
    for (int i = 0; i < 6; ++i) {
        if (itemId == kClockItemIds[i]) {
            return kHalfDayNames[i];
        }
    }
    if (itemId != "MM_CLOCK") {
        return std::string();
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return std::string();
    }
    // Same fill algorithm as OwnedHalfDays(): start mask + explicit clocks + recorded
    // progressive grants, then the next un-owned half-day is the one THIS grant unlocks.
    const std::string mode = seed->GetStringSetting("progressiveClocks", "ascending");
    const bool descending = mode == "descending";
    uint8_t mask = 0;
    if (mode != "separate") {
        mask = descending ? 0x20 : 0x01;
    }
    for (int i = 0; i < 6; ++i) {
        if (runtime->CountGrantedItemId(kClockItemIds[i]) > 0) {
            mask |= static_cast<uint8_t>(1 << i);
        }
    }
    const auto claimNext = [&mask, descending]() -> int {
        if (descending) {
            for (int i = 5; i >= 0; --i) {
                if (!(mask & (1 << i))) {
                    mask |= static_cast<uint8_t>(1 << i);
                    return i;
                }
            }
        } else {
            for (int i = 0; i < 6; ++i) {
                if (!(mask & (1 << i))) {
                    mask |= static_cast<uint8_t>(1 << i);
                    return i;
                }
            }
        }
        return -1;
    };
    for (std::size_t granted = runtime->CountGrantedItemId("MM_CLOCK"); granted > 0; --granted) {
        claimNext();
    }
    const int idx = claimNext();
    return idx >= 0 ? kHalfDayNames[idx] : std::string();
}

} // namespace ootmm::twos2h

// og mm/interface.c Interface_SkipMoonCrash: an OoTMM moon crash never plays the Termina Field
// destruction cutscene (and never parks the player inside the Clock Tower via the vanilla
// Sram_ResetSaveFromMoonCrash path). moonCrash=cycle restarts the cycle — end-of-cycle save,
// day reset, spawn at the Clock Tower exit (South Clock Town, og g.initialEntrance) — while
// moonCrash=reset keeps og's day-4 Termina Field state. Returns 1 when it handled the crash.
extern "C" s32 Ootmm2s2h_HandleMoonCrash(PlayState* play) {
    if (play == nullptr || !ootmm::twos2h::HasPcSeed()) {
        return 0;
    }
    const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    const std::string mode = seed != nullptr ? seed->GetStringSetting("moonCrash", "reset") : "reset";
    if (mode == "cycle") {
        gSaveContext.save.day = 0;
        gSaveContext.save.eventDayCount = 0;
        gSaveContext.save.entrance = ENTRANCE(SOUTH_CLOCK_TOWN, 0);
        play->nextEntrance = ENTRANCE(SOUTH_CLOCK_TOWN, 0);
        Sram_SaveEndOfCycle(play);
    } else {
        gSaveContext.save.day = 4;
        gSaveContext.save.eventDayCount = 4;
        play->nextEntrance = ENTRANCE(TERMINA_FIELD, 12);
    }
    gSaveContext.save.cutsceneIndex = 0;
    gSaveContext.nextCutsceneIndex = 0;
    gSaveContext.save.time = CLOCK_TIME(6, 0) + 10;
    play->transitionTrigger = TRANS_TRIGGER_START;
    play->transitionType = TRANS_TYPE_FADE_WHITE;
    gHalfDaysDirty = true;
    sPrevTimeValid = false;
    SPDLOG_INFO("[OoTMM] moon crash intercepted (mode={}) -> entrance 0x{:04x}", mode,
                static_cast<u16>(play->nextEntrance));
    return 1;
}

// ===== og cycle-reset parity ==================================================================
// Vanilla Sram_SaveEndOfCycle (Song of Time / new cycle / moonCrash=cycle) wipes randomizer
// progress: skulltula tokens, dungeon keys/fairies/boss keys, bottle contents, trade items, the
// Fierce Deity mask, the Razor sword, all ammo and rupees, and re-closes every chest. og OoTMM
// patches all of that out (mm/save.S) and re-applies only a small conditional subset in its
// Sram_SaveEndOfCycle wrapper (mm/save.c): ammo+rupees reset UNLESS keepItemsReset, bottles
// emptied UNLESS keepBottlesReset (softlock contents always emptied), everything else persists.
// 2S2H fires Before/AfterEndOfCycleSave hooks around the vanilla function, so the port snapshots
// the og-preserved state before the wipe and restores it after, then applies og's conditional
// resets driven by the seed's settings.

extern "C" {
// Layout mirror of z_sram_NES.c's file-local PersistentCycleSceneFlags (asserted size 0x10 there).
typedef struct OotmmPersistentCycleSceneFlags {
    u32 switch0;
    u32 switch1;
    u32 chest;
    u32 collectible;
} OotmmPersistentCycleSceneFlags;
extern OotmmPersistentCycleSceneFlags sPersistentCycleSceneFlags[]; // z_sram_NES.c, SCENE_MAX entries
extern u16 sPersistentCycleWeekEventRegs[];                         // z_sram_NES.c, one per weekEventReg
#include "z64interface.h" // Interface_LoadItemIconImpl / Interface_Dpad_LoadItemIconImpl
}

namespace {

// og mm/save.c:143-159: exempt the five temples' explored floors/rooms from the end-of-cycle map-state wipe.
constexpr s32 kMapPersistentTemples[] = { SCENE_MITURIN, SCENE_HAKUGIN, SCENE_SEA, SCENE_INISIE_N, SCENE_INISIE_R };

struct TempleMapState {
    u32 clearedRoom = 0;
    u32 floorsVisited = 0; // permanentSceneFlags.unk_14
    u32 roomsVisited = 0;  // permanentSceneFlags.rooms
};

struct CycleSnapshot {
    bool valid = false;
    decltype(gSaveContext.save.saveInfo.inventory) inventory;
    decltype(gSaveContext.save.saveInfo.equips) equips; // buttons + equipment (sword) in one struct

    decltype(gSaveContext.save.shipSaveInfo.dpadEquips) dpadEquips;
    decltype(gSaveContext.save.saveInfo.skullTokenCount) skullTokens;
    decltype(gSaveContext.save.saveInfo.playerData.rupees) rupees;
    decltype(gSaveContext.rupeeAccumulator) rupeeAccumulator;
    u8 stolen1 = STOLEN_ITEM_NONE;
    u8 stolen2 = STOLEN_ITEM_NONE;
    TempleMapState templeMaps[ARRAY_COUNT(kMapPersistentTemples)];
};
CycleSnapshot gCycleSnap;

// Pristine copies of the vanilla persistence tables, taken before the first widening so the
// widening can be recomputed from scratch on every save load (a native, seedless save loaded
// later in the same process gets the vanilla tables back).
std::vector<OotmmPersistentCycleSceneFlags> gPristineSceneFlags;
std::vector<u16> gPristineWeekEvents;

// og mm/save.S table patches: chests never reset (og NOPs every chest wipe), the four temples
// (+ inverted Stone Tower) keep their fairy/door/boss-door switches and fairy collectibles, and
// Beneath the Well keeps its gibdo-fed doors when the well is not vanilla. Two weekEventReg
// entries become persistent: index 8 (town stray fairy 0x80, doggy racetrack heart piece 0x20 ->
// mask 0xcc00) and index 14 (chateau romani 0x08, deku playground heart piece 0x80 -> 0xc0c0);
// chateau is then re-cleared each cycle unless keepBottlesReset (og save.c).
void ApplyOgCyclePersistence() {
    constexpr size_t kWeekEvents = ARRAY_COUNT(gSaveContext.save.saveInfo.weekEventReg);
    if (gPristineSceneFlags.empty()) {
        gPristineSceneFlags.assign(sPersistentCycleSceneFlags, sPersistentCycleSceneFlags + SCENE_MAX);
        gPristineWeekEvents.assign(sPersistentCycleWeekEventRegs, sPersistentCycleWeekEventRegs + kWeekEvents);
    }
    std::copy(gPristineSceneFlags.begin(), gPristineSceneFlags.end(), sPersistentCycleSceneFlags);
    std::copy(gPristineWeekEvents.begin(), gPristineWeekEvents.end(), sPersistentCycleWeekEventRegs);
    if (!ootmm::twos2h::HasPcSeed()) {
        return;
    }
    const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;

    for (int i = 0; i < SCENE_MAX; ++i) {
        sPersistentCycleSceneFlags[i].chest = 0xffffffff;
    }
    struct DungeonRow {
        int scene;
        u32 switch0, switch1, collectible;
    };
    static const DungeonRow kOgDungeonRows[] = {
        // og mm/save.S values (vanilla bits already in the table; these are og's additions).
        { SCENE_MITURIN, 0, 0x0007fc00 | 0x20000000 | 0x40000000, 0x70000000 },  // Woodfall
        { SCENE_HAKUGIN, 0, 0x0007b800 | 0x38000000 | 0x40000000, 0x40000000 },  // Snowhead
        { SCENE_SEA, 0, 0x00078000 | 0x20000000 | 0x40000000, 0x7c000000 },      // Great Bay
        { SCENE_INISIE_N, 0, 0x30180000 | 0x40000000, 0 },                       // Stone Tower
        { SCENE_INISIE_R, 0, 0x30180000 | 0x40000000, 0 },                       // Stone Tower (inverted)
    };
    for (const DungeonRow& row : kOgDungeonRows) {
        sPersistentCycleSceneFlags[row.scene].switch0 |= row.switch0;
        sPersistentCycleSceneFlags[row.scene].switch1 |= row.switch1;
        sPersistentCycleSceneFlags[row.scene].collectible |= row.collectible;
    }
    if (seed != nullptr && seed->GetStringSetting("beneathWell", "vanilla") != "vanilla") {
        // og PG_MM_WELL_OPEN_OR_REMORSELESS: keep the gibdo-fed doors fed across cycles.
        sPersistentCycleSceneFlags[SCENE_REDEAD].switch0 |= 0xc0000000 | 0x00000082;
        sPersistentCycleSceneFlags[SCENE_REDEAD].switch1 |= 0x000007ff;
    }
    if (seed != nullptr && seed->GetStringSetting("beneathWell", "vanilla") == "open") {
        // og CFG_MM_WELL_OPEN (oot/save.c:231-235): pre-set the well's Gibdo/door switches in BOTH tables — cycleSceneFlags for this session (Boot's permanent->cycle copy already ran) and permanents for disk; "open" only, not "remorseless".
        gSaveContext.save.saveInfo.permanentSceneFlags[SCENE_REDEAD].switch0 |= 0xc0000082;
        gSaveContext.save.saveInfo.permanentSceneFlags[SCENE_REDEAD].switch1 |= 0x000007ff;
        gSaveContext.cycleSceneFlags[SCENE_REDEAD].switch0 |= 0xc0000082;
        gSaveContext.cycleSceneFlags[SCENE_REDEAD].switch1 |= 0x000007ff;
    }
    sPersistentCycleWeekEventRegs[8] |= 0xcc00;
    sPersistentCycleWeekEventRegs[14] |= 0xc0c0;
}

void CycleSnapshotTake() {
    gCycleSnap.valid = ootmm::twos2h::HasPcSeed();
    if (!gCycleSnap.valid) {
        return;
    }
    gCycleSnap.inventory = gSaveContext.save.saveInfo.inventory;
    gCycleSnap.equips = gSaveContext.save.saveInfo.equips;
    gCycleSnap.dpadEquips = gSaveContext.save.shipSaveInfo.dpadEquips;
    gCycleSnap.skullTokens = gSaveContext.save.saveInfo.skullTokenCount;
    gCycleSnap.rupees = gSaveContext.save.saveInfo.playerData.rupees;
    gCycleSnap.rupeeAccumulator = gSaveContext.rupeeAccumulator;
    gCycleSnap.stolen1 = STOLEN_ITEM_1;
    gCycleSnap.stolen2 = STOLEN_ITEM_2;
    for (size_t i = 0; i < ARRAY_COUNT(kMapPersistentTemples); ++i) {
        const auto& flags = gSaveContext.save.saveInfo.permanentSceneFlags[kMapPersistentTemples[i]];
        gCycleSnap.templeMaps[i] = { flags.clearedRoom, flags.unk_14, flags.rooms };
    }
}

// Empty a bottle slot to `to` and fix any C/D button that showed its previous content —
// the same button repair vanilla performs when it empties bottles.
void CycleSetBottle(PlayState* play, int slot, u8 to) {
    const u8 from = gSaveContext.save.saveInfo.inventory.items[slot];
    if (from == to) {
        return;
    }
    for (int j = EQUIP_SLOT_C_LEFT; j <= EQUIP_SLOT_C_RIGHT; ++j) {
        if (GET_CUR_FORM_BTN_ITEM(j) == from) {
            SET_CUR_FORM_BTN_ITEM(j, to);
            if (play != nullptr) {
                Interface_LoadItemIconImpl(play, j);
            }
        }
    }
    for (int k = EQUIP_SLOT_D_RIGHT; k <= EQUIP_SLOT_D_UP; ++k) {
        if (DPAD_GET_CUR_FORM_BTN_ITEM(k) == from) {
            DPAD_SET_CUR_FORM_BTN_ITEM(k, to);
            if (play != nullptr) {
                Interface_Dpad_LoadItemIconImpl(play, k);
            }
        }
    }
    gSaveContext.save.saveInfo.inventory.items[slot] = to;
}

void CycleSnapshotRestore() {
    if (!gCycleSnap.valid) {
        return;
    }
    gCycleSnap.valid = false;
    PlayState* play = gPlayState;
    const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return;
    }
    const bool keepItems = seed->GetBoolSetting("keepItemsReset", false);
    const bool keepBottles = seed->GetBoolSetting("keepBottlesReset", false);
    auto& inv = gSaveContext.save.saveInfo.inventory;

    // og: FD mask, trade items, bottles, tokens, keys/fairies/boss keys, sword/buttons persist.
    inv.items[SLOT(ITEM_MASK_FIERCE_DEITY)] = gCycleSnap.inventory.items[SLOT(ITEM_MASK_FIERCE_DEITY)];
    inv.items[SLOT_TRADE_DEED] = gCycleSnap.inventory.items[SLOT_TRADE_DEED];
    inv.items[SLOT_TRADE_KEY_MAMA] = gCycleSnap.inventory.items[SLOT_TRADE_KEY_MAMA];
    inv.items[SLOT_TRADE_COUPLE] = gCycleSnap.inventory.items[SLOT_TRADE_COUPLE];
    for (int i = SLOT_BOTTLE_1; i <= SLOT_BOTTLE_6; ++i) {
        inv.items[i] = gCycleSnap.inventory.items[i];
    }
    for (int i = 0; i < 8; ++i) {
        inv.dungeonItems[i] |= gCycleSnap.inventory.dungeonItems[i] & 1; // boss key bit
        inv.dungeonKeys[i] = gCycleSnap.inventory.dungeonKeys[i];
        inv.strayFairies[i] = gCycleSnap.inventory.strayFairies[i];
    }
    gSaveContext.save.saveInfo.skullTokenCount = gCycleSnap.skullTokens;
    // og save.c temple exemption: restore the five temples' explored floors/rooms map state.
    for (size_t t = 0; t < ARRAY_COUNT(kMapPersistentTemples); ++t) {
        auto& flags = gSaveContext.save.saveInfo.permanentSceneFlags[kMapPersistentTemples[t]];
        flags.clearedRoom |= gCycleSnap.templeMaps[t].clearedRoom;
        flags.unk_14 |= gCycleSnap.templeMaps[t].floorsVisited;
        flags.rooms |= gCycleSnap.templeMaps[t].roomsVisited;
    }
    gSaveContext.save.saveInfo.equips = gCycleSnap.equips;
    gSaveContext.save.shipSaveInfo.dpadEquips = gCycleSnap.dpadEquips;
    if (play != nullptr) {
        for (int j = EQUIP_SLOT_C_LEFT; j <= EQUIP_SLOT_C_RIGHT; ++j) {
            Interface_LoadItemIconImpl(play, j);
        }
        for (int k = EQUIP_SLOT_D_RIGHT; k <= EQUIP_SLOT_D_UP; ++k) {
            Interface_Dpad_LoadItemIconImpl(play, k);
        }
    }
    // Vanilla regrants a bird-stolen empty bottle during the wipe; the wholesale bottle restore
    // above just overwrote that regrant, so re-apply it (og keeps this vanilla behavior).
    for (const u8 stolen : { gCycleSnap.stolen1, gCycleSnap.stolen2 }) {
        if (stolen != ITEM_BOTTLE) {
            continue;
        }
        for (int i = SLOT_BOTTLE_1; i <= SLOT_BOTTLE_6; ++i) {
            if (inv.items[i] == ITEM_NONE) {
                inv.items[i] = ITEM_BOTTLE;
                break;
            }
        }
    }

    if (keepItems) {
        std::memcpy(inv.ammo, gCycleSnap.inventory.ammo, sizeof(inv.ammo));
        AMMO(ITEM_PICTOGRAPH_BOX) = 0; // og still resets the pictobox
        gSaveContext.save.saveInfo.playerData.rupees = gCycleSnap.rupees;
        gSaveContext.rupeeAccumulator = gCycleSnap.rupeeAccumulator;
        // og blanks the "you lost your ..." lines of the new-cycle cutscene (eventInf[7] &= 0xe0).
        CLEAR_EVENTINF(EVENTINF_THREEDAYRESET_LOST_RUPEES);
        CLEAR_EVENTINF(EVENTINF_THREEDAYRESET_LOST_BOMB_AMMO);
        CLEAR_EVENTINF(EVENTINF_THREEDAYRESET_LOST_NUT_AMMO);
        CLEAR_EVENTINF(EVENTINF_THREEDAYRESET_LOST_STICK_AMMO);
        CLEAR_EVENTINF(EVENTINF_THREEDAYRESET_LOST_ARROW_AMMO);
    } // else: the vanilla wipe already zeroed ammo + rupees, which is og's else-branch too.

    // og bottle rules: gold dust always survives; softlock contents always drain; hot spring
    // water cools to spring water when bottles are kept; everything else drains unless kept.
    for (int i = SLOT_BOTTLE_1; i <= SLOT_BOTTLE_6; ++i) {
        switch (inv.items[i]) {
            case ITEM_NONE:
            case ITEM_GOLD_DUST:
                break;
            case ITEM_HOT_SPRING_WATER:
                CycleSetBottle(play, i, keepBottles ? ITEM_SPRING_WATER : ITEM_BOTTLE);
                break;
            case ITEM_ZORA_EGG:
            case ITEM_SEAHORSE:
            case ITEM_DEKU_PRINCESS:
            case ITEM_MUSHROOM:
            case ITEM_BIG_POE:
                CycleSetBottle(play, i, ITEM_BOTTLE);
                break;
            default:
                if (!keepBottles) {
                    CycleSetBottle(play, i, ITEM_BOTTLE);
                }
                break;
        }
    }
    if (!keepBottles) {
        CLEAR_WEEKEVENTREG(WEEKEVENTREG_DRANK_CHATEAU_ROMANI);
    }
    SPDLOG_INFO("[OoTMM] end-of-cycle og parity applied (keepItems={}, keepBottles={})", keepItems, keepBottles);
}

} // namespace

static void RegisterOotmm2s2hClocks() {
    GameInteractor::Instance->RegisterGameHook<GameInteractor::BeforeEndOfCycleSave>([]() { CycleSnapshotTake(); });
    GameInteractor::Instance->RegisterGameHook<GameInteractor::AfterEndOfCycleSave>([]() { CycleSnapshotRestore(); });
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSaveLoad>([](s16 /*fileNum*/) {
        gHalfDaysDirty = true;
        sPrevTimeValid = false;
        // og cycle persistence lives in the vanilla tables (chests, dungeon switches, weekevents);
        // recomputed from pristine every load so a seedless save gets the vanilla tables back.
        ApplyOgCyclePersistence();
        // A save made INSIDE a grotto rebuilds its return context from the runtime ledger
        // (Ootmm2s2hEntrances.cpp) — without this the exit resolved from garbage respawn data.
        ootmm::twos2h::RestoreMmGrottoContext();
        // Recovery: a save stuck at day >= 4 (the pre-fix zero-owned-clocks skip parked players
        // in a frozen final-day limbo, and TimeSkip never touches day >= 4) restarts at the
        // first owned half-day — og's Time_LinearNewCycle semantics for a new cycle.
        const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
        if (seed != nullptr && seed->GetBoolSetting("clocks", false) && gSaveContext.save.day >= 4) {
            const uint8_t halfDays = OwnedHalfDays();
            for (int i = 0; i < 6; ++i) {
                if (halfDays & (1 << i)) {
                    gSaveContext.save.day = static_cast<s32>(i / 2 + 1);
                    gSaveContext.save.time = (i & 1) ? 0xc000 : 0x4000;
                    SPDLOG_INFO("[OoTMM] clock gate: recovered day>=4 save to day {} time 0x{:04x}",
                                gSaveContext.save.day, gSaveContext.save.time);
                    break;
                }
            }
        }
    });
    // Per-frame while gameplay runs (Player id 0 updates once per frame in Play).
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorUpdate>(
        ACTOR_PLAYER, [](Actor* /*actor*/) { CheckTimeSkip(); });
}

static RegisterShipInitFunc initFuncOotmm2s2hClocks(RegisterOotmm2s2hClocks);
