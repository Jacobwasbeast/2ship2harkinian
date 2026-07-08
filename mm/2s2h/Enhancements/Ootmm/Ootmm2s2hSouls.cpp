// OoTMM soul shuffle for the MM (2S2H) side. Mirror of OotmmSohSouls.cpp; ports OoTMM's
// MM canSpawnSoul table (packages/generator/src/mm/actors.c) and vetoes actor spawning via
// 2S2H's ShouldActorInit hook (returning false makes the engine kill the actor pre-init).

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSouls.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"

#include "ootmm/Runtime.hpp"

#include <spdlog/spdlog.h>
#include <string>
#include <unordered_set>

extern "C" {
#include "z64actor.h"
#include "variables.h"
}

extern "C" PlayState* gPlayState;

namespace {

std::unordered_set<std::string> gOwnedSouls;
std::unordered_set<std::string> gShuffledSouls;
int gSoulsActive = -1;
int gRoomLackSoul = 0;
int gLastRoom = -1;

bool SoulsActive() {
    if (gSoulsActive < 0) {
        gSoulsActive = 0;
        gShuffledSouls.clear();
        const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
        if (seed != nullptr) {
            for (const ootmm::ItemPlacement& p : seed->placements) {
                if (p.item.id.rfind("MM_SOUL", 0) == 0) {
                    gSoulsActive = 1;
                    gShuffledSouls.insert(p.item.id);
                }
            }
        }
    }
    return gSoulsActive == 1;
}

// Gate only obtainable souls; multiworld placements may live in another world, so the per-category seed setting is the durable shuffled signal.
bool SoulCategoryShuffled(const std::string& soul) {
    const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) return false;
    if (soul.rfind("MM_SOUL_ENEMY", 0) == 0)  return seed->GetBoolSetting("soulsEnemyMm");
    if (soul.rfind("MM_SOUL_BOSS", 0) == 0)    return seed->GetBoolSetting("soulsBossMm");
    if (soul.rfind("MM_SOUL_NPC", 0) == 0)     return seed->GetBoolSetting("soulsNpcMm");
    if (soul.rfind("MM_SOUL_ANIMAL", 0) == 0)  return seed->GetBoolSetting("soulsAnimalMm");
    if (soul.rfind("MM_SOUL_MISC", 0) == 0)    return seed->GetBoolSetting("soulsMiscMm");
    return false;
}

bool SoulIsShuffled(const std::string& soul) {
    return gShuffledSouls.find(soul) != gShuffledSouls.end() || SoulCategoryShuffled(soul);
}

