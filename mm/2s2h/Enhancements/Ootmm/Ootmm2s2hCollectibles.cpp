// OoTMM collectible shuffle for MM (grass/pots/crates/barrels). Identity = OoTMM xflag
// (sceneId, setupId, roomId, sliceId, actorIndex). For single grass (En_Kusa), pots and
// crates/barrels sliceId == 0 (like OoT); Obj_Grass clusters use a bush sub-slice handled
// separately.
//
// This is a FALLBACK layer. In OoTMM MM mode the save is SAVETYPE_RANDO, so 2S2H's NATIVE
// rando collectible behaviors are active: SyncSeedToRandoSaveChecks marks each OoTMM MM check
// shuffled, the native actor detection (IdentifyPot/IdentifyGrass/...) claims the actor and
// drops a CustomItem ground collectible, and CheckQueue bridges the PICKUP to ootmm_core
// (native give suppressed for PC seeds). That path renders the real model and delivers on
// pickup -- exactly what we want. It only fails to claim an actor whose physical identity isn't
// in the native actor maps even though ResolveCheck shuffled the check. We cover that gap here,
// keyed by OoTMM's own xflag: if the native path did NOT claim the actor, we drop the same kind
// of cosmetic CustomItem (real-item model via ootmm_core's draw resolver) and deliver the REAL
// item through ootmm_core on WALK-OVER pickup -- never an instant grant on break.

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hForeignModels.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hGrantAdapter.h" // Ootmm2s2hAnnounceForeignPickup
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hBoot.h"       // CoordinatorActive (pause-save gate)
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSavePrompt.h" // the C shims implemented below
#include "2s2h/Enhancements/Saving/SavingEnhancements.h" // SavingEnhancements_CanSave
#include "2s2h/CustomMessage/CustomMessage.h"            // post-save three-choice prompt
#include "BenPort.h"                                     // Ship::Context (quit-to-menu reset)
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ObjectExtension/ActorListIndex.h"
#include "2s2h/ObjectExtension/ObjectExtension.h"
#include "2s2h/CustomItem/CustomItem.h"
#include "2s2h/Enhancements/FrameInterpolation/FrameInterpolation.h" // OPEN_DISPS linkage (see gfx.h)
#include "2s2h/Rando/Rando.h"
#include "2s2h/Rando/ActorBehavior/ActorBehavior.h"
#include "2s2h/Rando/StaticData/StaticData.h"
#include "2s2h/ShipInit.hpp"
#include <libultraship/bridge/consolevariablebridge.h>
#include "assets/2s2h_assets.h" // gSmallJunkCrateDL / gLargeJunkCrateDL (crate CSMC fallback DLs)

#include "ootmm/Camc.hpp" // hidden-check glitter color palette
#include "ootmm/Runtime.hpp"

#include <spdlog/spdlog.h>
#include <cstdint>
#include <map>
#include <string>

extern "C" {
#include "z64actor.h"
#include "variables.h"
#include "functions.h"
#include "overlays/actors/ovl_Obj_Grass/z_obj_grass.h"
#include "overlays/actors/ovl_Obj_Grass_Carry/z_obj_grass_carry.h"
#include "overlays/actors/ovl_En_Kusa2/z_en_kusa2.h"
#include "overlays/actors/ovl_En_Butte/z_en_butte.h"
#include "overlays/actors/ovl_Obj_Mure/z_obj_mure.h"
#include "overlays/actors/ovl_Obj_Mure2/z_obj_mure2.h"
#include "overlays/actors/ovl_Obj_Hamishi/z_obj_hamishi.h"

// Singleton grass manager, defined in z_obj_grass_unit.c. Every non-actor grass bush in the
// loaded room lives in its grassGroups; one group == one Obj_Grass_Unit spawner (one xflag pack).
extern ObjGrass* sGrassManager;

// Vanilla pot draw (z_obj_tsubo.c) — the fallback pot CSMC draw reverts to it once collected.
void ObjTsubo_Draw(Actor* thisx, PlayState* play2);
// Vanilla bush draw (z_en_kusa.c) — the fallback bush CSMC draw reverts to it once collected.
void EnKusa_DrawBush(Actor* thisx, PlayState* play2);
// Vanilla flying-pot draw (z_en_tubo_trap.c) — the flying-pot CSMC draw reverts to it once collected.
void EnTuboTrap_Draw(Actor* thisx, PlayState* play);
}

extern "C" PlayState* gPlayState;

// Defined in Ootmm2s2hRandoSync.cpp: the CAMC-aware representative draw model for an OoTMM MM
// check's placed item (RI_JUNK when unknown). Same resolver the native sync stores in
// RANDO_SAVE_CHECKS[rc].randoItemId, so the gap-fallback drop looks identical to the native drop.
namespace ootmm::twos2h {
RandoItemId OotmmDrawItemForCheck(const std::string& checkId);
}

// Per-actor tag carried on the cosmetic ground collectible an OoTMM non-chest check drops, so the
// deferred walk-over pickup knows which OoTMM check to deliver. Freed automatically when the
// En_Item00 dies (ObjectExtension_Free, called from Actor_Destroy).
struct OotmmMmCollectibleId {
    std::string checkId;
    std::string itemId; // the placed OoTMM item — drives the REAL foreign-model draw for OoT items
};
static ObjectExtension::Register<OotmmMmCollectibleId> gOotmmMmCollectibleIdReg;

// Tag carried on a manager-owned ObjGrassElement (NOT an Actor) so the drop hook knows which
// OoTMM check the bush is. Freed by the native OnActorDestroy(ACTOR_OBJ_GRASS) walk, which calls
// ObjectExtension_Free on every element pointer.
struct OotmmGrassElemId {
    std::string checkId;
};
static ObjectExtension::Register<OotmmGrassElemId> gOotmmGrassElemIdReg;

// Tag carried on an Obj_Mure2-spawned child (En_Kusa grass rings/packs, En_Ishi rock rings).
// og keys these on the SPAWNER's xflag with sliceId = child ordinal — the children are spawned
// dynamically and have no stable actor-list index of their own. Written by the
// VB_OBJ_MURE2_SET_CHILD_ROOM handler at spawn; freed with the actor.
struct OotmmMure2ChildId {
    std::string checkId;
};
static ObjectExtension::Register<OotmmMure2ChildId> gOotmmMure2ChildIdReg;

// Resolved-once OoTMM identity of an En_Butte butterfly (empty checkId = not a check). Butterflies
// come in two shapes: Obj_Mure pack children (spawner xflag + child-index slice, og
// ObjMure_AliasButterfly applies) and standalone scene actors (own xflag, slice 0 — the Moon ones).
struct OotmmButterflyId {
    std::string checkId;
};
static ObjectExtension::Register<OotmmButterflyId> gOotmmButterflyIdReg;

