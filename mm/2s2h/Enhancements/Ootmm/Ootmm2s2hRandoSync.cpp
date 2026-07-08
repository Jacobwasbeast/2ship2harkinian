// Bridges the loaded OoTMM PC seed into 2S2H's native randomizer engine.
//
// 2S2H only treats a location as a randomizer check when RANDO_SAVE_CHECKS[id].shuffled
// is set. Its native flag/actor detection (OnFlagSet, the actor behaviors) marks a check
// `eligible` only `if (randoSaveCheck.shuffled)`, and CheckQueue then queues the give.
// With an OoTMM seed, RANDO_SAVE_CHECKS is otherwise empty, so MM checks fall back to
// vanilla and the OoTMM check is never detected. We therefore mark every MM-side OoTMM
// check as shuffled with a placeholder item, which makes 2S2H's existing detection fire
// normally. The ACTUAL item is then delivered by ootmm_core's grant adapter (which handles
// OoT, MM and shared items) via NotifyRandomizerCheckCollected -- the native Rando::GiveItem
// is suppressed for OoTMM checks in CheckQueue.cpp. This reuses 2S2H's engine rather than
// reimplementing placement logic, exactly mirroring the SoH (OoT) side.

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hCheckMap.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hForeignModels.h"
#include "2s2h/Rando/Rando.h"
#include "2s2h/Rando/StaticData/StaticData.h"
#include "2s2h/Rando/ActorBehavior/ActorBehavior.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"

#include "ootmm/Camc.hpp"
#include "ootmm/Runtime.hpp"
#include "ootmm/SpecialCond.hpp"

#include <spdlog/spdlog.h>
#include <libultraship/bridge/consolevariablebridge.h>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>

// Decomp C surface for the world-settings translation: SET_WEEKEVENTREG / WEEKEVENTREG_*
// (z64save.h), Sram_ActivateOwl + OWL_WARP_* (z64scene.h), gSaveContext. Mirrors the
// extern "C" block in Rando/MiscBehavior/OnFileCreate.cpp.
extern "C" {
#include "functions.h"
#include "variables.h"
}

