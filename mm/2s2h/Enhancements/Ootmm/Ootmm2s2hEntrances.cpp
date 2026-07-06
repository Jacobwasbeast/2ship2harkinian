#include "2s2h/Enhancements/Ootmm/Ootmm2s2hEntrances.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"

#include <spdlog/spdlog.h>

#include <cstdio>
#include <cstdlib>
#include <string>

extern "C" {
#include "z64.h"
#include "functions.h"
#include "variables.h"
}

namespace ootmm::twos2h {

namespace {

// OoTMM extended id ranges (packages/data defs/entrances.yml).
constexpr uint32_t kGrottoGenericBase = 0x10000; // FIELD_PILLAR .. VALLEY (13)
constexpr uint32_t kGrottoCowField = 0x1000D;
constexpr uint32_t kGrottoCowCoast = 0x1000E;
constexpr uint32_t kGrottoExitBase = 0x10100; // EXIT_GENERIC_FIELD_PILLAR .. EXIT_HOT_WATER (24)
constexpr uint32_t kGrottoExitCount = 24;

// Shared grotto-type entrances ("multiple uses" in OoTMM) + the internal exit marker.
constexpr uint16_t kEntrGrottoTypeGeneric = 0x1440;
constexpr uint16_t kEntrGrottoTypeCow = 0x14A0;

// gGrottoData content value per generic grotto entry (OoTMM kGrottoDataGeneric, entry order
// FIELD_PILLAR, GRASS, PATH_SWAMP, WOODS, SWAMP, MOUNTAIN_VILLAGE, TWIN_ISLANDS,
// PATH_SNOWHEAD, GREAT_BAY_COAST, ZORA_CAPE, PATH_IKANA, GRAVEYARD, VALLEY).
constexpr uint8_t kGrottoDataGeneric[13] = { 0x1a, 0x1f, 0x1e, 0x1c, 0x1d, 0x1b, 0x19,
                                             0x13, 0x17, 0x15, 0x16, 0x18, 0x14 };

struct MmGrottoExit {
    uint16_t entrance; // native MM entrance that loads the destination scene
    uint8_t room;      // destination room
    int16_t pos[3];    // absolute landing position (OoTMM sets it explicitly)
};

// Verbatim port of OoTMM mm/play/play.c kGrottoExits (exit-id order 0x10100..0x10117).
// Entrance values resolved from OoTMM data-entrances.json (== native MM entrance values).
constexpr MmGrottoExit kMmGrottoExits[kGrottoExitCount] = {
    /* Generic grottos */
    { 0x5470, 0, { 2367, 315, -192 } },   // 0x10100 GENERIC_FIELD_PILLAR (TF from CT East)
    { 0x5460, 0, { 1012, -221, 3642 } },  // 0x10101 GENERIC_GRASS (TF from CT South)
    { 0x7A00, 0, { 104, -182, 2202 } },   // 0x10102 GENERIC_PATH_SWAMP
    { 0xC200, 2, { 2, 0, -889 } },        // 0x10103 GENERIC_WOODS (Mystery Woods)
    { 0x8480, 1, { -1700, 38, 1800 } },   // 0x10104 GENERIC_SWAMP (from Spider House)
    { 0x9A80, 1, { 2406, 1168, -1197 } }, // 0x10105 GENERIC_MOUNTAIN_VILLAGE (spring)
    { 0xB400, 0, { -1309, 320, 143 } },   // 0x10106 GENERIC_TWIN_ISLANDS
    { 0xB010, 0, { -987, 360, -2339 } },  // 0x10107 GENERIC_PATH_SNOWHEAD
    { 0x6840, 0, { 1359, 80, 5018 } },    // 0x10108 GENERIC_GREAT_BAY_COAST (from Fisher Hut)
    { 0x6A00, 0, { -562, 80, 2707 } },    // 0x10109 GENERIC_ZORA_CAPE
    { 0xA000, 0, { -428, 200, -335 } },   // 0x1010A GENERIC_PATH_IKANA
    { 0x8040, 1, { 106, 314, -1777 } },   // 0x1010B GENERIC_GRAVEYARD (from Dampe)
    { 0x2000, 2, { -2475, -505, 2475 } }, // 0x1010C GENERIC_VALLEY
    /* Cow grottos */
    { 0x5460, 0, { -375, -222, 3976 } },  // 0x1010D COW_FIELD
    { 0x6870, 0, { 2077, 333, -215 } },   // 0x1010E COW_COAST (from Laboratory)
    /* Gossip grottos */
    { 0x5480, 0, { 192, 48, -3138 } },    // 0x1010F GOSSIPS_MOUNTAIN (TF from CT North)
    { 0x5470, 0, { 4450, 254, 925 } },    // 0x10110 GOSSIPS_CANYON
    { 0x5400, 0, { -2782, 48, -1654 } },  // 0x10111 GOSSIPS_OCEAN (TF from CT West)
    { 0x5460, 0, { -1592, -222, 4622 } }, // 0x10112 GOSSIPS_SWAMP
    /* Normal grottos */
    { 0x5480, 0, { -2425, -281, -3291 } }, // 0x10113 DODONGO
    { 0x5470, 0, { 3223, 219, 1417 } },    // 0x10114 SCRUB
    { 0x5460, 0, { -2317, -221, 3418 } },  // 0x10115 PEAHAT
    { 0x5400, 0, { -5159, -281, -571 } },  // 0x10116 BIO_BABA
    { 0xB400, 0, { 589, 195, 53 } },       // 0x10117 HOT_WATER (Twin Islands)
};

// Mountain Village exit while Snowhead is uncleared (winter layout uses another spot).
constexpr MmGrottoExit kMmGrottoExitMountainWinter = { 0x9A80, 0, { 345, 8, -150 } };

// Exit-id indices inside kMmGrottoExits (kGrottoExitBase + index).
enum MmGrottoExitIndex {
    EXIT_GENERIC_FIELD_PILLAR = 0,
    EXIT_GENERIC_GRASS,
    EXIT_GENERIC_PATH_SWAMP,
    EXIT_GENERIC_WOODS,
    EXIT_GENERIC_SWAMP,
    EXIT_GENERIC_MOUNTAIN_VILLAGE,
    EXIT_GENERIC_TWIN_ISLANDS,
    EXIT_GENERIC_PATH_SNOWHEAD,
    EXIT_GENERIC_GREAT_BAY_COAST,
    EXIT_GENERIC_ZORA_CAPE,
    EXIT_GENERIC_PATH_IKANA,
    EXIT_GENERIC_GRAVEYARD,
    EXIT_GENERIC_VALLEY,
    EXIT_COW_FIELD,
    EXIT_COW_COAST,
    EXIT_GOSSIPS_MOUNTAIN,
    EXIT_GOSSIPS_CANYON,
    EXIT_GOSSIPS_OCEAN,
    EXIT_GOSSIPS_SWAMP,
    EXIT_DODONGO,
    EXIT_SCRUB,
    EXIT_PEAHAT,
    EXIT_BIO_BABA,
    EXIT_HOT_WATER,
};

// Which cow grotto Link is in when entered via a shuffled entry (the respawn-entrance heuristic
// below can't see through an override). -1 = unknown.
int8_t sCowGrottoVariant = -1;

void ApplyMmGrottoExit(const MmGrottoExit* ge) {
    // Mirror of OoTMM applyGrottoExit: place Link at the exit hole, copy to void/death respawns, arm grotto-return.
    RespawnData* rs = &gSaveContext.respawn[RESPAWN_MODE_UNK_3];
    rs->pos.x = (f32)ge->pos[0];
    rs->pos.y = (f32)ge->pos[1];
    rs->pos.z = (f32)ge->pos[2];
    rs->yaw = 0;
    rs->entrance = ge->entrance;
    rs->playerParams = 0x04FF;
    rs->data = 0;
    rs->roomIndex = ge->room;
    rs->tempSwitchFlags = 0;
    rs->unk_18 = 0;
    rs->tempCollectFlags = 0;
    gSaveContext.respawn[RESPAWN_MODE_DOWN] = *rs;
    gSaveContext.respawn[RESPAWN_MODE_TOP] = *rs;
    gSaveContext.respawnFlag = 4;
}

// Port of OoTMM entrGrottoExit: vanilla exit id for the grotto being left, from room (+ content bits / cow variant). 0 = unknown.
uint32_t MmGrottoExitId(PlayState* play) {
    if (play->sceneId != SCENE_KAKUSIANA) {
        return 0;
    }
    switch (play->roomCtx.curRoom.num) {
        case 0x00:
            return kGrottoExitBase + EXIT_GOSSIPS_OCEAN;
        case 0x01:
            return kGrottoExitBase + EXIT_GOSSIPS_SWAMP;
        case 0x02:
            return kGrottoExitBase + EXIT_GOSSIPS_CANYON;
        case 0x03:
            return kGrottoExitBase + EXIT_GOSSIPS_MOUNTAIN;
        case 0x04:
            switch (gSaveContext.respawn[RESPAWN_MODE_UNK_3].data & 0x1F) {
                case 0x13: return kGrottoExitBase + EXIT_GENERIC_PATH_SNOWHEAD;
                case 0x14: return kGrottoExitBase + EXIT_GENERIC_VALLEY;
                case 0x15: return kGrottoExitBase + EXIT_GENERIC_ZORA_CAPE;
                case 0x16: return kGrottoExitBase + EXIT_GENERIC_PATH_IKANA;
                case 0x17: return kGrottoExitBase + EXIT_GENERIC_GREAT_BAY_COAST;
                case 0x18: return kGrottoExitBase + EXIT_GENERIC_GRAVEYARD;
                case 0x19: return kGrottoExitBase + EXIT_GENERIC_TWIN_ISLANDS;
                case 0x1A: return kGrottoExitBase + EXIT_GENERIC_FIELD_PILLAR;
                case 0x1B: return kGrottoExitBase + EXIT_GENERIC_MOUNTAIN_VILLAGE;
                case 0x1C: return kGrottoExitBase + EXIT_GENERIC_WOODS;
                case 0x1D: return kGrottoExitBase + EXIT_GENERIC_SWAMP;
                case 0x1E: return kGrottoExitBase + EXIT_GENERIC_PATH_SWAMP;
                case 0x1F: return kGrottoExitBase + EXIT_GENERIC_GRASS;
                default: return 0;
            }
        case 0x07:
            return kGrottoExitBase + EXIT_DODONGO;
        case 0x09:
            return kGrottoExitBase + EXIT_SCRUB;
        case 0x0A: {
            // Which cow grotto: explicit variant if a shuffled entry recorded one, else the return
            // entrance recorded on the way in (Termina Field 0x54xx vs Great Bay Coast 0x68xx).
            if (sCowGrottoVariant >= 0) {
                return kGrottoExitBase + (sCowGrottoVariant == 0 ? EXIT_COW_FIELD : EXIT_COW_COAST);
            }
            const uint16_t ret = (uint16_t)gSaveContext.respawn[RESPAWN_MODE_UNK_3].entrance;
            return kGrottoExitBase + ((ret & 0xFE00) == 0x6800 ? EXIT_COW_COAST : EXIT_COW_FIELD);
        }
        case 0x0B:
            return kGrottoExitBase + EXIT_BIO_BABA;
        case 0x0D:
            return kGrottoExitBase + EXIT_PEAHAT;
        case 0x0E:
            return kGrottoExitBase + EXIT_HOT_WATER;
        default:
            return 0;
    }
}

} // namespace

std::optional<uint32_t> ComputeMmExtendedSourceId(PlayState* play) {
    if (play == nullptr) {
        return std::nullopt;
    }
    const uint32_t next = (uint32_t)(uint16_t)play->nextEntrance;

    // Leaving a grotto: player code already substituted respawn[UNK_3].entrance and set respawnFlag=4; identify the vanilla exit id.
    if (gSaveContext.respawnFlag == 4 && play->sceneId == SCENE_KAKUSIANA) {
        const uint32_t exitId = MmGrottoExitId(play);
        if (exitId != 0) {
            return exitId;
        }
        return std::nullopt;
    }

    // Entering a generic grotto: shared type entrance + the stored content bits identify which hole.
    if (next == kEntrGrottoTypeGeneric) {
        const uint8_t content = (uint8_t)(gSaveContext.respawn[RESPAWN_MODE_UNK_3].data & 0x1F);
        for (int i = 0; i < 13; i++) {
            if (kGrottoDataGeneric[i] == content) {
                return kGrottoGenericBase + (uint32_t)i;
            }
        }
        return std::nullopt;
    }

    // Entering a cow grotto: disambiguated by scene. NO side effects here — this runs every frame
    // of a pending transition, so writing sCowGrottoVariant would clobber the resolver's shuffled-
    // entry variant (the "cow grotto -> Deku Palace warp" bug). Vanilla entry needs no variant.
    if (next == kEntrGrottoTypeCow) {
        return play->sceneId == SCENE_30GYOSON ? kGrottoCowCoast : kGrottoCowField;
    }

    return std::nullopt;
}

int32_t ResolveMmEntrance(uint32_t id, PlayState* play) {
    // Generic grotto entry: shared grotto-type entrance + the target hole's content bits.
    if (id >= kGrottoGenericBase && id <= kGrottoGenericBase + 12) {
        RespawnData* rs = &gSaveContext.respawn[RESPAWN_MODE_UNK_3];
        rs->data = (s8)((rs->data & ~0x1F) | kGrottoDataGeneric[id - kGrottoGenericBase]);
        sCowGrottoVariant = -1;
        if (gSaveContext.respawnFlag == 4) {
            gSaveContext.respawnFlag = 0; // exit->entry chain: spawn at the grotto's default point
        }
        return kEntrGrottoTypeGeneric;
    }

    // Cow grotto entry: record the variant so the way OUT resolves the right exit id.
    if (id == kGrottoCowField || id == kGrottoCowCoast) {
        sCowGrottoVariant = id == kGrottoCowCoast ? 1 : 0;
        if (gSaveContext.respawnFlag == 4) {
            gSaveContext.respawnFlag = 0;
        }
        return kEntrGrottoTypeCow;
    }

    // Grotto exit: place Link at the exit hole via the respawn mechanism.
    if (id >= kGrottoExitBase && id < kGrottoExitBase + kGrottoExitCount) {
        const MmGrottoExit* ge;
        if (id == kGrottoExitBase + EXIT_GENERIC_MOUNTAIN_VILLAGE &&
            !CHECK_WEEKEVENTREG(WEEKEVENTREG_CLEARED_SNOWHEAD_TEMPLE)) {
            ge = &kMmGrottoExitMountainWinter; // winter Mountain Village uses another spot
        } else {
            ge = &kMmGrottoExits[id - kGrottoExitBase];
        }
        ApplyMmGrottoExit(ge);
        sCowGrottoVariant = -1;
        return ge->entrance;
    }

    // Plain native entrance; if mid grotto-exit, drop the stale respawn override so the destination default spawn is used.
    if (gSaveContext.respawnFlag == 4) {
        gSaveContext.respawnFlag = 0;
    }
    sCowGrottoVariant = -1;
    return (int32_t)id;
}

// Defined in Ootmm2s2hPresence.cpp: last known puppet position of a remote player.
extern "C" int32_t Ootmm2s2hGetPuppetPosition(uint16_t playerId, float* outXyz);
extern "C" PlayState* gPlayState;

// Run a server /teleport on the local player: "entrance=0xNNNN" transitions via ResolveMmEntrance
// (extended grotto ids work); "player-id=N" snaps to that player's puppet if present in this scene.
extern "C" void Ootmm2s2h_ExecuteTeleportDest(const char* dest) {
    if (dest == nullptr || gPlayState == nullptr) {
        return;
    }
    const std::string d = dest;
    if (d.rfind("entrance=", 0) == 0) {
        const uint32_t id = static_cast<uint32_t>(std::strtoul(d.c_str() + 9, nullptr, 0));
        const int32_t resolved = ResolveMmEntrance(id, gPlayState);
        gPlayState->nextEntrance = static_cast<u16>(resolved);
        gPlayState->transitionTrigger = TRANS_TRIGGER_START;
        gPlayState->transitionType = TRANS_TYPE_FADE_BLACK;
        return;
    }
    if (d.rfind("player-id=", 0) == 0) {
        const uint16_t target = static_cast<uint16_t>(std::atoi(d.c_str() + 10));
        float pos[3];
        if (Ootmm2s2hGetPuppetPosition(target, pos) != 0) {
            Player* player = GET_PLAYER(gPlayState);
            if (player != nullptr) {
                player->actor.world.pos.x = pos[0];
                player->actor.world.pos.y = pos[1] + 10.0f; // a nudge up so we never clip the floor
                player->actor.world.pos.z = pos[2];
                player->actor.prevPos = player->actor.world.pos;
            }
        }
    }
}

// ---- In-grotto context persistence (mirror of the OoT side's "oot.grottoExit" fix) ----
// respawn[RESPAWN_MODE_UNK_3] + sCowGrottoVariant are session-only, so a save made inside a grotto
// rebooted with garbage (exit warped to a stale entrance). Snapshot into the runtime ledger while
// in the grotto scene (the ledger persists on every native save) and restore it on load.

namespace {

constexpr const char* kMmGrottoCtxKey = "mm.grottoCtx";
std::string sLastPersistedGrottoCtx;

std::string SerializeGrottoContext() {
    const RespawnData* rs = &gSaveContext.respawn[RESPAWN_MODE_UNK_3];
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%d,%d,%d,%d,%d,%d,%d,%d,%d", (int)(u16)rs->entrance, (int)rs->roomIndex,
                  (int)rs->playerParams, (int)rs->data, (int)rs->yaw, (int)rs->pos.x, (int)rs->pos.y, (int)rs->pos.z,
                  (int)sCowGrottoVariant);
    return std::string(buf);
}

} // namespace