namespace {

// Draw the dropped collectible as its real (representative) item model. CUSTOM_ITEM_PARAM carries
// the RandoItemId chosen at spawn; mirrors the native rando collectible draw override.
void OotmmCollectibleDraw(Actor* actor, PlayState* play) {
    // og Item_Decoy draws at ABSOLUTE 0.35; normalize by the live actor scale so presentation state can't resize it.
    if (actor->scale.x > 0.0001f) {
        const float s = 0.35f / actor->scale.x;
        Matrix_Scale(s, s, s, MTXMODE_APPLY);
    }
    // What-you-see-is-what-you-get: cross-game (OoT) items draw their REAL OoT model,
    // cross-loaded from mods/ootmm_oot_models.o2r; MM items draw their exact native RI.
    if (ObjectExtension::GetInstance().Has<OotmmMmCollectibleId>(actor)) {
        const OotmmMmCollectibleId* id = ObjectExtension::GetInstance().Get<OotmmMmCollectibleId>(actor);
        if (id != nullptr && !id->itemId.empty() && Ootmm2s2hDrawForeignModelById(play, id->itemId.c_str())) {
            return;
        }
    }
    Rando::DrawItem(static_cast<RandoItemId>(CUSTOM_ITEM_PARAM), RC_UNKNOWN, actor);
}

// Walk-over pickup (KILL_ON_TOUCH fires this, then kills the actor): deliver the REAL item for the
// tagged OoTMM check through ootmm_core, which shows the native get-item for MM items and routes
// cross-game items to OoT. No instant grant on break.
void OotmmCollectiblePickup(Actor* actor, PlayState* play) {
    if (ObjectExtension::GetInstance().Has<OotmmMmCollectibleId>(actor)) {
        const OotmmMmCollectibleId* id = ObjectExtension::GetInstance().Get<OotmmMmCollectibleId>(actor);
        if (id != nullptr) {
            // Announce BEFORE completing: an item that leaves this seat (other player / OoT-bound)
            // never reaches ApplyGrant here, so this is its only textbox.
            ootmm::twos2h::Ootmm2s2hAnnounceForeignPickup(id->checkId.c_str());
            ootmm::twos2h::NotifyCheckCollected(id->checkId);
        }
    }
}

struct Xflag { int sceneId, setupId, roomId, id; };

// Ported from OoTMM MM En_Kusa.c EnKusa_Aliases.
void GrassAlias(Xflag& x) {
    switch (x.sceneId) {
        case 0x00: // SOUTHERN_SWAMP_CLEAR -> SOUTHERN_SWAMP
            x.sceneId = 0x45;
            x.id += (x.roomId == 0x00) ? 6 : 3;
            break;
        case 0x13: // IKANA_CANYON
            if (x.setupId == 3) { x.setupId = 0; x.id += 30; }
            break;
        case 0x37: // GREAT_BAY_COAST
            if (x.setupId == 1) { x.setupId = 0; x.id -= 4; }
            break;
        case 0x46: // WOODFALL
            if (x.setupId == 2) { x.setupId = 0; x.id += 8; }
            break;
    }
}

// Ported from OoTMM MM Obj_Tsubo.c ObjTsubo_Alias.
void PotAlias(Xflag& x) {
    switch (x.sceneId) {
        case 0x00: // SOUTHERN_SWAMP_CLEAR -> SOUTHERN_SWAMP
            x.sceneId = 0x45; x.id += 3;
            break;
        case 0x32: // GORON_SHRINE
            if (x.setupId == 1) {
                x.setupId = 0;
                if (x.roomId == 0) x.id -= 2;
                else if (x.roomId == 1) x.id += 3;
            }
            break;
        case 0x37: // GREAT_BAY_COAST
            if (x.setupId == 1) {
                x.setupId = 0;
                switch (x.id) {
                    case 13: x.id = 123; break; case 14: x.id = 124; break; case 15: x.id = 125; break;
                    case 16: x.id = 133; break; case 17: x.id = 119; break; case 18: x.id = 129; break;
                    case 19: x.id = 118; break; case 20: x.id = 128; break; case 21: x.id = 130; break;
                    case 22: x.id = 120; break; case 23: x.id = 121; break; case 24: x.id = 62; break;
                    case 25: x.id = 61; break;  case 26: x.id = 63; break;  case 27: x.id = 131; break;
                }
            }
            break;
        case 0x38: // ZORA_CAPE
            if (x.setupId == 1) { x.setupId = 0; x.id += 9; }
            break;
        case 0x46: // WOODFALL
            if (x.setupId == 2) { x.setupId = 0; x.id -= 36; }
            break;
        case 0x5a: // MOUNTAIN_VILLAGE_SPRING -> WINTER
            x.sceneId = 0x50; x.id = 38;
            break;
        case 0x6b: // GORON_RACETRACK
            x.setupId = 0;
            break;
    }
}

// Ported from OoTMM MM En_Item00.c EnItem00_AliasFreestandingRupee (freestanding rupee actors).
void RupeeAlias(Xflag& x) {
    switch (x.sceneId) {
        case 0x46: // WOODFALL
            if (x.setupId == 2) { x.setupId = 0; x.id -= 37; }
            break;
        case 0x70: // CLOCK_TOWN_LAUNDRY_POOL
            switch (x.id) {
                case 0x14: case 0x15: x.id = 0x13; break;
                case 0x17: case 0x18: x.id = 0x16; break;
                case 0x1a: case 0x1b: x.id = 0x19; break;
            }
            break;
        case 0x5d: // TWIN_ISLANDS (winter) -> spring
            x.sceneId = 0x5e;
            x.id -= 18;
            break;
        case 0x18: // INVERTED_STONE_TOWER_TEMPLE
            if (x.roomId == 0x03) {
                switch (x.id) {
                    case 0: x.roomId = 0x01; x.id = 0; break;
                    case 3: x.roomId = 0x01; x.id = 1; break;
                    case 4: x.roomId = 0x01; x.id = 2; break;
                }
            }
            break;
    }
}

// Ported from OoTMM MM En_Ishi.c EnIshi_Alias (small rocks / boulders).
void RockAlias(Xflag& x) {
    switch (x.sceneId) {
        case 0x32: // GORON_SHRINE
            if (x.setupId == 1) { x.setupId = 0; x.id -= 5; }
            break;
        case 0x38: // ZORA_CAPE
            x.setupId = 0;
            break;
        case 0x37: // GREAT_BAY_COAST
            if (x.setupId == 1) {
                x.setupId = 0;
                switch (x.id) {
                    case 73: x.id = 77; break;  case 74: x.id = 70; break;  case 75: x.id = 86; break;
                    case 76: x.id = 78; break;  case 77: x.id = 71; break;  case 78: x.id = 74; break;
                    case 79: x.id = 72; break;  case 80: x.id = 94; break;  case 81: x.id = 72; break;
                    case 82: x.id = 76; break;  case 83: x.id = 79; break;  case 84: x.id = 75; break;
                    case 85: x.id = 89; break;  case 86: x.id = 69; break;  case 87: x.id = 91; break;
                    case 88: x.id = 90; break;  case 89: x.id = 66; break;  case 90: x.id = 80; break;
                    case 91: x.id = 88; break;  case 92: x.id = 92; break;  case 93: x.id = 68; break;
                    case 94: x.id = 93; break;  case 95: x.id = 67; break;  case 96: x.id = 81; break;
                    case 97: x.id = 84; break;  case 98: x.id = 85; break;  case 99: x.id = 83; break;
                    case 100: x.id = 87; break; case 101: x.id = 103; break; case 102: x.id = 82; break;
                    case 103: x.id = 99; break; case 104: x.id = 97; break;  case 105: x.id = 95; break;
                    case 106: x.id = 98; break; case 107: x.id = 96; break;  case 108: x.id = 102; break;
                    case 109: x.id = 101; break; case 110: x.id = 100; break;
                }
            }
            break;
    }
}

// Ported from OoTMM MM Obj_Swprize.c ObjSzprize_Alias (soft soil).
void SoilAlias(Xflag& x) {
    if (x.sceneId == 0x37) { // GREAT_BAY_COAST
        x.setupId = 0;
    }
}

// Ported from OoTMM MM Obj_Grass_Unit.c ObjGrassUnit_Alias (manager-grass packs).
void GrassUnitAlias(Xflag& x) {
    if (x.sceneId == 0x00) { // SOUTHERN_SWAMP_CLEAR -> SOUTHERN_SWAMP
        x.sceneId = 0x45;
        if (x.roomId == 0x00) {
            x.id += 2;
        }
    }
}

// Ported from OoTMM MM En_Snowwd.c EnSnowwd_Alias (snowwood / roll-breakable snow trees).
void SnowwdAlias(Xflag& x) {
    switch (x.sceneId) {
        case 0x1C: // PATH_TO_MOUNTAIN_VILLAGE
            if (x.setupId == 1) { x.setupId = 0; x.id -= 5; }
            break;
        case 0x5B: // PATH_TO_SNOWHEAD
            if (x.setupId == 1) {
                x.setupId = 0;
                switch (x.id) {
                    case 0: x.id = 24; break;
                    case 1: x.id = 23; break;
                    case 2: x.id = 22; break;
                    case 3: x.id = 25; break;
                }
            }
            break;
    }
}

// Ported from OoTMM MM Obj_Yasi.c ObjYasi_Alias (palm trees).
void YasiAlias(Xflag& x) {
    switch (x.sceneId) {
        case 0x38: // ZORA_CAPE
            if (x.setupId == 1) { x.setupId = 0; x.id -= 1; }
            break;
        case 0x37: // GREAT_BAY_COAST
            if (x.setupId == 1) {
                x.setupId = 0;
                switch (x.id) {
                    case 31: x.id = 10; break;
                    case 32: x.id = 13; break;
                    case 33: x.id = 11; break;
                    case 34: x.id = 12; break;
                }
            }
            break;
    }
}

// Ported from OoTMM MM Obj_Tree.c ObjTree_Alias (generic forked/round trees).
void ObjTreeAlias(Xflag& x) {
    switch (x.sceneId) {
        case 0x6B: // GORON_RACETRACK
            x.setupId = 0;
            break;
        case 0x6E: // NORTH_CLOCK_TOWN
            if (x.setupId == 1) {
                x.setupId = 0;
                switch (x.id) {
                    case 11: x.id = 7; break;
                    case 12: x.id = 21; break;
                }
            }
            break;
    }
}

// og Obj_Snowball.c ObjSnowball_Alias (large snowballs); sceneId unchanged (unlike the small-snowball alias).
void SnowballAlias(Xflag& x) {
    if (x.sceneId == 0x1C) { // PATH_TO_MOUNTAIN_VILLAGE
        switch (x.id) {
            case 28: case 23: x.id = 26; break;
            case 24: case 19: x.id = 42; break;
            case 27: case 29: x.id = 30; break;
            case 46: case 22: x.id = 31; break;
            case 48: case 20: x.id = 43; break;
            case 45: case 47: x.id = 41; break;
            case 25: case 21: x.id = 44; break;
        }
    } else if (x.sceneId == 0x50) { // MOUNTAIN_VILLAGE_WINTER
        switch (x.id) {
            case 12: case 13: x.id = 17; break;
            case 45: case 16: x.id = 14; break;
            case 48: x.id = 46; break;
            case 15: case 51: x.id = 52; break;
            case 47: case 44: x.id = 18; break;
        }
    } else if (x.sceneId == 0x5D) { // TWIN_ISLANDS_WINTER
        switch (x.id) {
            case 14: x.id = 59; break;
            case 16: case 46: x.id = 58; break;
            case 20: case 48: x.id = 57; break;
            case 13: case 51: x.id = 55; break;
            case 17: case 42: x.id = 22; break;
            case 41: case 29: x.id = 60; break;
            case 53: case 43: x.id = 19; break;
            case 50: x.id = 5; break;
            case 40: case 47: x.id = 56; break;
            case 44: case 52: x.id = 30; break;
            case 21: case 28: x.id = 54; break;
            case 45: case 49: x.id = 18; break;
            case 15: x.id = 61; break;
        }
    }
}

// og Obj_Snowball2.c ObjSnowball2_Alias (small snowballs); MUTATES sceneId spring->winter — keep separate from SnowballAlias.
void Snowball2Alias(Xflag& x) {
    if (x.sceneId == 0x5A) { // MOUNTAIN_VILLAGE_SPRING -> WINTER
        switch (x.id) {
            case 45: x.sceneId = 0x50; x.id = 41; break;
            case 47: case 48: case 49: case 50: x.sceneId = 0x50; x.id += 6; break;
            default: break; // og UNREACHABLE for other spring ids; leave as-is (MISS -> vanilla).
        }
    }
    if (x.sceneId == 0x5B && x.setupId == 1) { // PATH_TO_SNOWHEAD
        switch (x.id) {
            case 17: case 18: case 19: x.id -= 8; x.setupId = 0; break;
        }
    }
    if (x.sceneId == 0x5C && x.setupId == 1) { // SNOWHEAD (region)
        switch (x.id) {
            case 11: x.id = 43; x.setupId = 0; break;
            case 12: x.id = 44; x.setupId = 0; break;
            case 13: x.id = 45; x.setupId = 0; break;
            case 20: x.id = 42; x.setupId = 0; break;
        }
    }
}

// og Obj_Kibako2.c ObjKibako2_Alias: Goron Village spring -> winter; Obj_Kibako (small crate) has no MM alias.
void CrateAlias(Xflag& x) {
    if (x.sceneId == 0x48) { // GORON_VILLAGE_SPRING -> WINTER
        x.sceneId = 0x4D;
    }
}

// Mirror of OoTMM comboXflagInit's MM grotto disambiguation: the physical grotto rooms are shared
// between many grotto instances, so OoTMM keys generic grottos by the grotto content byte and the
// Great Bay Coast cow grotto by its own room id. 2S2H keeps the content byte in
// respawn[RESPAWN_MODE_UNK_3].data (same values the native chestGrottoMap/cowGrottoMap key on).
void MmGrottoRemap(Xflag& x) {
    if (x.sceneId != SCENE_KAKUSIANA) {
        return;
    }
    const s8 grottoData = static_cast<s8>(gSaveContext.respawn[RESPAWN_MODE_UNK_3].data);
    if (x.roomId == 0x04) { // generic grottos
        x.roomId = 0x20 | (grottoData & 0x1f);
    } else if (x.roomId == 0x0a && grottoData == -1) { // Great Bay Coast cow grotto
        x.roomId = 0x0f;
    }
}

Xflag MakeXflag(Actor* actor) {
    Xflag x;
    x.sceneId = gPlayState->sceneId;
    // og room.c updateSceneSetup: xflag setupId is honored only for this curated scene set, forced 0 everywhere else (incl. grottos).
    static const struct { s16 sceneId; int extraCount; } kExtraSceneSetups[] = {
        { SCENE_IKANA, 3 },            { SCENE_13HUBUKINOMITI, 1 }, { SCENE_16GORON_HOUSE, 1 },
        { SCENE_33ZORACITY, 1 },       { SCENE_30GYOSON, 1 },       { SCENE_31MISAKI, 1 },
        { SCENE_DEKU_KING, 1 },        { SCENE_21MITURINMAE, 2 },   { SCENE_14YUKIDAMANOMITI, 1 },
        { SCENE_12HAKUGINMAE, 1 },     { SCENE_GORONRACE, 1 },      { SCENE_BACKTOWN, 1 },
    };
    const int setup = gSaveContext.sceneLayer;
    int resolved = 0;
    for (const auto& e : kExtraSceneSetups) {
        if (gPlayState->sceneId == e.sceneId) {
            resolved = (setup > e.extraCount) ? 0 : setup;
            break;
        }
    }
    x.setupId = resolved;
    x.roomId = actor->room;
    x.id = GetActorListIndex(actor);
    MmGrottoRemap(x);
    return x;
}

std::map<std::pair<int, int>, std::string> gMap;
bool gBuilt = false;

void BuildMap() {
    gBuilt = true;
    gMap.clear();
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    if (seed == nullptr) return;
    int n = 0;
    for (const ootmm::ItemPlacement& p : seed->placements) {
        if (p.check.game != ootmm::Game::Mm) continue;
        const std::string& t = p.check.type;
        if (t != "grass" && t != "pot" && t != "crate" && t != "barrel" && t != "bush" &&
            t != "snowball" && t != "tree" && t != "wonder" && t != "rupee" && t != "heart" &&
            t != "fairy" && t != "rock" && t != "icicle" && t != "hive" && t != "soil" &&
            t != "butterfly" && t != "redboulder")
            continue;
        if (!p.check.sceneId.has_value() || !p.check.flag.has_value()) continue;
        // Key = the raw OoTMM xflag: (sliceId << 16) | (setup << 14) | (room << 8) | actorIndex.
        gMap[{ static_cast<int>(*p.check.sceneId), static_cast<int>(*p.check.flag) }] = p.check.id;
        ++n;
    }
    SPDLOG_INFO("[OoTMM] MM collectible shuffle: {} xflag checks mapped", n);
}

// Slice-aware seed lookup: full OoTMM xflag key including the sub-slice (bush of a grass pack,
// wonder-tag drop ordinal, fountain-fairy index, rupee-cluster index; 0 for single-drop actors).
const std::string* LookupCheck(const Xflag& x, int slice) {
    if (!gBuilt) BuildMap();
    if (x.id < 0 || x.id == 0xff) return nullptr;
    const int key = ((slice & 0xFF) << 16) | ((x.setupId & 0x3) << 14) | ((x.roomId & 0x3F) << 8) | (x.id & 0xFF);
    const auto it = gMap.find({ x.sceneId, key });
    return (it != gMap.end()) ? &it->second : nullptr;
}

bool IsCheckCompleted(const std::string& checkId) {
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    return rt != nullptr && rt->IsCheckCompleted(ootmm::Game::Mm, checkId);
}

// Spawn the tagged walk-over collectible (real representative item model; delivery through
// ootmm_core on pickup). Shared by every fallback path in this file.
EnItem00* SpawnOotmmCollectible(f32 px, f32 py, f32 pz, const std::string& checkId, s16 extraFlags) {
    const RandoItemId model = ootmm::twos2h::OotmmDrawItemForCheck(checkId);
    // Resolve the placed item's VISUAL id (og cloakTraps: traps disguise as a major item) so
    // cross-game (OoT) items draw their REAL foreign model and traps draw their cloak.
    std::string itemId;
    if (const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime()) {
        if (const ootmm::Seed* seed = rt->ActiveSeed()) {
            if (const ootmm::ItemPlacement* p = seed->FindPlacement(ootmm::Game::Mm, checkId)) {
                const std::string& visualId = ootmm::twos2h::OotmmVisualItemId(*p, *seed);
                // Fairy bottles must take the foreign path (ported OoT fairy-container model) even when MM-native; MM_FAIRY excluded.
                const bool isFairyDrop = visualId.find("BOTTLE_FAIRY") != std::string::npos ||
                                         visualId == "OOT_FAIRY" || visualId == "OOT_FAIRY_BIG" ||
                                         visualId == "SHARED_FAIRY";
                // Traps must ALWAYS take the foreign path so OotmmDrawTrapById renders the trap art.
                const bool isTrap = visualId.find("_TRAP_") != std::string::npos;
                if (p->item.game != ootmm::Game::Mm || visualId != p->item.id || isFairyDrop || isTrap) {
                    itemId = visualId;
                }
            }
        }
    }
    EnItem00* drop = CustomItem::Spawn(px, py, pz, 0,
                                       static_cast<s16>(CustomItem::KILL_ON_TOUCH | CustomItem::ABLE_TO_ZORA_RANG |
                                                        extraFlags),
                                       static_cast<s16>(model), (ActorFunc)OotmmCollectiblePickup,
                                       (ActorFunc)OotmmCollectibleDraw);
    if (drop != nullptr) {
        ObjectExtension::GetInstance().Set<OotmmMmCollectibleId>(&drop->actor,
                                                                 OotmmMmCollectibleId{ checkId, itemId });
    }
    return drop;
}

// og En_Item00_DropCustom parity: a NOTHING placement never spawns a ground actor — the check
// completes directly (the delivery pipeline's silent-junk rules apply); anything else drops the
// tagged walk-over collectible.
void DeliverOrSpawn(f32 px, f32 py, f32 pz, const std::string& checkId, s16 extraFlags) {
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    const ootmm::ItemPlacement* p = seed != nullptr ? seed->FindPlacement(ootmm::Game::Mm, checkId) : nullptr;
    if (p != nullptr && p->item.id == "NOTHING") {
        ootmm::twos2h::NotifyCheckCollected(checkId);
        return;
    }
    SpawnOotmmCollectible(px, py, pz, checkId, extraFlags);
}

// Butterfly identity: Obj_Mure children key on the SPAWNER's xflag with sliceId = index in the
// pack; standalone butterflies key on their own actor index with slice 0.
const std::string* ResolveButterflyCheck(Actor* actor) {
    Actor* parent = actor->parent;
    if (parent != nullptr && parent->id == ACTOR_OBJ_MURE) {
        ObjMure* mure = (ObjMure*)parent;
        int slice = -1;
        for (int i = 0; i < OBJMURE_MAX_SPAWNS; ++i) {
            if (mure->children[i] == actor) {
                slice = i;
                break;
            }
        }
        if (slice < 0) return nullptr;
        Xflag x = MakeXflag(parent);
        // Port of og ObjMure_AliasButterfly: Great Bay Coast packs are cataloged on setup 1.
        if (x.sceneId == 0x37 && x.setupId == 0) {
            x.setupId = 1;
            x.id += 69;
        }
        return LookupCheck(x, slice);
    }
    Xflag x = MakeXflag(actor);
    return LookupCheck(x, 0);
}

enum Kind { K_GRASS, K_POT, K_CRATE, K_ROCK, K_SOIL, K_TREE, K_SNOWBALL };

bool Handle(Actor* actor, Kind kind) {
    if (actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return false;

    // Defer to 2S2H's native rando path when it has already claimed this actor: the native
    // detection sets the actor's rando check id at init, its own VB_*_DROP_COLLECTIBLE handler
    // drops the ground collectible, and CheckQueue bridges the pickup to ootmm_core. Handling it
    // here too would double-drop. We only fill the gap where the native path left the actor
    // unclaimed (RC_UNKNOWN) despite the check being shuffled.
    if (Rando::ActorBehavior::GetObjectRandoCheckId(actor) != RC_UNKNOWN) return false;

    // Obj_Mure2-spawned children (grass rings/packs, rock rings) carry their check in the tag
    // written at spawn — they have no stable actor-list index for the xflag path below.
    if (const OotmmMure2ChildId* mid = ObjectExtension::GetInstance().Get<OotmmMure2ChildId>(actor)) {
        if (IsCheckCompleted(mid->checkId)) return false; // vanilla drop once collected
        SpawnOotmmCollectible(actor->world.pos.x, actor->world.pos.y, actor->world.pos.z, mid->checkId,
                              CustomItem::TOSS_ON_SPAWN);
        return true;
    }

    Xflag x = MakeXflag(actor);
    if (x.id < 0 || x.id == 0xff) return false;
    if (kind == K_GRASS) GrassAlias(x);
    else if (kind == K_POT) PotAlias(x);
    else if (kind == K_ROCK) RockAlias(x);
    else if (kind == K_SOIL) SoilAlias(x);
    else if (kind == K_TREE) {
        // og has a per-tree-actor alias; En_Wood02 has none.
        if (actor->id == ACTOR_EN_SNOWWD) SnowwdAlias(x);
        else if (actor->id == ACTOR_OBJ_YASI) YasiAlias(x);
        else if (actor->id == ACTOR_OBJ_TREE) ObjTreeAlias(x);
    } else if (kind == K_SNOWBALL) {
        // Large vs small snowball alias tables differ (small mutates sceneId); dispatch by actor id.
        if (actor->id == ACTOR_OBJ_SNOWBALL) SnowballAlias(x);
        else if (actor->id == ACTOR_OBJ_SNOWBALL2) Snowball2Alias(x);
    } else if (kind == K_CRATE) {
        // Only Obj_Kibako2 has an MM alias; gate on actor id so barrels/icicles routed through K_CRATE aren't remapped.
        if (actor->id == ACTOR_OBJ_KIBAKO2) CrateAlias(x);
    }
    const std::string* checkId = LookupCheck(x, 0);
    if (checkId == nullptr) {
        // Diagnostic parity with the OoT side: an unmatched collectible falls through to the
        // vanilla drop. Logging the computed key shows which scene/kind/csvId the xflag is missing.
        SPDLOG_INFO("[OoTMM] MM collectible MISS kind={} scene=0x{:02x} setup={} room=0x{:02x} actorIdx={}",
                    static_cast<int>(kind), x.sceneId, x.setupId, x.roomId, x.id);
        return false;
    }
    if (ootmm::twos2h::CheckHasNativeRc(*checkId)) return false; // native rando owns this check
    if (IsCheckCompleted(*checkId)) return false;                // vanilla drop for completed checks

    // Ground-drop fallback: spawn a cosmetic CustomItem the player walks over (KILL_ON_TOUCH),
    // rendered as the real representative item, and deliver the REAL item via ootmm_core on
    // pickup -- mirroring the native rando path and the OoT side, NOT an instant grant on break.
    SPDLOG_INFO("[OoTMM] MM collectible HIT (gap) kind={} scene=0x{:02x} -> {}", static_cast<int>(kind), x.sceneId,
                *checkId);
    SpawnOotmmCollectible(actor->world.pos.x, actor->world.pos.y, actor->world.pos.z, *checkId,
                          CustomItem::TOSS_ON_SPAWN);
    return true;
}

// --- Manager-owned grass (Obj_Grass / Obj_Grass_Unit packs) ---------------------------------
//
// Non-actor grass: each Obj_Grass_Unit registers ONE ObjGrassGroup on the singleton manager
// during its Init and then kills itself. OoTMM keys these bushes by the UNIT's xflag with
// sliceId = the bush index inside the group. We stamp each element with its OoTMM checkId at
// unit death (the group was appended just before), exactly mirroring OoTMM's per-pack xflags.
int sSeenGrassGroups = 0;

void TagGrassGroupsFromUnit(Actor* unit) {
    if (sGrassManager == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
    const int active = sGrassManager->activeGrassGroups;
    if (sSeenGrassGroups > active) sSeenGrassGroups = 0; // manager was recreated
    Xflag x = MakeXflag(unit);
    GrassUnitAlias(x);
    for (int g = sSeenGrassGroups; g < active; ++g) {
        ObjGrassGroup* group = &sGrassManager->grassGroups[g];
        for (int j = 0; j < group->count; ++j) {
            const std::string* checkId = LookupCheck(x, j);
            if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId)) continue;
            ObjectExtension::GetInstance().Set<OotmmGrassElemId>(&group->elements[j],
                                                                 OotmmGrassElemId{ *checkId });
        }
    }
    sSeenGrassGroups = active;
}

// CSMC container category for a fallback-owned grass check: the placed item's (agony-gated)
// RandoItemType, resolved through the same representative mapping the native sync stores.
RandoItemType OotmmGrassTypeForCheckId(const std::string& checkId) {
    const RandoItemId ri = ootmm::twos2h::OotmmDrawItemForCheck(checkId);
    return ootmm::twos2h::Ootmm2s2hCsmcEffectiveType(Rando::StaticData::Items[ri].randoItemType);
}

// Fallback pot CSMC identity + draw (installed by the VB_POT_DRAW_BE_OVERRIDDEN handler below):
// re-resolves the (agony-gated) category each frame so the color reveals live, and reverts to
// the vanilla pot once the check is collected.
struct OotmmPotCsmcId {
    std::string checkId;
};
ObjectExtension::Register<OotmmPotCsmcId> gOotmmPotCsmcIdReg;

void OotmmPotFallbackDraw(Actor* actor, PlayState* play) {
    const OotmmPotCsmcId* id = ObjectExtension::GetInstance().Get<OotmmPotCsmcId>(actor);
    if (id == nullptr || IsCheckCompleted(id->checkId) ||
        ootmm::twos2h::Ootmm2s2hCheckIdIsVanillaJunk(id->checkId)) {
        // Vanilla pot: collected, or an og CSMC_NORMAL (junk) check with contents revealed —
        // og never highlights junk (pre-agony the category gate keeps it MAJOR gold instead).
        ObjTsubo_Draw(actor, play);
        return;
    }
    Rando::ActorBehavior::ObjTsuboRandoDrawForType(actor, play, OotmmGrassTypeForCheckId(id->checkId));
}

// Flying pots (En_Tubo_Trap): og colors them with the standard pot CSMC. They are outside the
// native pot map, so the fallback owns them entirely; the vanilla branch must call the actor's
// OWN draw (a plain dungeon-pot DL) — ObjTsubo_Draw would misread the params as a pot type.
void OotmmTuboTrapCsmcDraw(Actor* actor, PlayState* play) {
    const OotmmPotCsmcId* id = ObjectExtension::GetInstance().Get<OotmmPotCsmcId>(actor);
    if (id == nullptr || IsCheckCompleted(id->checkId) ||
        ootmm::twos2h::Ootmm2s2hCheckIdIsVanillaJunk(id->checkId)) {
        EnTuboTrap_Draw(actor, play);
        return;
    }
    Rando::ActorBehavior::ObjTsuboRandoDrawForType(actor, play, OotmmGrassTypeForCheckId(id->checkId));
}

// og crate art baked by the launcher (ForeignModelMods.cpp); nullptr -> fall back to a vanilla crate DL.
extern "C" void* Ootmm2s2hCsmcBakedDlForType(const char* family, int randoItemType);

// og Obj_Kibako{,2} DrawWithTexture parity: baked per-category crate DL; vanilla junk crate when collected/revealed-junk.
void OotmmSmallCrateCsmcDraw(Actor* actor, PlayState* play) {
    const OotmmPotCsmcId* id = ObjectExtension::GetInstance().Get<OotmmPotCsmcId>(actor);
    if (id == nullptr || IsCheckCompleted(id->checkId) ||
        ootmm::twos2h::Ootmm2s2hCheckIdIsVanillaJunk(id->checkId)) {
        Gfx_DrawDListOpa(play, (Gfx*)gSmallJunkCrateDL);
        return;
    }
    const RandoItemType type = OotmmGrassTypeForCheckId(id->checkId);
    if (void* baked = Ootmm2s2hCsmcBakedDlForType("SmallCrate", type)) {
        Gfx_DrawDListOpa(play, (Gfx*)baked);
        return;
    }
    Gfx_DrawDListOpa(play, (Gfx*)gSmallJunkCrateDL);
}

void OotmmLargeCrateCsmcDraw(Actor* actor, PlayState* play) {
    const OotmmPotCsmcId* id = ObjectExtension::GetInstance().Get<OotmmPotCsmcId>(actor);
    if (id == nullptr || IsCheckCompleted(id->checkId) ||
        ootmm::twos2h::Ootmm2s2hCheckIdIsVanillaJunk(id->checkId)) {
        Gfx_DrawDListOpa(play, (Gfx*)gLargeJunkCrateDL);
        return;
    }
    const RandoItemType type = OotmmGrassTypeForCheckId(id->checkId);
    if (void* baked = Ootmm2s2hCsmcBakedDlForType("Crate", type)) {
        Gfx_DrawDListOpa(play, (Gfx*)baked);
        return;
    }
    Gfx_DrawDListOpa(play, (Gfx*)gLargeJunkCrateDL);
}

// Fallback bush CSMC draw, installed by the VB_KUSA_BUSH_DRAW_BE_OVERRIDDEN handler below. That
// VB fires from EnKusa_WaitObject — an UPDATE action choosing which draw function to install —
// so the handler must never draw there (no open OPA buffer: the Laundry Pool entry crash).
// Re-resolves the check each frame so the agony reveal is live, and reverts to the vanilla bush
// once collected / for revealed junk (og never highlights junk-category checks).
// og EnKusa2_DrawImpl CSMC state: before any bush in a keaton clump is cut, the nine bushes
// cycle through the nine slice checks' colors (a new assignment every 5 frames — all colors
// visible at once); after the first cut every bush shows the color of the NEXT drop ordinal,
// i.e. what cutting any bush would actually yield. Scene-scoped, like og's overlay statics.
bool sKusa2Disturbed = false;
int sKusa2DisturbedScene = -1;
uint32_t sKusa2DrawFrame = 0;
int sKusa2DrawIndex = 0;

void OotmmKusaBushFallbackDraw(Actor* actor, PlayState* play) {
    const std::string* checkId = nullptr;
    if (const OotmmMure2ChildId* mid = ObjectExtension::GetInstance().Get<OotmmMure2ChildId>(actor)) {
        checkId = &mid->checkId; // dynamic Obj_Mure2 child: check tagged at spawn
    } else {
        Xflag x = MakeXflag(actor);
        if (x.id >= 0 && x.id != 0xff) {
            GrassAlias(x);
            const std::string* c = LookupCheck(x, 0);
            if (c != nullptr && !ootmm::twos2h::CheckHasNativeRc(*c)) {
                checkId = c;
            }
        }
    }
    if (checkId != nullptr && !IsCheckCompleted(*checkId) &&
        !ootmm::twos2h::Ootmm2s2hCheckIdIsVanillaJunk(*checkId)) {
        Rando::ActorBehavior::EnKusaBushRandoDrawForType(actor, play, OotmmGrassTypeForCheckId(*checkId));
        return;
    }
    EnKusa_DrawBush(actor, play);
}

// Carry draw for a lifted OoTMM-owned bush: check id is tagged on the carried grassElem (OotmmGrassElemId) before lift.
void OotmmGrassCarryFallbackDraw(Actor* actor, PlayState* play) {
    const ObjGrassCarry* carry = (const ObjGrassCarry*)actor;
    const OotmmGrassElemId* id = carry->grassElem != nullptr
        ? ObjectExtension::GetInstance().Get<OotmmGrassElemId>(carry->grassElem) : nullptr;
    if (id != nullptr && !IsCheckCompleted(id->checkId) &&
        !ootmm::twos2h::Ootmm2s2hCheckIdIsVanillaJunk(id->checkId)) {
        Rando::ActorBehavior::EnKusaBushRandoDrawForType(actor, play, OotmmGrassTypeForCheckId(id->checkId));
        return;
    }
    EnKusa_DrawBush(actor, play);
}

bool HandleGrassElem(ObjGrassElement* elem, f32 px, f32 py, f32 pz) {
    if (elem == nullptr || !ootmm::twos2h::HasPcSeed()) return false;
    if (Rando::ActorBehavior::GetObjectRandoCheckId(elem) != RC_UNKNOWN) return false; // native owns
    const OotmmGrassElemId* id = ObjectExtension::GetInstance().Get<OotmmGrassElemId>(elem);
    if (id == nullptr) return false;
    if (IsCheckCompleted(id->checkId)) return false; // vanilla drop once collected
    SpawnOotmmCollectible(px, py, pz, id->checkId, CustomItem::TOSS_ON_SPAWN);
    return true;
}

} // namespace