namespace ootmm::twos2h {
namespace {

// Physical-identity categories. OoTMM, SoH and 2S2H all derive from the same N64
// ROM, so a check's (vanilla scene id, category, vanilla flag) is a stable key
// that matches across projects even when the descriptive names differ.
enum PhysCat {
    CAT_NONE = -1,
    CAT_CHEST = 0,
    CAT_COLLECTIBLE = 1,
};

// 2S2H FlagType -> physical category. Skulltulas/stray-fairies are stored under the
// scene chest-flag array in MM, so they fold into CAT_CHEST.
int FlagTypeCategory(FlagType flagType) {
    switch (flagType) {
        case FLAG_PERM_SCENE_CHEST:
        case FLAG_CYCL_SCENE_CHEST:
            return CAT_CHEST;
        case FLAG_PERM_SCENE_COLLECTIBLE:
        case FLAG_CYCL_SCENE_COLLECTIBLE:
            return CAT_COLLECTIBLE;
        default:
            return CAT_NONE;
    }
}

// OoTMM check type -> physical category.
int OotmmTypeCategory(const std::string& type) {
    if (type == "chest") {
        return CAT_CHEST;
    }
    if (type == "collectible" || type == "heart") {
        return CAT_COLLECTIBLE;
    }
    if (type == "sf" || type == "gs" || type == "skull") {
        return CAT_CHEST; // MM stores stray fairies / skulls in the chest-flag array.
    }
    return CAT_NONE;
}

// (sceneId, category, flag) -> RandoCheckId, built once from 2S2H's own check table.
const std::map<std::tuple<int, int, int>, RandoCheckId>& PhysicalCheckMap() {
    static const std::map<std::tuple<int, int, int>, RandoCheckId> map = [] {
        std::map<std::tuple<int, int, int>, RandoCheckId> m;
        for (const auto& [rc, sc] : Rando::StaticData::Checks) {
            const int cat = FlagTypeCategory(sc.flagType);
            if (cat == CAT_NONE) {
                continue;
            }
            m.emplace(std::make_tuple(static_cast<int>(sc.sceneId), cat, static_cast<int>(sc.flag)), rc);
        }
        return m;
    }();
    return map;
}

// Resolve an OoTMM check to a 2S2H RandoCheckId: first by exact name (the OoTMM
// export emits matching RC_* aliases), then by physical identity (vanilla scene +
// category + flag), which covers the large set of checks the two projects name
// differently. Returns RC_UNKNOWN if neither resolves.
// source: 0 = by name, 1 = by physical (scene/flag), 2 = by curated map.
RandoCheckId ResolveCheck(const ootmm::ItemPlacement& placement, int& source) {
    source = 0;
    for (const std::string& alias : placement.check.aliases) {
        const RandoCheckId rc = Rando::StaticData::GetCheckIdFromName(alias.c_str());
        if (rc != RC_UNKNOWN) {
            return rc;
        }
    }
    if (const RandoCheckId rc = Rando::StaticData::GetCheckIdFromName(placement.check.id.c_str());
        rc != RC_UNKNOWN) {
        return rc;
    }

    const auto& check = placement.check;
    if (check.sceneId.has_value() && check.flag.has_value()) {
        const int cat = OotmmTypeCategory(check.type);
        if (cat != CAT_NONE) {
            const auto& physMap = PhysicalCheckMap();
            const auto it = physMap.find(
                std::make_tuple(static_cast<int>(*check.sceneId), cat, static_cast<int>(*check.flag)));
            if (it != physMap.end()) {
                source = 1;
                return it->second;
            }
        }
    }

    // Curated correspondence map: NPCs, shops, cows that OoTMM and 2S2H name differently.
    const auto& curated = OotmmCuratedCheckMap();
    if (const auto cit = curated.find(placement.check.id); cit != curated.end()) {
        const RandoCheckId rc = Rando::StaticData::GetCheckIdFromName(cit->second.c_str());
        if (rc != RC_UNKNOWN) {
            source = 2;
            return rc;
        }
    }
    return RC_UNKNOWN;
}

// OoTMM MM item id -> 2S2H RandoItemId, so a shuffled MM check renders its REAL item
// model (Rando::DrawItem) instead of the native cycling "mystery junk" model that the
// RI_JUNK placeholder produces. ootmm_core still delivers the actual grant (native give
// is suppressed for PC seeds in CheckQueue.cpp), so this only corrects the rendered model
// and the pickup text. Enum-verified against 2s2h/Rando/Types.h.
const std::unordered_map<std::string, RandoItemId>& MmItemToRI() {
    static const std::unordered_map<std::string, RandoItemId> m = {
        { "MM_SWORD", RI_PROGRESSIVE_SWORD }, { "MM_GREAT_FAIRY_SWORD", RI_GREAT_FAIRY_SWORD },
        { "MM_SHIELD_HERO", RI_SHIELD_HERO }, { "MM_SHIELD_MIRROR", RI_SHIELD_MIRROR },
        { "MM_BOW", RI_PROGRESSIVE_BOW }, { "MM_BOMB_BAG", RI_PROGRESSIVE_BOMB_BAG },
        { "MM_WALLET", RI_PROGRESSIVE_WALLET }, { "MM_MAGIC_UPGRADE", RI_PROGRESSIVE_MAGIC },
        { "MM_SPIN_UPGRADE", RI_GREAT_SPIN_ATTACK }, { "MM_DEFENSE_UPGRADE", RI_DOUBLE_DEFENSE },
        { "MM_HOOKSHOT", RI_HOOKSHOT }, { "MM_LENS", RI_LENS }, { "MM_OCARINA", RI_OCARINA },
        { "MM_POWDER_KEG", RI_POWDER_KEG }, { "MM_PICTOGRAPH_BOX", RI_PICTOGRAPH_BOX },
        { "MM_BOMBER_NOTEBOOK", RI_BOMBERS_NOTEBOOK }, { "MM_MAGIC_BEAN", RI_MAGIC_BEAN },
        { "MM_ARROW_FIRE", RI_ARROW_FIRE }, { "MM_ARROW_ICE", RI_ARROW_ICE }, { "MM_ARROW_LIGHT", RI_ARROW_LIGHT },
        { "MM_BOTTLE_EMPTY", RI_BOTTLE_EMPTY }, { "MM_BOTTLE_MILK", RI_BOTTLE_MILK },
        { "MM_BOTTLE_POTION_RED", RI_BOTTLE_RED_POTION }, { "MM_BOTTLE_CHATEAU", RI_BOTTLE_CHATEAU_ROMANI },
        // og draws milk refills as the real milk bottle (gi.yml MM_MILK draw: MILK -> the
        // GID_MILK bottle-with-contents model); 2ship's RI_MILK_REFILL art is a white potion
        // jar that reads as a contents-less bottle.
        { "MM_BOTTLED_GOLD_DUST", RI_BOTTLE_GOLD_DUST }, { "MM_MILK", RI_BOTTLE_MILK },
        { "MM_CHATEAU", RI_CHATEAU_ROMANI_REFILL }, { "MM_POTION_RED", RI_RED_POTION_REFILL },
        { "MM_POTION_BLUE", RI_BLUE_POTION_REFILL }, { "MM_POTION_GREEN", RI_GREEN_POTION_REFILL },
        { "MM_FAIRY", RI_FAIRY_REFILL },
        { "MM_MASK_DEKU", RI_MASK_DEKU }, { "MM_MASK_GORON", RI_MASK_GORON }, { "MM_MASK_ZORA", RI_MASK_ZORA },
        { "MM_MASK_FIERCE_DEITY", RI_MASK_FIERCE_DEITY }, { "MM_MASK_POSTMAN", RI_MASK_POSTMAN },
        { "MM_MASK_ALL_NIGHT", RI_MASK_ALL_NIGHT }, { "MM_MASK_BLAST", RI_MASK_BLAST },
        { "MM_MASK_STONE", RI_MASK_STONE }, { "MM_MASK_GREAT_FAIRY", RI_MASK_GREAT_FAIRY },
        { "MM_MASK_KEATON", RI_MASK_KEATON }, { "MM_MASK_BREMEN", RI_MASK_BREMEN }, { "MM_MASK_BUNNY", RI_MASK_BUNNY },
        { "MM_MASK_DON_GERO", RI_MASK_DON_GERO }, { "MM_MASK_SCENTS", RI_MASK_SCENTS },
        { "MM_MASK_ROMANI", RI_MASK_ROMANI }, { "MM_MASK_TROUPE_LEADER", RI_MASK_CIRCUS_LEADER },
        { "MM_MASK_KAFEI", RI_MASK_KAFEIS_MASK }, { "MM_MASK_COUPLE", RI_MASK_COUPLE },
        { "MM_MASK_TRUTH", RI_MASK_TRUTH }, { "MM_MASK_KAMARO", RI_MASK_KAMARO }, { "MM_MASK_GIBDO", RI_MASK_GIBDO },
        { "MM_MASK_GARO", RI_MASK_GARO }, { "MM_MASK_CAPTAIN", RI_MASK_CAPTAIN }, { "MM_MASK_GIANT", RI_MASK_GIANT },
        { "MM_SONG_TIME", RI_SONG_TIME }, { "MM_SONG_HEALING", RI_SONG_HEALING }, { "MM_SONG_EPONA", RI_SONG_EPONA },
        { "MM_SONG_SOARING", RI_SONG_SOARING }, { "MM_SONG_STORMS", RI_SONG_STORMS },
        // og progressive.c:309: MM_SONG_GORON_HALF is progressive intro -> full lullaby; MM_SONG_GORON is the non-progressive full song.
        { "MM_SONG_AWAKENING", RI_SONG_SONATA }, { "MM_SONG_GORON_HALF", RI_PROGRESSIVE_LULLABY },
        { "MM_SONG_GORON", RI_SONG_LULLABY },
        { "MM_SONG_ZORA", RI_SONG_NOVA }, { "MM_SONG_EMPTINESS", RI_SONG_ELEGY }, { "MM_SONG_ORDER", RI_SONG_OATH },
        { "MM_MOON_TEAR", RI_MOONS_TEAR }, { "MM_DEED_LAND", RI_DEED_LAND }, { "MM_DEED_SWAMP", RI_DEED_SWAMP },
        { "MM_DEED_MOUNTAIN", RI_DEED_MOUNTAIN }, { "MM_DEED_OCEAN", RI_DEED_OCEAN }, { "MM_ROOM_KEY", RI_ROOM_KEY },
        { "MM_LETTER_TO_MAMA", RI_LETTER_TO_MAMA }, { "MM_LETTER_TO_KAFEI", RI_LETTER_TO_KAFEI },
        { "MM_PENDANT_OF_MEMORIES", RI_PENDANT_OF_MEMORIES },
        { "MM_REMAINS_ODOLWA", RI_REMAINS_ODOLWA }, { "MM_REMAINS_GOHT", RI_REMAINS_GOHT },
        { "MM_REMAINS_GYORG", RI_REMAINS_GYORG }, { "MM_REMAINS_TWINMOLD", RI_REMAINS_TWINMOLD },
        { "MM_MAP_WF", RI_WOODFALL_MAP }, { "MM_MAP_SH", RI_SNOWHEAD_MAP },
        { "MM_MAP_GB", RI_GREAT_BAY_MAP }, { "MM_MAP_ST", RI_STONE_TOWER_MAP },
        { "MM_COMPASS_WF", RI_WOODFALL_COMPASS }, { "MM_COMPASS_SH", RI_SNOWHEAD_COMPASS },
        { "MM_COMPASS_GB", RI_GREAT_BAY_COMPASS }, { "MM_COMPASS_ST", RI_STONE_TOWER_COMPASS },
        { "MM_BOSS_KEY_WF", RI_WOODFALL_BOSS_KEY }, { "MM_BOSS_KEY_SH", RI_SNOWHEAD_BOSS_KEY },
        { "MM_BOSS_KEY_GB", RI_GREAT_BAY_BOSS_KEY }, { "MM_BOSS_KEY_ST", RI_STONE_TOWER_BOSS_KEY },
        { "MM_SMALL_KEY_WF", RI_WOODFALL_SMALL_KEY }, { "MM_SMALL_KEY_SH", RI_SNOWHEAD_SMALL_KEY },
        { "MM_SMALL_KEY_GB", RI_GREAT_BAY_SMALL_KEY }, { "MM_SMALL_KEY_ST", RI_STONE_TOWER_SMALL_KEY },
        { "MM_STRAY_FAIRY_TOWN", RI_CLOCK_TOWN_STRAY_FAIRY }, { "MM_STRAY_FAIRY_WF", RI_WOODFALL_STRAY_FAIRY },
        { "MM_STRAY_FAIRY_SH", RI_SNOWHEAD_STRAY_FAIRY }, { "MM_STRAY_FAIRY_GB", RI_GREAT_BAY_STRAY_FAIRY },
        { "MM_STRAY_FAIRY_ST", RI_STONE_TOWER_STRAY_FAIRY },
        { "MM_GS_TOKEN_SWAMP", RI_GS_TOKEN_SWAMP }, { "MM_GS_TOKEN_OCEAN", RI_GS_TOKEN_OCEAN },
        { "MM_OWL_CLOCK_TOWN", RI_OWL_CLOCK_TOWN_SOUTH }, { "MM_OWL_MILK_ROAD", RI_OWL_MILK_ROAD },
        { "MM_OWL_SOUTHERN_SWAMP", RI_OWL_SOUTHERN_SWAMP }, { "MM_OWL_WOODFALL", RI_OWL_WOODFALL },
        { "MM_OWL_MOUNTAIN_VILLAGE", RI_OWL_MOUNTAIN_VILLAGE }, { "MM_OWL_SNOWHEAD", RI_OWL_SNOWHEAD },
        { "MM_OWL_GREAT_BAY", RI_OWL_GREAT_BAY_COAST }, { "MM_OWL_ZORA_CAPE", RI_OWL_ZORA_CAPE },
        { "MM_OWL_IKANA_CANYON", RI_OWL_IKANA_CANYON }, { "MM_OWL_STONE_TOWER", RI_OWL_STONE_TOWER },
        { "MM_WORLD_MAP_CLOCK_TOWN", RI_TINGLE_MAP_CLOCK_TOWN }, { "MM_WORLD_MAP_WOODFALL", RI_TINGLE_MAP_WOODFALL },
        { "MM_WORLD_MAP_SNOWHEAD", RI_TINGLE_MAP_SNOWHEAD }, { "MM_WORLD_MAP_ROMANI_RANCH", RI_TINGLE_MAP_ROMANI_RANCH },
        { "MM_WORLD_MAP_GREAT_BAY", RI_TINGLE_MAP_GREAT_BAY }, { "MM_WORLD_MAP_STONE_TOWER", RI_TINGLE_MAP_STONE_TOWER },
        { "MM_STICK", RI_DEKU_STICK }, { "MM_NUTS_10", RI_DEKU_NUTS_10 }, { "MM_BOMBS_10", RI_BOMBS_10 },
        { "MM_BOMBCHU", RI_BOMBCHU }, { "MM_BOMBCHU_5", RI_BOMBCHU_5 }, { "MM_BOMBCHU_10", RI_BOMBCHU_10 },
        { "MM_ARROWS_10", RI_ARROWS_10 }, { "MM_ARROWS_30", RI_ARROWS_30 },
        // Full consumable coverage so every ammo/consumable variant (incl. the OOT_/SHARED_
        // prefix-swapped ones) renders and delivers as the real thing — never a junk stand-in.
        { "MM_NUT", RI_DEKU_NUT }, { "MM_NUTS_5", RI_DEKU_NUTS_5 },
        { "MM_STICKS_5", RI_DEKU_STICKS_5 },
        { "MM_BOMB", RI_BOMBS_5 }, { "MM_BOMBS_5", RI_BOMBS_5 }, { "MM_BOMBS_30", RI_BOMBS_10 },
        { "MM_BOMBCHU_20", RI_BOMBCHU_10 },
        { "MM_ARROWS_5", RI_ARROWS_10 }, { "MM_ARROWS_40", RI_ARROWS_50 },
        { "MM_HEART_CONTAINER", RI_HEART_CONTAINER }, { "MM_HEART_PIECE", RI_HEART_PIECE },
        { "MM_RUPEE_BLUE", RI_RUPEE_BLUE }, { "MM_RUPEE_RED", RI_RUPEE_RED }, { "MM_RUPEE_PURPLE", RI_RUPEE_PURPLE },
        { "MM_RUPEE_SILVER", RI_RUPEE_SILVER }, { "MM_RUPEE_GOLD", RI_RUPEE_HUGE },
        { "MM_RUPEE_GREEN", RI_RUPEE_GREEN }, { "MM_RECOVERY_HEART", RI_RECOVERY_HEART },
        { "MM_MAGIC_JAR_LARGE", RI_MAGIC_JAR_BIG }, { "MM_MAGIC_JAR_SMALL", RI_MAGIC_JAR_SMALL },
        // Bottle-with-content items are MAJOR bottle acquisitions. 2S2H has no fairy / big-poe / blue-
        // potion bottle model, so deliver the bottle itself (the progression-relevant part); the content
        // is refillable in-game. Without this they fall through to the native-action path, which has no
        // symbol for them and delivers nothing.
        { "MM_BOTTLE_FAIRY", RI_BOTTLE_EMPTY }, { "MM_BOTTLE_BIG_POE", RI_BOTTLE_EMPTY },
        { "MM_BOTTLE_POTION_BLUE", RI_BOTTLE_EMPTY }, { "MM_BOTTLE_POE", RI_BOTTLE_EMPTY },
        { "MM_BOTTLE_POTION_GREEN", RI_BOTTLE_EMPTY }, { "MM_BOTTLE_BLUE_FIRE", RI_BOTTLE_EMPTY },
        { "MM_BOTTLE_RUTO_LETTER", RI_BOTTLE_EMPTY },
        // Clocks: draw the native clock-tower face (DrawClock) instead of falling through to
        // the RI_JUNK category stand-in (which model-cycles). Grants never reach the item map
        // (the clock branch in the grant adapter returns first) — this is draw/text only.
        { "MM_CLOCK", RI_TIME_PROGRESSIVE },
        { "MM_CLOCK1", RI_TIME_DAY_1 }, { "MM_CLOCK2", RI_TIME_NIGHT_1 }, { "MM_CLOCK3", RI_TIME_DAY_2 },
        { "MM_CLOCK4", RI_TIME_NIGHT_2 }, { "MM_CLOCK5", RI_TIME_DAY_3 }, { "MM_CLOCK6", RI_TIME_NIGHT_3 },
    };
    return m;
}

// A representative RandoItemId whose RandoItemType matches the given OoTMM CAMC category, so
// 2S2H's native CSMC textures the chest / pot / grass / crate accordingly. Each is verified in
// Rando/StaticData/Items.cpp to carry the listed RITYPE.
RandoItemId RepresentativeForCategory(ootmm::CamcCategory category) {
    switch (category) {
        case ootmm::CamcCategory::Major:      return RI_HOOKSHOT;              // RITYPE_MAJOR
        case ootmm::CamcCategory::BossKey:    return RI_GREAT_BAY_BOSS_KEY;    // RITYPE_BOSS_KEY
        case ootmm::CamcCategory::Key:        return RI_GREAT_BAY_SMALL_KEY;   // RITYPE_SMALL_KEY
        case ootmm::CamcCategory::Spider:     return RI_GS_TOKEN_SWAMP;        // RITYPE_SKULLTULA_TOKEN
        case ootmm::CamcCategory::Fairy:      return RI_CLOCK_TOWN_STRAY_FAIRY; // RITYPE_STRAY_FAIRY
        case ootmm::CamcCategory::Heart:      return RI_HEART_PIECE;           // RITYPE_HEALTH
        case ootmm::CamcCategory::MapCompass: return RI_GREAT_BAY_MAP;         // RITYPE_LESSER
        // 2S2H has no soul texture; a skulltula token reads far closer to "a captured soul"
        // than the old hookshot stand-in (and stays visually notable).
        case ootmm::CamcCategory::Soul:       return RI_GS_TOKEN_SWAMP;        // RITYPE_SKULLTULA_TOKEN
        case ootmm::CamcCategory::Normal:     break;
    }
    return RI_JUNK; // RITYPE_JUNK -> vanilla-style container
}

// EXACT model resolution: the placed item (or its same-named MM twin / curated equivalent) has
// real native MM art. nullopt means any RandoItemId we could return is only a category-shaped
// stand-in — those checks should draw the REAL foreign (OoT) model instead.
std::optional<RandoItemId> ExactDrawResolution(const std::string& id) {
    // A real MM item ALWAYS renders as its exact native model — the ground drop the player sees
    // must match the item they receive. (The CSMC container category follows from the exact
    // item's RandoItemType, which is precisely "container matches content".)
    const auto& map = MmItemToRI();
    if (const auto it = map.find(id); it != map.end()) {
        return it->second;
    }

    // Same-named MM item (prefix swap / SHARED strip) — exact art for the shared families
    // (bow, hookshot, bombs, bombchu, arrows, nuts, sticks, ocarina, magic, potions, milk,
    // hearts, rupees, Goron/Zora masks, ...).
    if (id.rfind("OOT_", 0) == 0) {
        if (const auto it = map.find("MM_" + id.substr(4)); it != map.end()) {
            return it->second;
        }
    }
    if (id.rfind("SHARED_", 0) == 0) {
        if (const auto it = map.find("MM_" + id.substr(7)); it != map.end()) {
            return it->second;
        }
    }
    static const std::unordered_map<std::string, RandoItemId> kOotVisualEquivalents = {
        // Dungeon rewards read as boss remains (the MM equivalent of medallions/stones).
        { "OOT_MEDALLION_FOREST", RI_REMAINS_ODOLWA },
        { "OOT_MEDALLION_FIRE", RI_REMAINS_GOHT },
        { "OOT_MEDALLION_WATER", RI_REMAINS_GYORG },
        { "OOT_MEDALLION_SPIRIT", RI_REMAINS_TWINMOLD },
        { "OOT_MEDALLION_SHADOW", RI_REMAINS_ODOLWA },
        { "OOT_MEDALLION_LIGHT", RI_REMAINS_GYORG },
        { "OOT_STONE_EMERALD", RI_REMAINS_ODOLWA },
        { "OOT_STONE_RUBY", RI_REMAINS_GOHT },
        { "OOT_STONE_SAPPHIRE", RI_REMAINS_GYORG },
        { "OOT_GS_TOKEN", RI_GS_TOKEN_SWAMP },
    };
    if (const auto it = kOotVisualEquivalents.find(id); it != kOotVisualEquivalents.end()) {
        return it->second;
    }
    return std::nullopt;
}

RandoItemId ResolveDrawModel(const ootmm::ItemPlacement& placement, const ootmm::Seed& seed) {
    const std::string& visualId = ootmm::twos2h::OotmmVisualItemId(placement, seed);
    if (const std::optional<RandoItemId> exact = ExactDrawResolution(visualId); exact.has_value()) {
        return *exact;
    }
    // Category representative — the CSMC container shape. The MODEL for these checks is
    // overridden at draw time by Ootmm2s2hDrawForeignRcModel (real OoT art); this RI only
    // types the container and serves as the last-resort model if the foreign draw misses.
    const ootmm::CamcCategory effective = ootmm::CamcCategoryForItem(visualId, placement.item.game, seed);
    return RepresentativeForCategory(effective);
}

} // namespace

// Public: what a check LOOKS like. og cloakTraps (logic/cloak.ts) disguises every trap as a
// random major item so the player wants to grab it; the PC seed doesn't export the generator's
// cloak map, so derive an equivalent deterministically — FNV-1a of the checkId indexes the
// seed's own major placements. Identity (the real item id) for everything else.
const std::string& OotmmVisualItemId(const ootmm::ItemPlacement& placement, const ootmm::Seed& seed) {
    const bool isTrap = placement.item.id.find("_TRAP_") != std::string::npos;
    if (!isTrap || !seed.GetBoolSetting("cloakTraps", false)) {
        return placement.item.id;
    }
    // Cloak candidates, built once per seed: non-trap MAJOR items that RESOLVE TO REAL ART
    // (an exact native MM model or a ported foreign OoT model). Major-ness comes from the
    // CAMC classifier's id table — the pc-seed export leaves placement.major false on every
    // placement, so filtering on it produced ZERO candidates and no cloak at all. The art
    // filter prevents picking ids with no renderable model (souls, spells, engine-only ids).
    static const ootmm::Seed* cachedSeed = nullptr;
    static std::vector<const std::string*> candidates;
    if (cachedSeed != &seed) {
        cachedSeed = &seed;
        candidates.clear();
        for (const ootmm::ItemPlacement& p : seed.placements) {
            if (p.item.id.find("_TRAP_") != std::string::npos ||
                ootmm::CamcRawCategoryForItem(p.item.id) != ootmm::CamcCategory::Major) {
                continue;
            }
            if (!ExactDrawResolution(p.item.id).has_value() && OotmmFindForeignModel(p.item.id) == nullptr) {
                continue;
            }
            candidates.push_back(&p.item.id);
        }
    }
    if (candidates.empty()) {
        return placement.item.id;
    }
    uint32_t hash = 2166136261u;
    for (const char c : placement.check.id) {
        hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
    }
    return *candidates[hash % candidates.size()];
}

// Public: per-draw CSMC agony gate. og OoTMM csmc=agony (matching our OoT side): every
// container reads as MAJOR gold until the Stone of Agony is obtained, then the texture
// matches contents. Identity for csmc=always / csmc=never / non-OoTMM saves.
RandoItemType Ootmm2s2hCsmcEffectiveType(RandoItemType nativeType) {
    if (!HasPcSeed()) {
        return nativeType;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr || seed->GetStringSetting("csmc", "always") != "agony" || runtime->HasObtainedAgony()) {
        return nativeType;
    }
    return RITYPE_MAJOR;
}

// Public: og csmc_chest.c csmcEnabledActor — whether chest csmc is active (og chests have NO gold pre-agony phase).
bool Ootmm2s2hChestCsmcActive(int16_t sceneId) {
    if (!HasPcSeed()) {
        return false;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return false;
    }
    if (sceneId == 0x3F) { // SCENE_LAST_GORON — og csmcEnabledActor MM gate (rolling chest trial)
        return false;
    }
    const std::string csmc = seed->GetStringSetting("csmc", "always");
    if (csmc == "never") {
        return false;
    }
    if (csmc == "agony" && !runtime->HasObtainedAgony()) {
        return false;
    }
    return true;
}

// Gold pre-agony phase: project rule (deliberately beyond og csmc_chest.c) — chests too read MAJOR gold until the stone reveals.
bool Ootmm2s2hChestGoldPhase(int16_t sceneId) {
    if (!HasPcSeed() || sceneId == 0x3F) { // SCENE_LAST_GORON
        return false;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    return seed != nullptr && seed->GetStringSetting("csmc", "always") == "agony" && !runtime->HasObtainedAgony();
}

// Public: og csmcChestId category for the OoTMM placement behind a native rc; nullopt when not OoTMM-owned.
std::optional<ootmm::CamcCategory> Ootmm2s2hChestCamc(RandoCheckId rc) {
    if (!HasPcSeed()) {
        return std::nullopt;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    const std::string* checkId = CheckIdForRc(rc);
    if (seed == nullptr || checkId == nullptr) {
        return std::nullopt;
    }
    const ootmm::ItemPlacement* placement = seed->FindPlacement(ootmm::Game::Mm, *checkId);
    if (placement == nullptr) {
        return std::nullopt;
    }
    const std::string& visualId = OotmmVisualItemId(*placement, *seed);
    return ootmm::CamcCategoryForItem(visualId, placement->item.game, *seed);
}

// Public: og csmc NORMAL rule. Once contents are revealed (csmc=always, or agony stone
// obtained), a junk-category (og CSMC_NORMAL) check renders as the fully VANILLA container —
// og never paints junk checks with a highlight texture. Pre-agony this returns false so the
// gold-until-agony gate keeps every check visibly MAJOR. False for non-OoTMM saves/checks.
bool Ootmm2s2hCheckIdIsVanillaJunk(const std::string& checkId) {
    if (!HasPcSeed()) {
        return false;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return false;
    }
    if (seed->GetStringSetting("csmc", "always") == "agony" && !runtime->HasObtainedAgony()) {
        return false; // gold phase: every check reads MAJOR, junk included
    }
    const ootmm::ItemPlacement* placement = seed->FindPlacement(ootmm::Game::Mm, checkId);
    if (placement == nullptr) {
        return false;
    }
    const std::string& visualId = OotmmVisualItemId(*placement, *seed);
    return ootmm::CamcCategoryForItem(visualId, placement->item.game, *seed) == ootmm::CamcCategory::Normal;
}

bool Ootmm2s2hRcIsVanillaJunk(RandoCheckId rc) {
    const std::string* checkId = CheckIdForRc(rc);
    return checkId != nullptr && Ootmm2s2hCheckIdIsVanillaJunk(*checkId);
}

// Public: OoTMM MM item id -> real 2S2H RandoItemId (or nullopt). The MM grant adapter
// uses this to DELIVER the item via Rando::GiveItem across the full MM item set (not just
// the ~40 in RandoItemFromSymbol), mirroring the OoT side. Same map that drives rendering,
// so the world model and the delivered item always agree.
std::optional<RandoItemId> MmItemIdToRI(const std::string& itemId) {
    const auto& map = MmItemToRI();
    const auto it = map.find(itemId);
    return it != map.end() ? std::optional<RandoItemId>(it->second) : std::nullopt;
}

// Public: representative draw model (CAMC-aware RandoItemId) for an OoTMM MM check's placed item.
// Used by the collectible ground-drop fallback (Ootmm2s2hCollectibles.cpp) to render the dropped
// item the same way the native rando path renders RANDO_SAVE_CHECKS[rc].randoItemId. RI_JUNK when
// the check / seed is unknown (vanilla-style model).
// Public: draw override for the native rando check draws (Rando::DrawItem). When the placed
// item has no exact MM art, the stored RandoItemId is only a CAMC-category representative
// (Major -> hookshot etc.) — draw the REAL foreign OoT model instead. Souls/ocarina buttons
// route through the same drawer's custom dispatch.
bool OotmmDrawForeignRcModel(RandoCheckId rc, PlayState* play) {
    if (play == nullptr || !HasPcSeed()) {
        return false;
    }
    const std::string* checkId = CheckIdForRc(rc);
    if (checkId == nullptr) {
        return false;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    const ootmm::ItemPlacement* placement = seed != nullptr ? seed->FindPlacement(ootmm::Game::Mm, *checkId) : nullptr;
    if (placement == nullptr) {
        return false;
    }
    const std::string& visualId = OotmmVisualItemId(*placement, *seed);
    if (ExactDrawResolution(visualId).has_value()) {
        return false; // native RandoItemId art is already exact
    }
    return Ootmm2s2hDrawForeignModelById(play, visualId.c_str()) != 0;
}

// Public wrapper: exact native art for an OoTMM item id (strips SHARED_/OOT_ to the MM twin); shared by decoy/prompt and ground draw.
std::optional<RandoItemId> OotmmExactDrawRI(const std::string& itemId) {
    return ExactDrawResolution(itemId);
}

RandoItemId OotmmDrawItemForCheck(const std::string& checkId) {
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return RI_JUNK;
    }
    const ootmm::ItemPlacement* placement = seed->FindPlacement(ootmm::Game::Mm, checkId);
    if (placement == nullptr) {
        return RI_JUNK;
    }
    return ResolveDrawModel(*placement, *seed);
}

void SyncSeedToRandoSaveChecks() {
    if (!HasPcSeed()) {
        return;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return;
    }

    // CAMC / "Container Appearance Matches Content" (OoTMM `csmc`: never / agony / always). 2S2H's
    // native CSMC (gRando.CSMC) textures chests, pots, grass and crates from each check's stored
    // RandoItemId -> RandoItemType. The textures are always on for agony seeds; the per-frame
    // Ootmm2s2hCsmcEffectiveType gate (called from every CSMC draw) renders every container as
    // MAJOR gold until the Stone of Agony is obtained, then reveals the per-content colors live —
    // the same behavior as the OoT side.
    const std::string csmc = seed->GetStringSetting("csmc", "always");
    CVarSetInteger("gRando.CSMC", csmc != "never" ? 1 : 0);

    int placedByName = 0;
    int placedByPhysical = 0;
    int placedByCurated = 0;
    int mmChecks = 0;
    ClearRcToCheckIdMap();
    for (const ootmm::ItemPlacement& placement : seed->placements) {
        if (placement.check.game != ootmm::Game::Mm) {
            continue; // 2S2H only owns MM-side checks; OoT checks are handled by SoH.
        }
        ++mmChecks;
        int source = 0;
        const RandoCheckId rc = ResolveCheck(placement, source);
        if (rc == RC_UNKNOWN) {
            continue;
        }
        // Mark shuffled and store the REAL item model so DrawItem renders it instead of
        // the cycling junk model; ootmm_core still delivers the actual grant.
        RANDO_SAVE_CHECKS[rc].shuffled = true;
        RANDO_SAVE_CHECKS[rc].randoItemId = ResolveDrawModel(placement, *seed);
        // Shops charge RANDO_SAVE_CHECKS[rc].price, which only the native generator fills.
        // og OoTMM without price shuffle uses the VANILLA prices (generator logic/price.ts
        // MM_SHOP_* tables, indexed per check).
        if (placement.check.type == "shop") {
            static const std::unordered_map<std::string, int> kMmShopVanillaPrices = {
                { "MM_BOMB_SHOP_ITEM_1", 30 },        { "MM_BOMB_SHOP_ITEM_2", 40 },
                { "MM_BOMB_SHOP_BOMB_BAG", 50 },      { "MM_BOMB_SHOP_BOMB_BAG_2", 90 },
                { "MM_CURIOSITY_SHOP_ALL_NIGHT_MASK", 500 },
                { "MM_TRADING_POST_ITEM_1", 30 },     { "MM_TRADING_POST_ITEM_2", 80 },
                { "MM_TRADING_POST_ITEM_3", 80 },     { "MM_TRADING_POST_ITEM_4", 50 },
                { "MM_TRADING_POST_ITEM_5", 10 },     { "MM_TRADING_POST_ITEM_6", 30 },
                { "MM_TRADING_POST_ITEM_7", 30 },     { "MM_TRADING_POST_ITEM_8", 30 },
                { "MM_SWAMP_POTION_SHOP_ITEM_1", 60 },{ "MM_SWAMP_POTION_SHOP_ITEM_2", 10 },
                { "MM_SWAMP_POTION_SHOP_ITEM_3", 20 },
                { "MM_GORON_SHOP_ITEM_1", 40 },       { "MM_GORON_SHOP_ITEM_2", 40 },
                { "MM_GORON_SHOP_ITEM_3", 80 },
                { "MM_ZORA_SHOP_ITEM_1", 90 },        { "MM_ZORA_SHOP_ITEM_2", 20 },
                { "MM_ZORA_SHOP_ITEM_3", 60 },
            };
            const auto priceIt = kMmShopVanillaPrices.find(placement.check.id);
            if (priceIt != kMmShopVanillaPrices.end()) {
                RANDO_SAVE_CHECKS[rc].price = static_cast<u16>(priceIt->second);
            }
        }
        // Record the reverse mapping so collection round-trips to the OoTMM checkId even when this
        // check resolved by physical identity / curated map (whose 2S2H name is not an OoTMM alias).
        RegisterRcToCheckId(rc, placement.check.id);
        if (source == 2) {
            ++placedByCurated;
        } else if (source == 1) {
            ++placedByPhysical;
        } else {
            ++placedByName;
        }
    }
    SPDLOG_INFO("[OoTMM] Synced {}/{} MM checks into RANDO_SAVE_CHECKS ({} name, {} scene+flag, {} curated)",
                placedByName + placedByPhysical + placedByCurated, mmChecks, placedByName, placedByPhysical,
                placedByCurated);
}

namespace {

// OoTMM mmPreActivatedOwls member key -> 2S2H OwlWarpId. Verified against z64scene.h:597-610.
const std::map<std::string, int>& OotmmOwlKeyToWarpId() {
    static const std::map<std::string, int> kMap = {
        { "clocktown", OWL_WARP_CLOCK_TOWN },        { "milkroad", OWL_WARP_MILK_ROAD },
        { "swamp", OWL_WARP_SOUTHERN_SWAMP },        { "woodfall", OWL_WARP_WOODFALL },
        { "mountain", OWL_WARP_MOUNTAIN_VILLAGE },   { "snowhead", OWL_WARP_SNOWHEAD },
        { "greatbay", OWL_WARP_GREAT_BAY_COAST },    { "zoracape", OWL_WARP_ZORA_CAPE },
        { "canyon", OWL_WARP_IKANA_CANYON },         { "tower", OWL_WARP_STONE_TOWER },
    };
    return kMap;
}

} // namespace

// Mirror of the SoH OoT-side RSK_ translation: push the OoTMM seed's MM-side gameplay
// settings into 2S2H's native rando options / save flags / behavior CVars so the world
// gates the way the seed asked. ootmm_core still delivers placed items; this only drives
// world behavior. Every option/flag name is verified in Types.h / z64save.h / z64scene.h.
// Idempotent — safe to call on every save load.
//
// SCOPE: only settings with a verified native lever and no soft-lock risk. Clock-as-items
// (`clocks`/`progressiveClocks`), `clockSpeed`, physical open-dungeons, MM key-rings and
// `openMoon` are deferred — they need item-id mapping / scene-state work / play-tested
// tuning, and half-implementing them could soft-lock. They are logged, not faked.
// Custom moon condition (specialConds.MOON) via the core evaluator over the cross-game granted ledger; true when absent.
bool Ootmm2s2hMoonConditionSatisfied() {
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return true;
    }
    // og Config_SpecialCond evaluator: counts every family from the durable cross-game ledger.
    return ootmm::SpecialCondSatisfied(*runtime, *seed, "MOON");
}

// Re-apply the moon gate from the current ledger. Called after every grant so earning the
// final counted item opens the moon within the same session (no reload needed).
void Ootmm2s2hEvaluateMoonCondition() {
    if (!HasPcSeed()) {
        return;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return;
    }
    const auto condIt = seed->specialConds.find("MOON");
    if (condIt == seed->specialConds.end() || condIt->second.count <= 0) {
        return;
    }
    RANDO_SAVE_OPTIONS[RO_ACCESS_MOON_REMAINS_COUNT] = Ootmm2s2hMoonConditionSatisfied() ? 0u : 255u;
}

void ApplyOotmmWorldSettings() {
    if (!HasPcSeed()) {
        return;
    }
    const ootmm::Runtime* runtime = ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return;
    }

    // --- Moon access ---------------------------------------------------------
    // CRITICAL: the OoTMM save path memsets the rando struct to 0, so REMAINS_COUNT
    // defaults to 0 (moon wide open). Restore the vanilla 4-remains gate explicitly.
    // A CUSTOM moon condition (specialConds.MOON, possibly counting CROSS-GAME items like
    // OoT medallions/stones) is evaluated from the runtime's granted-item ledger — the one
    // place that knows items collected in EITHER game — and drives the native remains gate:
    // satisfied -> 0 (open), unsatisfied -> 255 (locked). Re-evaluated on every load and on
    // every grant (Ootmm2s2hEvaluateMoonCondition below).
    // og's setting is the BOOLEAN `openMoon` (data.ts:1261), not a "moon" string.
    const bool openMoon = seed->GetBoolSetting("openMoon", false);
    const auto moonCond = seed->specialConds.find("MOON");
    if (moonCond != seed->specialConds.end() && moonCond->second.count > 0) {
        RANDO_SAVE_OPTIONS[RO_ACCESS_MOON_REMAINS_COUNT] = Ootmm2s2hMoonConditionSatisfied() ? 0u : 255u;
    } else {
        RANDO_SAVE_OPTIONS[RO_ACCESS_MOON_REMAINS_COUNT] = openMoon ? 0u : 4u;
    }
    RANDO_SAVE_OPTIONS[RO_ACCESS_MOON_MASKS_COUNT] = 0u;

    // --- og ROM-patch settings with existing native 2s2h levers, driven from the seed ---
    // freeScarecrowMm: Pierre appears on ocarina pull, no song (OoT twin already via RSK_SKIP_SCARECROWS_SONG).
    CVarSetInteger("gEnhancements.Playback.SkipScarecrowSong",
                   seed->GetBoolSetting("freeScarecrowMm", false) ? 1 : 0);
    // fastMasks (og MM_FAST_MASKS): skip the transformation cutscene.
    CVarSetInteger("gEnhancements.Masks.FastTransformation", seed->GetBoolSetting("fastMasks", false) ? 1 : 0);
    // lenientSpikes (og MM_LENIENT_SPIKES, og-default TRUE): FastSpikes is the closest native lever.
    CVarSetInteger("gEnhancements.Masks.GoronRollingFastSpikes", seed->GetBoolSetting("lenientSpikes", true) ? 1 : 0);
    // Reachability patches fed into logic (MM_HOOKSHOT_ANYWHERE / MM_CLIMB_MOST_SURFACES).
    CVarSetInteger("gCheats.HookshotAnywhere",
                   seed->GetStringSetting("hookshotAnywhereMm", "off") != "off" ? 1 : 0);
    CVarSetInteger("gCheats.ClimbAnywhere",
                   seed->GetStringSetting("climbMostSurfacesMm", "off") != "off" ? 1 : 0);
    // damageMultiplierMm -> the shift 2s2h's VB_MULTIPLY_INFLICTED_DMG applies (damage <<= n).
    {
        const std::string dmg = seed->GetStringSetting("damageMultiplierMm", "normal");
        const int shift = dmg == "double" ? 1 : dmg == "quadruple" ? 2 : dmg == "octuple" ? 3 : dmg == "ohko" ? 8 : 0;
        CVarSetInteger("gEnhancements.DifficultyOptions.DamageMultiplier", shift);
    }

    // --- openDungeonsMm (og MM_OPEN_WF/SH/GB/ST) -------------------------------------------
    // Native lever is GLOBAL, so a partial set opens all four (more permissive than og, logged); ST Elegy blocks in Ootmm2s2hOpenDungeons.cpp.
    {
        const int openCount = seed->WorldFlagCount("openDungeonsMm", 4);
        if (openCount > 0) {
            RANDO_SAVE_OPTIONS[RO_ACCESS_DUNGEONS] = RO_ACCESS_DUNGEONS_OPEN;
            if (openCount < 4) {
                SPDLOG_WARN("[OoTMM] openDungeonsMm names {}/4 temples; the native lever is global, "
                            "so all four entries are opened (more permissive than og, never blocking)",
                            openCount);
            }
        }
    }

    // --- "removed" key modes (og OOT/MM_NO_SMALL_KEY / NO_BOSS_KEY) -----------------------
    // og deletes keys from the pool AND unlocks doors: grant full key sets / boss keys at load (idempotent).
    if (seed->GetStringSetting("smallKeyShuffleMm", "ownDungeon") == "removed") {
        static constexpr struct {
            int idx;
            s8 max;
        } kMaxKeysMm[] = {
            { DUNGEON_SCENE_INDEX_WOODFALL_TEMPLE, 1 },
            { DUNGEON_SCENE_INDEX_SNOWHEAD_TEMPLE, 3 },
            { DUNGEON_SCENE_INDEX_GREAT_BAY_TEMPLE, 1 },
            { DUNGEON_SCENE_INDEX_STONE_TOWER_TEMPLE, 4 },
        };
        for (const auto& dungeon : kMaxKeysMm) {
            if (DUNGEON_KEY_COUNT(dungeon.idx) < dungeon.max) {
                DUNGEON_KEY_COUNT(dungeon.idx) = dungeon.max;
            }
        }
    }
    if (seed->GetStringSetting("bossKeyShuffleMm", "ownDungeon") == "removed") {
        SET_DUNGEON_ITEM(DUNGEON_BOSS_KEY, DUNGEON_SCENE_INDEX_WOODFALL_TEMPLE);
        SET_DUNGEON_ITEM(DUNGEON_BOSS_KEY, DUNGEON_SCENE_INDEX_SNOWHEAD_TEMPLE);
        SET_DUNGEON_ITEM(DUNGEON_BOSS_KEY, DUNGEON_SCENE_INDEX_GREAT_BAY_TEMPLE);
        SET_DUNGEON_ITEM(DUNGEON_BOSS_KEY, DUNGEON_SCENE_INDEX_STONE_TOWER_TEMPLE);
    }

    // --- Native soul system: hard off -----------------------------------------
    // OoTMM owns souls via the spawn veto (Ootmm2s2hSouls, gOwnedSouls ledger). The native
    // system keys off RANDO_INF_OBTAINED_SOUL_* flags that OoTMM grants never set, so if its
    // hooks register (e.g. an adopted leftover native-rando save carried these options in),
    // every mapped enemy is permanently unhittable and bosses stay frozen/invisible. Zeroing
    // the persisted options here runs before the deliberate ActorBehavior::OnFileLoad() re-run
    // below, so the conditional hooks re-evaluate to false and unregister.
    RANDO_SAVE_OPTIONS[RO_SHUFFLE_BOSS_SOULS] = 0u;
    RANDO_SAVE_OPTIONS[RO_SHUFFLE_ENEMY_SOULS] = 0u;
    RANDO_SAVE_OPTIONS[RO_SHUFFLE_TRIFORCE_PIECES] = 0u;

    // --- Stray-fairy reward gate --------------------------------------------
    // Per-dungeon fairy count required for the Great Fairy reward (Logic.h:228). Only
    // REQUIRED is the gate; MAX feeds native pool generation (not run for OoTMM seeds).
    RANDO_SAVE_OPTIONS[RO_STRAY_FAIRIES_REQUIRED] =
        static_cast<uint32_t>(seed->GetIntSetting("strayFairyRewardCount", 15));

    // --- Moon-crash behavior ------------------------------------------------
    // "cycle" keeps progress + allows saving on the Clock Tower roof (native MoonCrashSave,
    // keyed on this CVar); "reset" is the vanilla wipe.
    const std::string moonCrash = seed->GetStringSetting("moonCrash", "reset");
    CVarSetInteger("gEnhancements.Cycle.SaveOnMoonCrash", moonCrash == "cycle" ? 1 : 0);

    // --- Fierce Deity anywhere (og CFG_MM_FD_ANYWHERE) ------------------------
    // og lifts the boss-lair-only equip restriction when the seed enables it; 2S2H ships the
    // same QoL natively — drive its CVar from the seed so the mask works wherever og allows.
    CVarSetInteger("gEnhancements.Masks.FierceDeitysAnywhere",
                   seed->GetBoolSetting("fierceDeityAnywhere", false) ? 1 : 0);

    // --- D-pad equips ---------------------------------------------------------
    // og OoTMM ships D-pad item slots as a core QoL; force the enhancement on for every
    // seed session (SoH mirrors this with gEnhancements.DpadEquips).
    CVarSetInteger("gEnhancements.Dpad.DpadEquips", 1);

    // --- Pause-menu save prompt ----------------------------------------------
    // OoTMM lets the player save from the pause menu (B button -> "Would you like to save?")
    // in BOTH games. 2S2H ships exactly that as the PauseSave enhancement; force it on for
    // OoTMM sessions so MM has a real save prompt (vanilla MM only saves at owls / SoT).
    CVarSetInteger("gEnhancements.Saving.PauseSave", 1);

    // --- Story/intro suppression ---------------------------------------------
    // og OoTMM neutralizes MM's story chain at the code level (Play_FastInit zeroes the
    // pending cutscene every boot; the intro/first-cycle checks are patched out). The save
    // flags alone do NOT cover the actor-gated triggers — Tatl's Elf_Msg story interjections,
    // the Skull Kid Dm_Stk cutscenes and the area entry pans all fire from actors. 2S2H ships
    // the matching skips as enhancements; force them on so a fresh seed behaves like og OoTMM
    // (no Termina first-entry pan, no Tatl story dialogs, no story cutscenes).
    CVarSetInteger("gEnhancements.Cutscenes.SkipIntroSequence", 1);
    CVarSetInteger("gEnhancements.Cutscenes.SkipFirstCycle", 1);
    CVarSetInteger("gEnhancements.Cutscenes.SkipStoryCutscenes", 1);
    CVarSetInteger("gEnhancements.Cutscenes.SkipMiscInteractions", 1);
    CVarSetInteger("gEnhancements.Cutscenes.SkipEntranceCutscenes", 1);
    CVarSetInteger("gEnhancements.Cutscenes.SkipOnePointCutscenes", 1);

    // --- Pre-activated owl statues ------------------------------------------
    // Activate each owl statue named in the worldFlag (WorldFlagContains also handles the
    // "all" resolution). The matching warp item, if any, is delivered by normal collection.
    int owlsActivated = 0;
    for (const auto& [key, warpId] : OotmmOwlKeyToWarpId()) {
        if (seed->WorldFlagContains("mmPreActivatedOwls", key)) {
            Sram_ActivateOwl(static_cast<u8>(warpId));
            ++owlsActivated;
        }
    }

    // --- Cleared-dungeon overworld state ------------------------------------
    // OoTMM clearStateDungeonsMm grants the post-boss "cleared" region state without
    // beating the temple. Verified flags exist only for Woodfall and Great Bay.
    if (seed->WorldFlagContains("clearStateDungeonsMm", "WF")) {
        SET_WEEKEVENTREG(WEEKEVENTREG_CLEARED_WOODFALL_TEMPLE);
    }
    if (seed->WorldFlagContains("clearStateDungeonsMm", "GB")) {
        SET_WEEKEVENTREG(WEEKEVENTREG_CLEARED_GREAT_BAY_TEMPLE);
    }

    // --- Deferred (logged, never faked) -------------------------------------
    if (seed->GetBoolSetting("clocks")) {
        SPDLOG_INFO("[OoTMM] clocks-as-items active: time flows only through owned half-day clocks "
                    "(gate in Ootmm2s2hClocks.cpp; ownership from the runtime ledger).");
    }
    if (!seed->GetStringSetting("clockSpeed", "default").empty() &&
        seed->GetStringSetting("clockSpeed", "default") != "default") {
        SPDLOG_WARN("[OoTMM] seed requests clockSpeed={}; not yet mapped (needs play-tested "
                    "timeSpeedOffset tuning).", seed->GetStringSetting("clockSpeed", "default"));
    }

    // --- Collectible detection gating (Allsanity) ---
    // Most MM collectibles (grass/pots/crates/barrels/snowballs/freestanding/hearts) register
    // their detection on IS_RANDO alone and fire on RANDO_SAVE_CHECKS[rc].shuffled (already set
    // by SyncSeedToRandoSaveChecks), so they need nothing here. TREES are the exception:
    // InitObjTreeBehavior gates registration on RANDO_SAVE_OPTIONS[RO_SHUFFLE_TREE_DROPS]
    // (ObjTree.cpp). The OnSaveLoad hook re-runs Rando::ActorBehavior::OnFileLoad() after this
    // so the option takes effect this load.
    if (seed->GetStringSetting("shuffleTreesMm", "none") != "none") {
        RANDO_SAVE_OPTIONS[RO_SHUFFLE_TREE_DROPS] = RO_GENERIC_ON;
    }

    SPDLOG_INFO("[OoTMM] Applied MM world settings (openMoon={}, strayFairyReq={}, owls={}, moonCrash={}).",
                openMoon, RANDO_SAVE_OPTIONS[RO_STRAY_FAIRIES_REQUIRED], owlsActivated, moonCrash);
}

} // namespace ootmm::twos2h

static void RegisterOotmmRandoSync() {
    // Re-mark the OoTMM checks shuffled each time a (rando) save loads, so the native
    // detection recognizes every OoTMM location. New games go through OnFileCreate which
    // sets SAVETYPE_RANDO first; this OnSaveLoad pass also covers loading an existing
    // OoTMM save and is idempotent.
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSaveLoad>([](s16 fileNum) {
        ootmm::twos2h::SyncSeedToRandoSaveChecks();
        ootmm::twos2h::ApplyOotmmWorldSettings();
        // RO_SHUFFLE_TREE_DROPS (set in ApplyOotmmWorldSettings) gates tree-actor hook
        // REGISTRATION (InitObjTreeBehavior reads it). Re-run the native actor-behavior
        // registration now that the option is set, regardless of OnSaveLoad hook order.
        Rando::ActorBehavior::OnFileLoad();
    });
}

static RegisterShipInitFunc initFuncOotmmRandoSync(RegisterOotmmRandoSync);