void MaintainMmGrottoContext(PlayState* play) {
    ootmm::Runtime* rt = ActiveRuntimeMutable();
    if (rt == nullptr || play == nullptr) {
        return;
    }
    if (play->sceneId == SCENE_KAKUSIANA) {
        std::string ctx = SerializeGrottoContext();
        if (ctx != sLastPersistedGrottoCtx) {
            sLastPersistedGrottoCtx = ctx;
            rt->SetSessionValue(kMmGrottoCtxKey, ctx);
        }
    } else if (!sLastPersistedGrottoCtx.empty() || rt->GetSessionValue(kMmGrottoCtxKey).has_value()) {
        sLastPersistedGrottoCtx.clear();
        rt->EraseSessionValue(kMmGrottoCtxKey);
    }
}

void RestoreMmGrottoContext() {
    const ootmm::Runtime* rt = ActiveRuntime();
    if (rt == nullptr) {
        return;
    }
    const std::optional<std::string> ctx = rt->GetSessionValue(kMmGrottoCtxKey);
    if (!ctx.has_value()) {
        return;
    }
    int entrance = 0, room = 0, params = 0, data = 0, yaw = 0, px = 0, py = 0, pz = 0, variant = -1;
    if (std::sscanf(ctx->c_str(), "%d,%d,%d,%d,%d,%d,%d,%d,%d", &entrance, &room, &params, &data, &yaw, &px, &py,
                    &pz, &variant) != 9) {
        return;
    }
    RespawnData* rs = &gSaveContext.respawn[RESPAWN_MODE_UNK_3];
    rs->entrance = (u16)entrance;
    rs->roomIndex = (s8)room;
    rs->playerParams = (s16)params;
    rs->data = (s8)data;
    rs->yaw = (s16)yaw;
    rs->pos.x = (f32)px;
    rs->pos.y = (f32)py;
    rs->pos.z = (f32)pz;
    rs->tempSwitchFlags = 0;
    rs->unk_18 = 0;
    rs->tempCollectFlags = 0;
    sCowGrottoVariant = (int8_t)variant;
    sLastPersistedGrottoCtx = *ctx;
}

} // namespace ootmm::twos2h