// og ObjSnowball_Draw / ObjSnowball2_Draw CSMC parity: the snowball keeps its vanilla model and
// gets a prim-color tint by check category — white when vanilla/collected/revealed-junk, gold
// before the agony reveal, and gray instead of the palette's white for skulltula tokens (white
// is invisible on snow). Global scope: OPEN_DISPS block-declares the FrameInterpolation helpers
// (see the ObjGrass.cpp note). Runs from ShouldActorDraw, i.e. right before the vanilla draw;
// the prim color must be written EVERY snowball so one tint can't bleed into the next.
static void OotmmSnowballPreDraw(Actor* actor, bool* /*should*/) {
    // The seed's own csmc setting decides (CamcEnabled below), NOT the native gRando.CSMC CVar.
    if (actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) {
        return;
    }
    u8 r = 255;
    u8 g = 255;
    u8 b = 255;
    const std::string* checkId = nullptr;
    const RandoCheckId rc = Rando::ActorBehavior::GetObjectRandoCheckId(actor);
    if (rc != RC_UNKNOWN) {
        checkId = ootmm::twos2h::CheckIdForRc(rc);
    } else {
        Xflag x = MakeXflag(actor);
        if (x.id >= 0 && x.id != 0xff) {
            // Apply og's per-actor snowball alias or the xflag never matches the seed key in the snow scenes.
            if (actor->id == ACTOR_OBJ_SNOWBALL) SnowballAlias(x);
            else if (actor->id == ACTOR_OBJ_SNOWBALL2) Snowball2Alias(x);
            const std::string* c = LookupCheck(x, 0);
            if (c != nullptr && !ootmm::twos2h::CheckHasNativeRc(*c)) {
                checkId = c;
            }
        }
    }
    if (checkId != nullptr && !IsCheckCompleted(*checkId)) {
        const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
        if (seed != nullptr) {
            ootmm::CamcCategory cat = ootmm::CamcCategory::Major; // "could be anything" gold
            if (ootmm::CamcEnabled(*seed, rt->HasObtainedAgony())) {
                cat = ootmm::CamcCategory::Normal;
                if (const ootmm::ItemPlacement* p = seed->FindPlacement(ootmm::Game::Mm, *checkId)) {
                    cat = ootmm::CamcCategoryForItem(ootmm::twos2h::OotmmVisualItemId(*p, *seed), p->item.game, *seed);
                }
            }
            if (cat == ootmm::CamcCategory::Spider) {
                r = g = b = 0x90; // og: gray token tint
            } else if (cat != ootmm::CamcCategory::Normal) {
                const ootmm::CamcColor c = ootmm::CamcTypeColor(cat);
                r = c.r;
                g = c.g;
                b = c.b;
            }
        }
    }
    OPEN_DISPS(gPlayState->state.gfxCtx);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0x80, r, g, b, 255);
    CLOSE_DISPS(gPlayState->state.gfxCtx);
}