// Ported from OoTMM MM canSpawnSoul (actor id refined by params/scene/room). Returns the
// gating soul item id, or "" when the actor is never soul-gated.
std::string SoulForActor(int actorId, uint16_t params, int sceneId, int room) {
    switch (actorId) {
    case ACTOR_EN_GINKO_MAN:
        return "MM_SOUL_NPC_BANKER";
    case ACTOR_EN_AN:
        return "MM_SOUL_NPC_ANJU";
    case ACTOR_EN_GURUGURU:
        return "MM_SOUL_NPC_GURU_GURU";
    case ACTOR_EN_DAIKU:
    case ACTOR_EN_DAIKU2:
        if (sceneId == 0x12 && room == 0x01)
            return "MM_SOUL_NPC_MAYOR_DOTOUR";
        return "MM_SOUL_NPC_CARPENTERS";
    case ACTOR_EN_MS:
        return "MM_SOUL_NPC_BEAN_SALESMAN";
    case ACTOR_EN_MA_YTO:
    case ACTOR_EN_MA_YTS:
    case ACTOR_EN_MA4:
        return "MM_SOUL_NPC_MALON";
    case ACTOR_EN_INVADEPOH:
        switch ((params >> 4) & 0xf)
        {
        case 0x4:
        case 0x5:
        case 0x7:
        case 0x8:
        case 0x9:
        case 0xb:
        case 0xc:
            return "MM_SOUL_NPC_MALON";
        }
        break;
    case ACTOR_EN_ZOT:
    case ACTOR_EN_ZOW:
        return "MM_SOUL_NPC_ZORA";
    case ACTOR_EN_BJT:
        return "MM_SOUL_NPC_TOILET_HAND";
    case ACTOR_EN_BAL:
        return "MM_SOUL_NPC_TINGLE";
    case ACTOR_EN_TAKARAYA:
        return "MM_SOUL_NPC_BOMBCHU_BOWLING_LADY";
    case ACTOR_EN_KBT:
    case ACTOR_EN_KGY:
        return "MM_SOUL_NPC_BLACKSMITHS";
    case ACTOR_EN_GB2:
        return "MM_SOUL_NPC_POE_COLLECTOR";
    case ACTOR_EN_TAB:
        return "MM_SOUL_NPC_TALON";
    case ACTOR_EN_BJI_01:
        return "MM_SOUL_NPC_ASTRONOMER";
    case ACTOR_EN_MUTO:
    case ACTOR_EN_HEISHI:
    case ACTOR_EN_BAISEN:
        if (sceneId == 0x12 && room != 0x01)
            return "";
        /* Fallthrough */
    case ACTOR_EN_DT:
        return "MM_SOUL_NPC_MAYOR_DOTOUR";
    case ACTOR_EN_TRT:
    case ACTOR_EN_TRT2:
    case ACTOR_EN_TRU:
    case ACTOR_EN_TRU_MT:
        return "MM_SOUL_NPC_KOUME_KOTAKE";
    case ACTOR_EN_KITAN:
        return "MM_SOUL_NPC_KEATON";
    case ACTOR_EN_TEST3:
        return "MM_SOUL_NPC_KAFEI";
    case ACTOR_EN_TOTO:
        return "MM_SOUL_NPC_TOTO";
    case ACTOR_EN_ZOV:
        return "MM_SOUL_NPC_RUTO";
    case ACTOR_EN_ZOD:
    case ACTOR_EN_ZOS:
    case ACTOR_EN_ZOB:
        return "MM_SOUL_NPC_ZORA_MUSICIANS";
    case ACTOR_EN_FU:
        return "MM_SOUL_NPC_HONEY_DARLING";
    case ACTOR_EN_SOB1:
        switch (params & 0xf)
        {
        case 0:
            return "MM_SOUL_NPC_ZORA_SHOPKEEPER";
        case 1:
            return "MM_SOUL_NPC_GORON_SHOPKEEPER";
        case 2:
            return "MM_SOUL_NPC_BOMBCHU_SHOPKEEPER";
        default:
            return "";
        }
    case ACTOR_EN_JGAME_TSN:
    case ACTOR_EN_TSN:
        return "MM_SOUL_NPC_CHEST_GAME_OWNER";
    case ACTOR_EN_LIFT_NUTS:
        return "MM_SOUL_NPC_PLAYGROUND_SCRUBS";
    case ACTOR_EN_DNP:
        return "MM_SOUL_NPC_DEKU_PRINCESS";
    case ACTOR_EN_DNQ:
        return "MM_SOUL_NPC_DEKU_KING";
    case ACTOR_EN_TK:
        return "MM_SOUL_NPC_DAMPE";
    case ACTOR_EN_PO_COMPOSER:
        return "MM_SOUL_NPC_COMPOSER_BROS";
    case ACTOR_EN_STH:
    case ACTOR_EN_JA:
    case ACTOR_EN_YB:
    case ACTOR_EN_RZ:
    case ACTOR_EN_MM3:
    case ACTOR_EN_PM:
        return "MM_SOUL_NPC_CITIZEN";
    case ACTOR_EN_DNO:
        return "MM_SOUL_NPC_BUTLER_DEKU";
    case ACTOR_EN_BOM_BOWL_MAN:
    case ACTOR_EN_BOMJIMA:
    case ACTOR_EN_BOMJIMB:
    case ACTOR_EN_BOMBERS:
    case ACTOR_EN_BOMBERS2:
    case ACTOR_EN_BOMBAL:
        return "MM_SOUL_NPC_BOMBERS";
    case ACTOR_EN_RSN:
        return "MM_SOUL_NPC_BOMBCHU_SHOPKEEPER";
    case ACTOR_EN_OSSAN:
        switch (params & 0xf)
        {
        case 0x00:
            return "MM_SOUL_NPC_FISHING_POND_OWNER";
        case 0x01:
            return "MM_SOUL_NPC_ROOFTOP_MAN";
        default:
            return "";
        }
    case ACTOR_EN_ANI:
        return "MM_SOUL_NPC_ROOFTOP_MAN";
    case ACTOR_EN_GO:
        switch (params)
        {
        case 0x08:
            return "MM_SOUL_NPC_MEDIGORON";
        default:
            return "MM_SOUL_NPC_GORON";
        }
    case ACTOR_EN_S_GORO:
        return "MM_SOUL_NPC_GORON";
    case ACTOR_EN_GK:
        return "MM_SOUL_NPC_GORON_CHILD";
    case ACTOR_EN_JG:
        return "MM_SOUL_NPC_GORON_ELDER";
    case ACTOR_EN_DAI:
        return "MM_SOUL_NPC_BIGGORON";
    case ACTOR_EN_SYATEKI_MAN:
        if (sceneId == 0x24)
            return "MM_SOUL_NPC_BAZAAR_SHOPKEEPER";
        else
            return "MM_SOUL_NPC_SHOOTING_GALLERY_OWNER";
    case ACTOR_EN_SYATEKI_OKUTA:
        return "MM_SOUL_NPC_SHOOTING_GALLERY_OWNER";
    case ACTOR_EN_MK:
        return "MM_SOUL_NPC_SCIENTIST";
    case ACTOR_EN_IN:
    case ACTOR_EN_GM:
        return "MM_SOUL_NPC_GORMAN";
    case ACTOR_EN_HS:
        return "MM_SOUL_NPC_GROG";
    case ACTOR_EN_AOB_01:
        return "MM_SOUL_NPC_DOG_LADY";
    case ACTOR_EN_AL:
        return "MM_SOUL_NPC_AROMA";
    case ACTOR_EN_JS:
        return "MM_SOUL_NPC_MOON_CHILDREN";
    case ACTOR_EN_SHN:
        return "MM_SOUL_NPC_TOURIST_CENTER";
    case ACTOR_EN_NB:
        return "MM_SOUL_NPC_OLD_HAG";
    case ACTOR_EN_KENDO_JS:
        return "MM_SOUL_NPC_CARPET_MAN";
    case ACTOR_EN_OKUTA:
    case ACTOR_EN_BIGOKUTA:
        return "MM_SOUL_ENEMY_OCTOROK";
    case ACTOR_EN_WALLMAS:
        return "MM_SOUL_ENEMY_WALLMASTER";
    case ACTOR_EN_DODONGO:
        return "MM_SOUL_ENEMY_DODONGO";
    case ACTOR_EN_FIREFLY:
        return "MM_SOUL_ENEMY_KEESE";
    case ACTOR_EN_TITE:
        return "MM_SOUL_ENEMY_TEKTITE";
    case ACTOR_EN_PEEHAT:
        return "MM_SOUL_ENEMY_PEAHAT";
    case ACTOR_EN_DINOFOS:
        return "MM_SOUL_ENEMY_LIZALFOS_DINOLFOS";
    case ACTOR_EN_ST:
        return "MM_SOUL_ENEMY_SKULLTULA";
    case ACTOR_EN_AM:
    case ACTOR_EN_FAMOS:
        return "MM_SOUL_ENEMY_ARMOS";
    case ACTOR_EN_DEKUBABA:
    case ACTOR_EN_KAREBABA:
        return "MM_SOUL_ENEMY_DEKU_BABA";
    case ACTOR_EN_DEKUNUTS:
        return "MM_SOUL_ENEMY_DEKU_SCRUB";
    case ACTOR_EN_BBFALL:
    case ACTOR_EN_BB:
        return "MM_SOUL_ENEMY_BUBBLE";
    case ACTOR_EN_VM:
        return "MM_SOUL_ENEMY_BEAMOS";
    case ACTOR_EN_RD:
    case ACTOR_EN_TALK_GIBUD:
    case ACTOR_EN_RAILGIBUD:
        return "MM_SOUL_ENEMY_REDEAD_GIBDO";
    case ACTOR_EN_SW:
        if (params & 0x03)
            return "MM_SOUL_MISC_GS";
        return "MM_SOUL_ENEMY_SKULLWALLTULA";
    case ACTOR_OBJ_MAKEKINSUTA:
        return "MM_SOUL_MISC_GS";
    case ACTOR_EN_SB:
        return "MM_SOUL_ENEMY_SHELL_BLADE";
    case ACTOR_EN_RR:
        return "MM_SOUL_ENEMY_LIKE_LIKE";
    case ACTOR_EN_IK:
        return "MM_SOUL_ENEMY_IRON_KNUCKLE";
    case ACTOR_EN_FZ:
        return "MM_SOUL_ENEMY_FREEZARD";
    case ACTOR_EN_WF:
        return "MM_SOUL_ENEMY_WOLFOS";
    case ACTOR_EN_CROW:
        return "MM_SOUL_ENEMY_GUAY";
    case ACTOR_EN_TUBO_TRAP:
        return "MM_SOUL_ENEMY_FLYING_POT";
    case ACTOR_EN_FLOORMAS:
        return "MM_SOUL_ENEMY_FLOORMASTER";
    case ACTOR_EN_SLIME:
        return "MM_SOUL_ENEMY_CHUCHU";
    case ACTOR_EN_DRAGON:
        return "MM_SOUL_ENEMY_DEEP_PYTHON";
    case ACTOR_EN_PR:
    case ACTOR_EN_PR2:
    case ACTOR_EN_PRZ:
        return "MM_SOUL_ENEMY_SKULLFISH";
    case ACTOR_EN_WDHAND:
        return "MM_SOUL_ENEMY_DEXIHAND";
    case ACTOR_EN_GRASSHOPPER:
        return "MM_SOUL_ENEMY_DRAGONFLY";
    case ACTOR_EN_SNOWMAN:
        return "MM_SOUL_ENEMY_EENO";
    case ACTOR_EN_EGOL:
        return "MM_SOUL_ENEMY_EYEGORE";
    case ACTOR_EN_PP:
        return "MM_SOUL_ENEMY_HIPLOOP";
    case ACTOR_EN_RAT:
        return "MM_SOUL_ENEMY_REAL_BOMBCHU";
    case ACTOR_EN_THIEFBIRD:
        return "MM_SOUL_ENEMY_TAKKURI";
    case ACTOR_EN_MKK:
        return "MM_SOUL_ENEMY_BOE";
    case ACTOR_EN_BAGUO:
        return "MM_SOUL_ENEMY_NEJIRON";
    case ACTOR_BOSS_05:
        return "MM_SOUL_ENEMY_BIO_BABA";
    case ACTOR_EN_JSO:
    case ACTOR_EN_JSO2:
        return "MM_SOUL_ENEMY_GARO";
    case ACTOR_EN_WIZ:
    case ACTOR_EN_WIZ_BROCK:
        return "MM_SOUL_ENEMY_WIZZROBE";
    case ACTOR_EN_DEATH:
        return "MM_SOUL_ENEMY_GOMESS";
    case ACTOR_EN_PAMETFROG:
    case ACTOR_EN_BIGSLIME:
    case ACTOR_EN_BIGPAMET:
        return "MM_SOUL_ENEMY_GEKKO";
    case ACTOR_EN_BAT:
        return "MM_SOUL_ENEMY_BAD_BAT";
    case ACTOR_EN_KAME:
        return "MM_SOUL_ENEMY_SNAPPER";
    case ACTOR_BOSS_04:
        return "MM_SOUL_ENEMY_WART";
    case ACTOR_EN_BSB:
        return "MM_SOUL_ENEMY_CAPTAIN_KEETA";
    case ACTOR_BOSS_01:
        return "MM_SOUL_BOSS_ODOLWA";
    case ACTOR_BOSS_HAKUGIN:
        return "MM_SOUL_BOSS_GOHT";
    case ACTOR_BOSS_03:
        return "MM_SOUL_BOSS_GYORG";
    case ACTOR_BOSS_02:
        return "MM_SOUL_BOSS_TWINMOLD";
    case ACTOR_EN_KNIGHT:
    case ACTOR_BOSS_06:
        return "MM_SOUL_BOSS_IGOS";
    case ACTOR_EN_NEO_REEBA:
        return "MM_SOUL_ENEMY_LEEVER";
    case ACTOR_EN_SKB:
        if ((sceneId == 0x43) && (room == 0x01)) /* Upper graveyard */
            return "";
        /* Fallthrough */
    case ACTOR_EN_HINT_SKB:
    case ACTOR_EN_RAIL_SKB:
        return "MM_SOUL_ENEMY_STALCHILD";
    case ACTOR_EN_SELLNUTS:
    case ACTOR_EN_SCOPENUTS:
    case ACTOR_EN_AKINDONUTS:
        return "MM_SOUL_MISC_BUSINESS_SCRUB";
    case ACTOR_EN_GE1:
    case ACTOR_EN_GE2:
    case ACTOR_EN_GE3:
        return "MM_SOUL_NPC_THIEVES";
    case ACTOR_EN_KAIZOKU:
        return "MM_SOUL_ENEMY_THIEVES";
    case ACTOR_EN_NIW:
    case ACTOR_EN_NWC:
        return "MM_SOUL_ANIMAL_CUCCO";
    case ACTOR_EN_COW:
        return "MM_SOUL_ANIMAL_COW";
    case ACTOR_EN_DG:
    case ACTOR_EN_RACEDOG:
        return "MM_SOUL_ANIMAL_DOG";
    case ACTOR_EN_BUTTE:
        return "MM_SOUL_ANIMAL_BUTTERFLY";
    case ACTOR_EN_PO_SISTERS:
    case ACTOR_EN_POH:
    case ACTOR_EN_BIGPO:
        return "MM_SOUL_ENEMY_POE";
    }
    return "";
}