// --- OoTMM save mechanic (pause save + post-save options prompt) -----------------------------------
// OoTMM sessions force MM's pause-save on (B on the pause menu -> the vanilla save prompt, persisted
// through the owl-slot + pauseSaveEntrance path), matching OoT's save-anywhere. After the save the
// kaleido overlay queues this REAL in-game three-choice prompt: Continue / Return to Spawn / Quit to
// Menu — the MM counterpart of OoT's TEXT_OOTMM_SAVE_OPTIONS dialog.
static bool sMmSavePromptQueued = false;
static bool sMmSavePromptOpen = false;

extern "C" bool Ootmm2s2h_PauseSaveActive(void) {
    return ootmm::twos2h::CoordinatorActive();
}

extern "C" bool Ootmm2s2h_HasPcSeed(void) {
    return ootmm::twos2h::HasPcSeed();
}

extern "C" void Ootmm2s2h_QueueSaveOptionsPrompt(void) {
    if (ootmm::twos2h::CoordinatorActive()) {
        sMmSavePromptQueued = true;
    }
}

static void OotmmMmSavePrompt_OnFrame() {
    if (!ootmm::twos2h::CoordinatorActive() || gPlayState == nullptr) {
        return;
    }
    Player* player = GET_PLAYER(gPlayState);
    if (player == nullptr) {
        return;
    }
    if (sMmSavePromptQueued) {
        // Wait until the pause menu is fully closed and the message system is idle.
        if (gPlayState->pauseCtx.state != PAUSE_STATE_OFF || gPlayState->msgCtx.msgMode != MSGMODE_NONE) {
            return;
        }
        sMmSavePromptQueued = false;
        sMmSavePromptOpen = true;
        // Working MM three-choice layout (same format as the Tingle-map shop dialog): each
        // choice line starts with \x02 (green), \xC3 (three-choice mode) follows the FIRST
        // choice's color code, lines break with \x11 and choice text is indented so the
        // selection cursor (drawn at x=48) doesn't overlap it. autoFormat off so the auto
        // line wrapper can't disturb the control codes — which also skips the automatic 0xBF
        // message terminator, so append it explicitly (EnsureMessageEnd); without it the
        // message decoder runs off the end of the font buffer and crashes.
        CustomMessage::Entry entry;
        entry.autoFormat = false;
        entry.msg = "Game saved.\x11"
                    "\x02\xC3"
                    "  Continue\x11"
                    "\x02"
                    "  Return to Spawn\x11"
                    "\x02"
                    "  Quit Game";
        CustomMessage::EnsureMessageEnd(&entry.msg);
        CustomMessage::StartTextbox(entry.msg, entry);
        return;
    }
    if (sMmSavePromptOpen) {
        // Choice dialogs are normally DRIVEN by the talking actor (cursor movement runs in
        // Message_Update, but confirming and closing is the actor's job). This prompt has no
        // actor, so drive it here: hold the player still while it's open and consume the
        // choice on A/B.
        const u8 textState = Message_GetState(&gPlayState->msgCtx);
        if (textState == TEXT_STATE_NONE || gPlayState->msgCtx.msgMode == MSGMODE_NONE) {
            sMmSavePromptOpen = false; // closed some other way; treat as Continue
            return;
        }
        player->actor.freezeTimer = 2;
        if (textState == TEXT_STATE_CHOICE && Message_ShouldAdvance(gPlayState)) {
            const s32 choice = gPlayState->msgCtx.choiceIndex;
            Audio_PlaySfx(NA_SE_SY_DECIDE);
            Message_CloseTextbox(gPlayState);
            sMmSavePromptOpen = false;
            switch (choice) {
                case 1: // Return to Spawn (MM's session spawn: South Clock Town, the seed's MM start)
                    gPlayState->nextEntrance = ENTRANCE(SOUTH_CLOCK_TOWN, 0);
                    gPlayState->transitionTrigger = TRANS_TRIGGER_START;
                    gPlayState->transitionType = TRANS_TYPE_FADE_BLACK;
                    break;
                case 2: // Quit to Menu: close the game — the coordinator ends the session and the
                        // launcher shows its menu. (An in-process reset would auto-boot the seed
                        // again now that the boot re-arms for the moon-crash cycle restart.)
                    Ship::Context::GetInstance()->GetWindow()->Close();
                    break;
                default: // Continue
                    break;
            }
        }
    }
}

static void RegisterOotmm2s2hCollectibles() {
    // OoT-style save-anywhere for OoTMM sessions: B on the pause menu opens the save prompt.
    // Only ever sets *should to TRUE so it composes with the user's PauseSave CVar hook in
    // either registration order.
    REGISTER_VB_SHOULD(VB_SAVE_ON_B_BUTTON_IN_PAUSE_MENU, {
        if (ootmm::twos2h::CoordinatorActive() && SavingEnhancements_CanSave()) {
            Input* input = CONTROLLER1(&gPlayState->state);
            if (CHECK_BTN_ALL(input->press.button, BTN_B)) {
                *should = true;
            }
        }
    });
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnGameStateUpdate>(OotmmMmSavePrompt_OnFrame);

    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSaveLoad>([](s16 fileNum) {
        if (ootmm::twos2h::HasPcSeed()) { gBuilt = false; BuildMap(); }
    });

    // VB_GRASS_DROP_COLLECTIBLE covers all three grass shapes: single En_Kusa actors (flat
    // xflag), manager-owned ObjGrassElement bushes (unit xflag + bush sliceId, tagged at unit
    // death below), and a carried manager bush (Obj_Grass_Carry wraps the same element).
    REGISTER_VB_SHOULD(VB_GRASS_DROP_COLLECTIBLE, {
        const int actorId = va_arg(args, int);
        void* ptr = va_arg(args, void*);
        if (actorId == ACTOR_EN_KUSA) {
            if (Handle((Actor*)ptr, K_GRASS)) *should = false;
        } else if (actorId == ACTOR_OBJ_GRASS) {
            ObjGrassElement* elem = (ObjGrassElement*)ptr;
            if (HandleGrassElem(elem, elem->pos.x, elem->pos.y, elem->pos.z)) *should = false;
        } else if (actorId == ACTOR_OBJ_GRASS_CARRY) {
            ObjGrassCarry* carry = (ObjGrassCarry*)ptr;
            if (HandleGrassElem(carry->grassElem, carry->actor.world.pos.x, carry->actor.world.pos.y,
                                carry->actor.world.pos.z))
                *should = false;
        }
    });

    // CSMC coloring for FALLBACK-owned grass: the native draw override only engages for grass
    // whose element/actor got a native RandoCheckId, so grass known only to the OoTMM xflag
    // identity (e.g. the Termina Field packs) rendered vanilla-green. This VB fires from
    // EnKusa_WaitObject (UPDATE phase) to choose which draw function the bush gets — resolve
    // the check once here and INSTALL the fallback draw; drawing inline crashed on scene entry
    // (no open OPA buffer). The native handler runs too; it claims first when it knows the actor.
    REGISTER_VB_SHOULD(VB_KUSA_BUSH_DRAW_BE_OVERRIDDEN, {
        Actor* actor = va_arg(args, Actor*);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() ||
            !CVarGetInteger("gRando.CSMC", 0)) {
            return;
        }
        if (Rando::ActorBehavior::GetObjectRandoCheckId(actor) != RC_UNKNOWN) {
            return; // native CSMC colors it
        }
        const std::string* checkId = nullptr;
        if (const OotmmMure2ChildId* mid = ObjectExtension::GetInstance().Get<OotmmMure2ChildId>(actor)) {
            checkId = &mid->checkId; // dynamic Obj_Mure2 child: check tagged at spawn
        } else {
            Xflag x = MakeXflag(actor);
            if (x.id < 0 || x.id == 0xff) {
                return;
            }
            GrassAlias(x);
            const std::string* c = LookupCheck(x, 0);
            if (c != nullptr && !ootmm::twos2h::CheckHasNativeRc(*c)) {
                checkId = c;
            }
        }
        if (checkId == nullptr || IsCheckCompleted(*checkId)) {
            return;
        }
        actor->draw = OotmmKusaBushFallbackDraw;
        *should = false;
    });
    REGISTER_VB_SHOULD(VB_OBJGRASS_OPA_DRAW_BE_OVERRIDDEN, {
        ObjGrass* objGrass = va_arg(args, ObjGrass*);
        ObjGrassElement* grassElem = va_arg(args, ObjGrassElement*);
        s32 j = va_arg(args, s32);
        if (!*should || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() || !CVarGetInteger("gRando.CSMC", 0)) {
            return;
        }
        if (Rando::ActorBehavior::GetObjectRandoCheckId(grassElem) != RC_UNKNOWN) {
            return;
        }
        const OotmmGrassElemId* id = ObjectExtension::GetInstance().Get<OotmmGrassElemId>(grassElem);
        if (id == nullptr || IsCheckCompleted(id->checkId)) {
            return;
        }
        Rando::ActorBehavior::ObjGrassRandoDrawOpaForType(objGrass, grassElem, j,
                                                          OotmmGrassTypeForCheckId(id->checkId));
        *should = false;
    });
    REGISTER_VB_SHOULD(VB_OBJGRASS_XLU_DRAW_BE_OVERRIDDEN, {
        ObjGrass* objGrass = va_arg(args, ObjGrass*);
        ObjGrassElement* grassElem = va_arg(args, ObjGrassElement*);
        if (!*should || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() || !CVarGetInteger("gRando.CSMC", 0)) {
            return;
        }
        if (Rando::ActorBehavior::GetObjectRandoCheckId(grassElem) != RC_UNKNOWN) {
            return;
        }
        const OotmmGrassElemId* id = ObjectExtension::GetInstance().Get<OotmmGrassElemId>(grassElem);
        if (id == nullptr || IsCheckCompleted(id->checkId)) {
            return;
        }
        Rando::ActorBehavior::ObjGrassRandoDrawXluForType(objGrass, grassElem, OotmmGrassTypeForCheckId(id->checkId));
        *should = false;
    });

    // Carry draw for OoTMM-xflag bushes; the native handler only colors native-RC bushes.
    REGISTER_VB_SHOULD(VB_CARRY_GRASS_DRAW_BE_OVERRIDDEN, {
        ObjGrassCarry* grassCarryActor = va_arg(args, ObjGrassCarry*);
        if (!*should || grassCarryActor == nullptr || gPlayState == nullptr ||
            !ootmm::twos2h::HasPcSeed() || !CVarGetInteger("gRando.CSMC", 0)) {
            return;
        }
        if (Rando::ActorBehavior::GetObjectRandoCheckId(grassCarryActor->grassElem) != RC_UNKNOWN) {
            return; // native owns this bush
        }
        grassCarryActor->actor.draw = OotmmGrassCarryFallbackDraw;
        *should = false;
    });

    // CSMC texture for FALLBACK-owned pots: the native ObjTsubo override only engages for pots in
    // its curated potMap, so pots known only to the OoTMM xflag identity (e.g. Ancient Castle of
    // Ikana) rendered vanilla. This VB fires at pot SETUP and expects a persistent draw func, so
    // a live fallback check installs OotmmPotFallbackDraw (per-actor checkId via extension); the
    // native handler claims first when it knows the pot.
    REGISTER_VB_SHOULD(VB_POT_DRAW_BE_OVERRIDDEN, {
        Actor* actor = va_arg(args, Actor*);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() ||
            !CVarGetInteger("gRando.CSMC", 0)) {
            return;
        }
        if (Rando::ActorBehavior::GetObjectRandoCheckId(actor) != RC_UNKNOWN) {
            return; // native CSMC colors it
        }
        Xflag x = MakeXflag(actor);
        if (x.id < 0 || x.id == 0xff) {
            return;
        }
        PotAlias(x);
        const std::string* checkId = LookupCheck(x, 0);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) {
            return;
        }
        ObjectExtension::GetInstance().Set<OotmmPotCsmcId>(actor, OotmmPotCsmcId{ *checkId });
        actor->draw = OotmmPotFallbackDraw;
        *should = false;
    });

    // Stamp OoTMM checkIds onto the grass elements a unit just registered (see comment above
    // TagGrassGroupsFromUnit). The manager respawn resets the seen-group counter.
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorInit>(
        ACTOR_OBJ_GRASS, [](Actor*) { sSeenGrassGroups = 0; });
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorKill>(
        ACTOR_OBJ_GRASS_UNIT, [](Actor* actor) { TagGrassGroupsFromUnit(actor); });
    REGISTER_VB_SHOULD(VB_POT_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (Handle(actor, K_POT)) *should = false;
    });
    // Flying pots (En_Tubo_Trap): og treats them as first-class xflag pots — its drop hook
    // REPLACES the whole vanilla drop for a live shuffled pot (even a drop-less one). The VB
    // fires from EnTuboTrap_DropCollectible; a collected/unshuffled pot falls through to vanilla.
    REGISTER_VB_SHOULD(VB_FLYING_POT_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (Handle(actor, K_POT)) *should = false;
    });
    // Flying-pot CSMC: no native pot map covers this actor and it has no draw-override VB, so
    // resolve the xflag at init (2S2H list indexes are valid there) and swap the draw directly.
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorInit>(
        ACTOR_EN_TUBO_TRAP, [](Actor* actor) {
            if (gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() || !CVarGetInteger("gRando.CSMC", 0)) {
                return;
            }
            Xflag x = MakeXflag(actor);
            if (x.id < 0 || x.id == 0xff) {
                return;
            }
            PotAlias(x);
            const std::string* checkId = LookupCheck(x, 0);
            if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) {
                return;
            }
            ObjectExtension::GetInstance().Set<OotmmPotCsmcId>(actor, OotmmPotCsmcId{ *checkId });
            actor->draw = OotmmTuboTrapCsmcDraw;
        });

    // CSMC for FALLBACK-owned small crates (Obj_Kibako): VB fires at crate SETUP; no og MM alias for Obj_Kibako.
    REGISTER_VB_SHOULD(VB_CRATE_DRAW_BE_OVERRIDDEN, {
        Actor* actor = va_arg(args, Actor*);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() ||
            !CVarGetInteger("gRando.CSMC", 0)) {
            return;
        }
        if (Rando::ActorBehavior::GetObjectRandoCheckId(actor) != RC_UNKNOWN) {
            return; // native CSMC colors it
        }
        Xflag x = MakeXflag(actor);
        if (x.id < 0 || x.id == 0xff) {
            return;
        }
        const std::string* checkId = LookupCheck(x, 0);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) {
            return;
        }
        ObjectExtension::GetInstance().Set<OotmmPotCsmcId>(actor, OotmmPotCsmcId{ *checkId });
        actor->draw = OotmmSmallCrateCsmcDraw;
        *should = false;
    });

    // Obj_Kibako2 has no draw-override VB (draw set at init via ActorProfile): resolve the xflag at init and swap the draw directly.
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorInit>(
        ACTOR_OBJ_KIBAKO2, [](Actor* actor) {
            if (gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() || !CVarGetInteger("gRando.CSMC", 0)) {
                return;
            }
            if (Rando::ActorBehavior::GetObjectRandoCheckId(actor) != RC_UNKNOWN) {
                return; // native owns it
            }
            Xflag x = MakeXflag(actor);
            if (x.id < 0 || x.id == 0xff) {
                return;
            }
            CrateAlias(x); // Goron Village spring -> winter (og ObjKibako2_Alias)
            const std::string* checkId = LookupCheck(x, 0);
            if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) {
                return;
            }
            ObjectExtension::GetInstance().Set<OotmmPotCsmcId>(actor, OotmmPotCsmcId{ *checkId });
            actor->draw = OotmmLargeCrateCsmcDraw;
        });

    REGISTER_VB_SHOULD(VB_BARREL_OR_CRATE_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (Handle(actor, K_CRATE)) *should = false;
    });
    // Snowballs and roll-breakable trees: flat xflag (slice 0); Handle() applies the per-actor og alias and defers to the native claim.
    REGISTER_VB_SHOULD(VB_SNOWBALL_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (Handle(actor, K_SNOWBALL)) *should = false;
    });
    REGISTER_VB_SHOULD(VB_TREE_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (Handle(actor, K_TREE)) *should = false;
    });

    // Rocks (En_Ishi small rocks / silver boulders): single-slice xflag + EnIshi_Alias port.
    REGISTER_VB_SHOULD(VB_ROCK_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (Handle(actor, K_ROCK)) *should = false;
    });
    // Icicles (Bg_Icicle stalagmites): single-slice xflag, no alias.
    REGISTER_VB_SHOULD(VB_ICICLE_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (Handle(actor, K_CRATE)) *should = false;
    });
    // Beehives (Obj_Comb): single-slice xflag; the Great Bay Coast cow-grotto room remap is
    // already applied by MakeXflag (mirror of OoTMM's ObjComb_InitXflag MM branch).
    REGISTER_VB_SHOULD(VB_COMB_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (Handle(actor, K_CRATE)) *should = false;
    });
    // Soft soil (Obj_Swprize): sliceId = drop index (0..2 for the triple-drop type).
    REGISTER_VB_SHOULD(VB_SWPRIZE_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        const s32 i = va_arg(args, s32);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        if (Rando::ActorBehavior::GetObjectRandoCheckId(actor) != RC_UNKNOWN) return;
        Xflag x = MakeXflag(actor);
        SoilAlias(x);
        const std::string* checkId = LookupCheck(x, i);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) return;
        SpawnOotmmCollectible(actor->world.pos.x, actor->world.pos.y, actor->world.pos.z, *checkId,
                              CustomItem::TOSS_ON_SPAWN);
        *should = false;
    });

    // Keaton grass (En_Kusa2): one clump yields up to 9 sequential drops; OoTMM keys them as
    // sliceId = drop ordinal on the MANAGER's xflag (og comboXflagInit runs on the setup-list
    // manager at init — the cut child is dynamically spawned, so it has no actor-list index and
    // its room is clobbered to -1 while carried). EnKusa2_Alias pins Clock Town North to id 16.
    REGISTER_VB_SHOULD(VB_KUSA2_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        const s32 slice = va_arg(args, s32);
        Actor* manager = va_arg(args, Actor*);
        if (!*should || actor == nullptr || manager == nullptr || gPlayState == nullptr ||
            !ootmm::twos2h::HasPcSeed())
            return;
        // og sDisturbed: after the first cut the whole clump stops the color rotation and
        // shows the NEXT drop ordinal's check color instead (see the draw handler below).
        sKusa2Disturbed = true;
        sKusa2DisturbedScene = gPlayState->sceneId;
        Xflag x = MakeXflag(manager);
        if (x.sceneId == 0x6e) { // NORTH_CLOCK_TOWN — port of EnKusa2_Alias
            x.setupId = 0;
            x.id = 16;
        }
        const std::string* checkId = LookupCheck(x, slice);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) return;
        SpawnOotmmCollectible(actor->world.pos.x, actor->world.pos.y, actor->world.pos.z, *checkId,
                              CustomItem::TOSS_ON_SPAWN);
        *should = false;
    });

    // Obj_Mure2-spawned grass rings / scattered packs (En_Kusa) and rock rings (En_Ishi): og
    // keys each child on the SPAWNER's xflag with sliceId = child ordinal (g.xflagOverride at
    // spawn). The children are dynamic (no setup index), so tag them here — the shared Handle()
    // and the bush draw override consult the tag. Runs on the same VB the native identity map
    // uses; the native path claims first (child rando check id set), so exactly one owner.
    // NOTE: *should gates the vanilla child-room assignment — leave it untouched.
    REGISTER_VB_SHOULD(VB_OBJ_MURE2_SET_CHILD_ROOM, {
        Actor* spawner = va_arg(args, Actor*);
        const s32 i = va_arg(args, s32);
        if (spawner == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        ObjMure2* m = (ObjMure2*)spawner;
        if (i < 0 || i >= (s32)(sizeof(m->actors) / sizeof(m->actors[0]))) return;
        Actor* child = m->actors[i];
        if (child == nullptr || Rando::ActorBehavior::GetObjectRandoCheckId(child) != RC_UNKNOWN) return;
        const Xflag x = MakeXflag(spawner);
        if (x.id < 0 || x.id == 0xff) return;
        const std::string* checkId = LookupCheck(x, i);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId)) return;
        ObjectExtension::GetInstance().Set<OotmmMure2ChildId>(child, OotmmMure2ChildId{ *checkId });
    });

    // Flowerpots (Obj_Flowerpot — the Snowhead-region grass-in-pot props): og keys TWO slices
    // on the pot's xflag — slice 0 releases when the pot breaks (vanilla drops nothing there),
    // slice 1 replaces the grass tuft's drop-table roll. og ObjFlowerpot_Alias keys the spring
    // Mountain Village layout to the winter layout's ids (the seed only knows one).
    REGISTER_VB_SHOULD(VB_FLOWERPOT_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        const s32 slice = va_arg(args, s32);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        Xflag x = MakeXflag(actor);
        if (x.sceneId == SCENE_10YUKIYAMANOMURA2) { // spring -> winter (og ObjFlowerpot_Alias)
            x.sceneId = SCENE_10YUKIYAMANOMURA;
            x.id -= 6;
        }
        const std::string* checkId = LookupCheck(x, slice);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) return;
        SpawnOotmmCollectible(actor->world.pos.x, actor->world.pos.y, actor->world.pos.z, *checkId,
                              CustomItem::TOSS_ON_SPAWN);
        *should = false;
    });

    // Snow boulders + small snow rocks: og tints the vanilla snowball model by check category.
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::ShouldActorDraw>(ACTOR_OBJ_SNOWBALL,
                                                                                     OotmmSnowballPreDraw);
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::ShouldActorDraw>(ACTOR_OBJ_SNOWBALL2,
                                                                                     OotmmSnowballPreDraw);

    // og blastMaskCooldown (mm/patches/blast_mask.S): apply og's exact frame counts; "default" keeps vanilla 310.
    REGISTER_VB_SHOULD(VB_SET_BLAST_MASK_COOLDOWN_TIMER, {
        if (!*should || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) {
            return;
        }
        const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
        if (seed == nullptr) {
            return;
        }
        const std::string cd = seed->GetStringSetting("blastMaskCooldown", "default");
        int frames;
        if (cd == "instant") {
            frames = 1;    // og 0x001
        } else if (cd == "veryshort") {
            frames = 32;   // og 0x020
        } else if (cd == "short") {
            frames = 128;  // og 0x080
        } else if (cd == "long") {
            frames = 512;  // og 0x200
        } else if (cd == "verylong") {
            frames = 1024; // og 0x400
        } else {
            return; // "default" -> vanilla 310 (og 0x136)
        }
        Player* player = GET_PLAYER(gPlayState);
        player->blastMaskTimer = (u16)frames;
        *should = false;
    });

    // og's keaton statics live in the overlay and reset when it reloads — mirror that per scene
    // load so a fresh clump starts in the rotating (undisturbed) state again.
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSceneInit>([](s16 /*sceneId*/, s8 /*spawnNum*/) {
        sKusa2Disturbed = false;
        sKusa2DisturbedScene = -1;
    });

    // Keaton grass CSMC (og EnKusa2_DrawImpl parity). Fires inside the bush draw functions, so
    // drawing inline is safe here. Undisturbed clumps rotate the nine slice colors across the
    // nine bushes; once cut, every bush shows the next drop ordinal's color. Vanilla bush for
    // unshuffled/collected/revealed-junk slices (og never highlights junk).
    REGISTER_VB_SHOULD(VB_KUSA2_BUSH_DRAW, {
        Actor* actor = va_arg(args, Actor*);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() ||
            !CVarGetInteger("gRando.CSMC", 0)) {
            return;
        }
        EnKusa2* bush = (EnKusa2*)actor;
        Actor* manager = (Actor*)bush->unk_1C0;
        if (manager == nullptr) {
            return; // orphaned child (manager despawned): vanilla
        }
        Xflag x = MakeXflag(manager);
        if (x.sceneId == 0x6e) { // NORTH_CLOCK_TOWN — port of EnKusa2_Alias
            x.setupId = 0;
            x.id = 16;
        }
        int slice;
        if (sKusa2Disturbed && sKusa2DisturbedScene == gPlayState->sceneId) {
            slice = ((EnKusa2*)manager)->unk_1BC;
            if (slice > 8) {
                slice = 8;
            }
        } else {
            if (sKusa2DrawFrame != gPlayState->state.frames) {
                sKusa2DrawFrame = gPlayState->state.frames;
                sKusa2DrawIndex = 0;
            }
            slice = (sKusa2DrawIndex++ + (int)(gPlayState->state.frames / 5) % 9) % 9;
        }
        const std::string* checkId = LookupCheck(x, slice);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId) ||
            ootmm::twos2h::Ootmm2s2hCheckIdIsVanillaJunk(*checkId)) {
            return;
        }
        Rando::ActorBehavior::EnKusaBushRandoDrawForType(actor, gPlayState, OotmmGrassTypeForCheckId(*checkId));
        *should = false;
    });

    // Wonder spots (En_Hit_Tag): each struck tag drops 3 rupees; OoTMM keys them as sliceId
    // 0..2 on the tag's xflag. Collected slices fall through to the vanilla rupee (OoTMM parity).
    REGISTER_VB_SHOULD(VB_HIT_TAG_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        const s32 i = va_arg(args, s32);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        const Xflag x = MakeXflag(actor);
        const std::string* checkId = LookupCheck(x, i);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) return;
        // Hidden (wonder) checks give DIRECTLY on the strike — no ground collectible to chase
        // (the delivery pipeline applies the usual prompt / silent-junk rules). Outgoing items
        // (other player / OoT-bound) get their "sent to" announcement here.
        ootmm::twos2h::Ootmm2s2hAnnounceForeignPickup(checkId->c_str());
        ootmm::twos2h::NotifyCheckCollected(*checkId);
        *should = false;
    });

    // Hidden-check marker (og Draw_GlitterGi parity, mirroring the OoT-side wonder marker):
    // wonder tags are invisible until struck, so an uncollected shuffled tag sparkles. The
    // color follows the og CAMC glitter palette — gold/major until CSMC reveals (Stone of
    // Agony obtained on agony seeds), the placed item's real category after.
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorUpdate>(
        ACTOR_EN_HIT_TAG, [](Actor* actor) {
            if (actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() ||
                actor->xzDistToPlayer > 1000.0f) {
                return;
            }
            const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
            const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
            if (seed == nullptr) {
                return;
            }
            const Xflag x = MakeXflag(actor);
            const std::string* pendingCheck = nullptr;
            for (int i = 0; i < 3 && pendingCheck == nullptr; ++i) {
                const std::string* checkId = LookupCheck(x, i);
                if (checkId != nullptr && !ootmm::twos2h::CheckHasNativeRc(*checkId) && !IsCheckCompleted(*checkId)) {
                    pendingCheck = checkId;
                }
            }
            if (pendingCheck == nullptr) {
                return;
            }
            ootmm::CamcCategory cat = ootmm::CamcCategory::Major; // "could be anything" gold
            if (ootmm::CamcEnabled(*seed, rt->HasObtainedAgony())) {
                if (const ootmm::ItemPlacement* p = seed->FindPlacement(ootmm::Game::Mm, *pendingCheck)) {
                    cat = ootmm::CamcCategoryForItem(ootmm::twos2h::OotmmVisualItemId(*p, *seed), p->item.game, *seed);
                }
            }
            const ootmm::CamcColor c = ootmm::CamcTypeColor(cat);
            Color_RGBA8 prim = { c.r, c.g, c.b, 255 };
            Color_RGBA8 env = { 255, 255, 255, 255 };
            Vec3f vel = { 0.0f, -0.05f, 0.0f };
            Vec3f accel = { 0.0f, -0.025f, 0.0f };
            Vec3f pos = { Rand_CenteredFloat(1.0f) + actor->world.pos.x,
                          (Rand_ZeroOne() * 25.0f) + actor->world.pos.y + 10.0f,
                          Rand_CenteredFloat(1.0f) + actor->world.pos.z };
            EffectSsKirakira_SpawnFocused(gPlayState, &pos, &vel, &accel, &prim, &env, 2000, 100);
        });

    // A wonder tag whose switch flag is set normally never respawns; keep it alive while any of
    // its three slices is a still-uncollected OoTMM check (mirror of OoTMM clearing the flag).
    REGISTER_VB_SHOULD(VB_HIT_TAG_KILL_ON_SWITCH_FLAG, {
        Actor* actor = va_arg(args, Actor*);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        const Xflag x = MakeXflag(actor);
        for (int i = 0; i < 3; ++i) {
            const std::string* checkId = LookupCheck(x, i);
            if (checkId != nullptr && !ootmm::twos2h::CheckHasNativeRc(*checkId) && !IsCheckCompleted(*checkId)) {
                *should = false;
                return;
            }
        }
    });

    // Invisible rupees (En_Invisible_Ruppe): og treats them like En_Hit_Tag wonder items; gate both the drop and the self-kill.
    REGISTER_VB_SHOULD(VB_INVISIBLE_RUPPE_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        const Xflag x = MakeXflag(actor);
        const std::string* checkId = LookupCheck(x, 0);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) return;
        // Wonder checks give DIRECTLY on walk-in, no ground collectible (same as the En_Hit_Tag path).
        ootmm::twos2h::Ootmm2s2hAnnounceForeignPickup(checkId->c_str());
        ootmm::twos2h::NotifyCheckCollected(*checkId);
        *should = false;
    });
    // Keep a shuffled, uncollected invisible rupee alive (mirror of VB_HIT_TAG_KILL_ON_SWITCH_FLAG).
    REGISTER_VB_SHOULD(VB_INVISIBLE_RUPPE_KILL_ON_SWITCH_FLAG, {
        Actor* actor = va_arg(args, Actor*);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        const Xflag x = MakeXflag(actor);
        const std::string* checkId = LookupCheck(x, 0);
        if (checkId != nullptr && !ootmm::twos2h::CheckHasNativeRc(*checkId) && !IsCheckCompleted(*checkId)) {
            *should = false;
        }
    });
    // og Draw_GlitterGi parity: an uncollected shuffled invisible rupee sparkles in its CAMC color.
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorUpdate>(
        ACTOR_EN_INVISIBLE_RUPPE, [](Actor* actor) {
            if (actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() ||
                actor->xzDistToPlayer > 1000.0f) {
                return;
            }
            const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
            const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
            if (seed == nullptr) {
                return;
            }
            const Xflag x = MakeXflag(actor);
            const std::string* checkId = LookupCheck(x, 0);
            if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) {
                return;
            }
            ootmm::CamcCategory cat = ootmm::CamcCategory::Major; // "could be anything" gold
            if (ootmm::CamcEnabled(*seed, rt->HasObtainedAgony())) {
                if (const ootmm::ItemPlacement* p = seed->FindPlacement(ootmm::Game::Mm, *checkId)) {
                    cat = ootmm::CamcCategoryForItem(ootmm::twos2h::OotmmVisualItemId(*p, *seed), p->item.game, *seed);
                }
            }
            const ootmm::CamcColor c = ootmm::CamcTypeColor(cat);
            Color_RGBA8 prim = { c.r, c.g, c.b, 255 };
            Color_RGBA8 env = { 255, 255, 255, 255 };
            Vec3f vel = { 0.0f, -0.05f, 0.0f };
            Vec3f accel = { 0.0f, -0.025f, 0.0f };
            Vec3f pos = { Rand_CenteredFloat(1.0f) + actor->world.pos.x,
                          (Rand_ZeroOne() * 25.0f) + actor->world.pos.y + 10.0f,
                          Rand_CenteredFloat(1.0f) + actor->world.pos.z };
            EffectSsKirakira_SpawnFocused(gPlayState, &pos, &vel, &accel, &prim, &env, 2000, 100);
        });

    // Fountain fairies: a FAIRY_TYPE_4 En_Elf spawns 8 member fairies; OoTMM keys them as
    // sliceId 0..7 on the SPAWNER's xflag and awards on touch. We replace each uncollected
    // shuffled member with a walk-over collectible arranged in a ring around the fountain;
    // collected slices spawn the vanilla healing fairy.
    REGISTER_VB_SHOULD(VB_ELF_GROUP_FAIRY_SPAWN, {
        Actor* spawner = va_arg(args, Actor*);
        const s32 i = va_arg(args, s32);
        if (!*should || spawner == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        const Xflag x = MakeXflag(spawner);
        const std::string* checkId = LookupCheck(x, i);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) return;
        const s16 angle = static_cast<s16>(i * 0x2000);
        SpawnOotmmCollectible(spawner->world.pos.x + Math_SinS(angle) * 30.0f, spawner->world.pos.y - 20.0f,
                              spawner->world.pos.z + Math_CosS(angle) * 30.0f, *checkId, 0);
        *should = false;
    });

    // Butterflies (En_Butte): og OoTMM makes every shuffled butterfly transformable (the vanilla
    // deku-stick trigger) and replaces the spawned fairy with the check carrier. Identity resolves
    // once on the first update tick (the Obj_Mure parent pointer is set by then).
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorUpdate>(ACTOR_EN_BUTTE, [](Actor* actor) {
        if (gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        auto& ext = ObjectExtension::GetInstance();
        if (!ext.Has<OotmmButterflyId>(actor)) {
            const std::string* checkId = ResolveButterflyCheck(actor);
            ext.Set<OotmmButterflyId>(actor, OotmmButterflyId{ checkId != nullptr ? *checkId : std::string() });
        }
        const OotmmButterflyId* id = ext.Get<OotmmButterflyId>(actor);
        if (id == nullptr || id->checkId.empty()) return;
        if (ootmm::twos2h::CheckHasNativeRc(id->checkId) || IsCheckCompleted(id->checkId)) return;
        // og EnButte_CanTransform + sQuickTransform parity: shuffled butterflies are always
        // transformable and skip the 80-frame sword-swing cooldown.
        actor->params |= 1;
        actor->cullingVolumeScale = 200.0f;
        ((EnButte*)actor)->unk_252 = 0;
    });
    // A shuffled butterfly's transform spawns the check carrier instead of the vanilla fairy;
    // a collected one falls through to the vanilla healing fairy (og ShouldSpawnFairy parity).
    REGISTER_VB_SHOULD(VB_BUTTERFLY_TRANSFORM_SPAWN_FAIRY, {
        Actor* actor = va_arg(args, Actor*);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        const OotmmButterflyId* id = ObjectExtension::GetInstance().Get<OotmmButterflyId>(actor);
        if (id == nullptr || id->checkId.empty()) return;
        if (ootmm::twos2h::CheckHasNativeRc(id->checkId) || IsCheckCompleted(id->checkId)) return;
        DeliverOrSpawn(actor->focus.pos.x, actor->focus.pos.y, actor->focus.pos.z, id->checkId, 0);
        *should = false;
    });

    // Red boulders (Obj_Hamishi): vanilla MM drops nothing on break; og's shared Obj_Hamishi calls
    // EnItem00_DropCustom there. The break path is the Actor_Kill after the second hit — the
    // Init-time kill for an already-broken boulder leaves the hit counter at 0. No MM aliases in og.
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorKill>(
        ACTOR_OBJ_HAMISHI, [](Actor* actor) {
            if (gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
            if (((ObjHamishi*)actor)->unk_19E < 2) return;
            Xflag x = MakeXflag(actor);
            const std::string* checkId = LookupCheck(x, 0);
            if (checkId == nullptr) {
                SPDLOG_INFO("[OoTMM] MM collectible MISS kind=redboulder scene=0x{:02x} setup={} room=0x{:02x} "
                            "actorIdx={}",
                            x.sceneId, x.setupId, x.roomId, x.id);
                return;
            }
            if (ootmm::twos2h::CheckHasNativeRc(*checkId) || IsCheckCompleted(*checkId)) return;
            DeliverOrSpawn(actor->world.pos.x, actor->world.pos.y, actor->world.pos.z, *checkId,
                           CustomItem::TOSS_ON_SPAWN);
        });

    // Rupee clusters (Obj_Mure3, circle layout): OoTMM keys the 7 rupees as sliceId 0..6 on the
    // spawner's xflag. Replicate the vanilla circle layout for the replacement collectibles.
    REGISTER_VB_SHOULD(VB_OBJ_MURE3_DROP_COLLECTIBLE, {
        Actor* actor = va_arg(args, Actor*);
        const s32 i = va_arg(args, s32);
        if (!*should || actor == nullptr || gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
        const Xflag x = MakeXflag(actor);
        const std::string* checkId = LookupCheck(x, i);
        if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId)) return;
        if (IsCheckCompleted(*checkId)) {
            *should = false; // collected cluster slots stay empty
            return;
        }
        f32 px = actor->world.pos.x;
        f32 pz = actor->world.pos.z;
        if (i < 6) {
            const s16 yRot = static_cast<s16>(actor->world.rot.y + i * 0x2AAA);
            px += Math_SinS(yRot) * 40.0f;
            pz += Math_CosS(yRot) * 40.0f;
        }
        SpawnOotmmCollectible(px, actor->world.pos.y, pz, *checkId, 0);
        *should = false;
    });

    // JP-layout Deku Palace (jpLayouts world flag): the JP version of the palace has two extra
    // grottos, torches, and two extra rupees that OoTMM re-creates at runtime on the US layout
    // (mm/play/jp_layout.c ComboPlay_JpLayoutDekuPalace — verbatim positions/params). The two
    // rupees are OoTMM checks keyed (scene 0x2b, room 0x02, ids 0x0a/0x0b, slice 0); spawn them
    // as tagged collectibles (or the vanilla rupee when unshuffled/collected-elsewhere-seed).
    // Must spawn from AfterRoomSceneCommands, NOT OnRoomInit (objects not loaded yet -> Actor_Spawn NULL); mirrors Restorations/JPGrottos.cpp.
    GameInteractor::Instance->RegisterGameHook<GameInteractor::AfterRoomSceneCommands>([](s8 sceneId, s8 roomNum) {
        if (gPlayState == nullptr || !ootmm::twos2h::HasPcSeed() || sceneId != SCENE_22DEKUCITY) return;
        const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
        if (seed == nullptr || !seed->WorldFlagContains("jpLayouts", "DekuPalace")) return;

        const auto spawnTorch = [](f32 x, f32 y, f32 z) {
            s16 params = 0x207f;
            if (gSaveContext.save.isNight) params |= 0x800;
            Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_OBJ_SYOKUDAI, x, y, z, 0, 0, 0, params);
        };
        const auto spawnJpRupee = [](f32 x, f32 y, f32 z, int id, s16 vanillaParams) {
            Xflag xf;
            xf.sceneId = SCENE_22DEKUCITY;
            xf.setupId = 0;
            xf.roomId = 0x02;
            xf.id = id;
            const std::string* checkId = LookupCheck(xf, 0);
            if (checkId != nullptr && !ootmm::twos2h::CheckHasNativeRc(*checkId)) {
                if (!IsCheckCompleted(*checkId)) {
                    SpawnOotmmCollectible(x, y, z, *checkId, 0);
                }
                return;
            }
            Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_EN_ITEM00, x, y, z, 0, 0, 0, vanillaParams);
        };

        // US exit list lacks the JP grotto entrances at idx 4/5/7/8: redirect setupExitList to a JP-aware copy (vanilla entries preserved).
        static u16 sJpExitList[16];
        if (gPlayState->setupExitList != sJpExitList) {
            u16* src = gPlayState->setupExitList;
            for (int i = 0; i < 16; ++i) {
                sJpExitList[i] = src[i]; // fresh original (scene load / alt-setup change)
            }
            gPlayState->setupExitList = sJpExitList;
        }
        // idx = Door_Ana exit index (params & 0x1F); mapping from hole positions + deku_palace_jp.yml world graph.
        sJpExitList[4] = 0x1480; // MM_GROTTO_JP_CLIMB_RIGHT (hole 0x304)
        sJpExitList[5] = 0x1460; // MM_GROTTO_JP_LINE_END    (hole 0x305, high ledge)
        sJpExitList[7] = 0x14F0; // MM_GROTTO_JP_CLIMB_LEFT  (hole 0x307)
        sJpExitList[8] = 0x14E0; // MM_GROTTO_JP_LINE_START  (hole 0x308, ground)

        if (roomNum == 0x01) {
            // Top grotto + right climb grotto (generic grottos, content in params) + torch.
            Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_DOOR_ANA, 354.0f, 160.0f, 712.0f, 0, 0, 0, 0x305);
            Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_DOOR_ANA, 423.0f, 0.0f, 1340.0f, 0, 0, 0, 0x304);
            spawnTorch(421.0f, 0.0f, 1296.0f);
            spawnJpRupee(406.0f, 80.0f, 876.0f, 0x0a, 0x1101);
            spawnJpRupee(439.0f, 80.0f, 825.0f, 0x0b, 0x1201);
        } else if (roomNum == 0x02) {
            spawnTorch(-1040.0f, 0.0f, 656.0f);
            spawnTorch(-420.0f, 0.0f, 1295.0f);
            // Left-side grottos: the other ends of the two passages (og deku_palace.S room-0x02 spawns).
            Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_DOOR_ANA, -420.0f, 0.0f, 1340.0f, 0, 0, 0, 0x307);
            Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_DOOR_ANA, -1040.0f, 0.0f, 701.0f, 0, 0, 0, 0x308);
        }
    });

    // Freestanding scene-placed rupees / recovery hearts (En_Item00 actors): replace an
    // uncollected shuffled one with the tagged collectible; a completed one despawns.
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnActorInit>(
        ACTOR_EN_ITEM00, [](Actor* actor) {
            if (gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) return;
            const s16 idx = GetActorListIndex(actor);
            if (idx < 0 || idx == 0xff) return; // dynamically dropped (incl. our own collectibles)
            const int t = actor->params & 0xFF;
            const bool isRupee = (t == ITEM00_RUPEE_GREEN || t == ITEM00_RUPEE_BLUE || t == ITEM00_RUPEE_RED);
            if (!isRupee && t != ITEM00_RECOVERY_HEART) return;
            if (Rando::ActorBehavior::GetObjectRandoCheckId(actor) != RC_UNKNOWN) return; // native owns
            Xflag x = MakeXflag(actor);
            if (isRupee) RupeeAlias(x);
            const std::string* checkId = LookupCheck(x, 0);
            if (checkId == nullptr || ootmm::twos2h::CheckHasNativeRc(*checkId)) return;
            if (!IsCheckCompleted(*checkId)) {
                SpawnOotmmCollectible(actor->world.pos.x, actor->world.pos.y, actor->world.pos.z, *checkId, 0);
            }
            Actor_Kill(actor);
        });
}

static RegisterShipInitFunc initFuncOotmm2s2hCollectibles(RegisterOotmm2s2hCollectibles);