void RebuildOwnedFromChecks() {
    gOwnedSouls.clear();
    gSoulsActive = -1;
    const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) return;
    for (const ootmm::ItemPlacement& p : seed->placements) {
        if (p.item.id.rfind("MM_SOUL", 0) != 0) continue;
        if (runtime->IsCheckCompleted(p.check.game, p.check.id)) gOwnedSouls.insert(p.item.id);
    }
    // Durable obtained set: starting items / regrants / multiworld deliveries are absent from local placements.
    for (const std::string& id : runtime->ObtainedItemIds()) {
        if (id.rfind("MM_SOUL", 0) == 0) gOwnedSouls.insert(id);
    }
    SPDLOG_INFO("[OoTMM] MM soul shuffle: active={}, owned {} souls", SoulsActive(), gOwnedSouls.size());
}

} // namespace

extern "C" void Ootmm_GrantSoulMm(const char* itemId) {
    if (itemId != nullptr && std::string(itemId).rfind("MM_SOUL", 0) == 0) {
        gOwnedSouls.insert(itemId);
    }
}

extern "C" int32_t Ootmm_RoomLackSoulMm(void) { return gRoomLackSoul; }

static void RegisterOotmm2s2hSouls() {
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSaveLoad>([](s16 fileNum) {
        if (ootmm::twos2h::HasPcSeed()) RebuildOwnedFromChecks();
    });
    GameInteractor::Instance->RegisterGameHook<GameInteractor::ShouldActorInit>([](Actor* actor, bool* should) {
        if (!ootmm::twos2h::HasPcSeed() || !SoulsActive() || actor == nullptr || gPlayState == nullptr) return;
        const int room = gPlayState->roomCtx.curRoom.num;
        if (room != gLastRoom) { gLastRoom = room; gRoomLackSoul = 0; }
        const std::string soul = SoulForActor(actor->id, (uint16_t)actor->params, gPlayState->sceneId, room);
        if (!soul.empty() && SoulIsShuffled(soul) && gOwnedSouls.find(soul) == gOwnedSouls.end()) {
            *should = false;
            if (soul.rfind("MM_SOUL_ENEMY", 0) == 0 || soul.rfind("MM_SOUL_BOSS", 0) == 0) {
                gRoomLackSoul = 1;
            }
        }
    });
}

static RegisterShipInitFunc initFuncOotmm2s2hSouls(RegisterOotmm2s2hSouls);
