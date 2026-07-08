#include "2s2h/Enhancements/Ootmm/Ootmm2s2hGrantAdapter.h"
#include "2s2h/CustomMessage/CustomMessage.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSouls.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hOcarinaButtons.h"

#include "Rando/Rando.h"
#include "2s2h/CustomItem/CustomItem.h" // CUSTOM_ITEM_FLAGS for the decoy presentation
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hForeignModels.h"
#include "2s2h/GameInteractor/GameInteractor.h" // GIEventTrap safe-state deferral for traps
#include "ootmm/Camc.hpp" // ProgressiveTierName (og tier-resolved prompt names)
#include "ootmm/NativeGrantAction.hpp"
#include "ootmm/Runtime.hpp"

#include <algorithm>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <spdlog/spdlog.h>

extern "C" {
#include "functions.h"
#include "macros.h"
#include "variables.h"
#include "z64.h"
// Delivery-failure accounting (verify self-test); defined at the bottom of this file.
void Ootmm_SelftestNoteDeliveryFailure(const char* itemId);
int32_t Ootmm_SelftestDeliveryFailures(void);
// MM Player_ApplyDamage (APPLY_DAMAGE_ADDR in ootmm_core traps.c); declared locally, no public header exposes it.
void func_80833B18(PlayState* play, Player* thisx, s32 arg2, f32 speed, f32 velocityY, s16 arg5,
                   s32 invincibilityTimer);
}

namespace ootmm::twos2h {
namespace {

[[nodiscard]] std::optional<int> ItemFromSymbol(std::string_view symbol) {
    if (symbol == "ITEM_BOW") return ITEM_BOW;
    if (symbol == "ITEM_HOOKSHOT") return ITEM_HOOKSHOT;
    if (symbol == "ITEM_OCARINA_OF_TIME") return ITEM_OCARINA_OF_TIME;
    if (symbol == "ITEM_LENS_OF_TRUTH") return ITEM_LENS_OF_TRUTH;
    if (symbol == "ITEM_BOMB_BAG_20") return ITEM_BOMB_BAG_20;
    if (symbol == "ITEM_SHIELD_HERO") return ITEM_SHIELD_HERO;
    if (symbol == "ITEM_SHIELD_MIRROR") return ITEM_SHIELD_MIRROR;
    if (symbol == "ITEM_SWORD_GREAT_FAIRY") return ITEM_SWORD_GREAT_FAIRY;
    if (symbol == "ITEM_BOMB") return ITEM_BOMB;
    if (symbol == "ITEM_BOMBCHU") return ITEM_BOMBCHU;
    if (symbol == "ITEM_DEKU_NUT") return ITEM_DEKU_NUT;
    if (symbol == "ITEM_DEKU_STICK") return ITEM_DEKU_STICK;
    if (symbol == "ITEM_SLINGSHOT") return ITEM_SLINGSHOT;
    return std::nullopt;
}

[[nodiscard]] std::optional<RandoItemId> RandoItemFromSymbol(std::string_view symbol) {
    if (symbol == "RI_BOW") return RI_BOW;
    if (symbol == "RI_HOOKSHOT") return RI_HOOKSHOT;
    if (symbol == "RI_OCARINA") return RI_OCARINA;
    if (symbol == "RI_LENS") return RI_LENS;
    if (symbol == "RI_BOMB_BAG_20") return RI_BOMB_BAG_20;
    if (symbol == "RI_SHIELD_HERO") return RI_SHIELD_HERO;
    if (symbol == "RI_SHIELD_MIRROR") return RI_SHIELD_MIRROR;
    if (symbol == "RI_GREAT_FAIRY_SWORD") return RI_GREAT_FAIRY_SWORD;
    if (symbol == "RI_BOTTLE_CHATEAU_ROMANI") return RI_BOTTLE_CHATEAU_ROMANI;
    if (symbol == "RI_BOTTLE_EMPTY") return RI_BOTTLE_EMPTY;
    if (symbol == "RI_BOTTLE_GOLD_DUST") return RI_BOTTLE_GOLD_DUST;
    if (symbol == "RI_BOTTLE_MILK") return RI_BOTTLE_MILK;
    if (symbol == "RI_BOTTLE_RED_POTION") return RI_BOTTLE_RED_POTION;
    if (symbol == "RI_MASK_ALL_NIGHT") return RI_MASK_ALL_NIGHT;
    if (symbol == "RI_MASK_BLAST") return RI_MASK_BLAST;
    if (symbol == "RI_MASK_BREMEN") return RI_MASK_BREMEN;
    if (symbol == "RI_MASK_BUNNY") return RI_MASK_BUNNY;
    if (symbol == "RI_MASK_CAPTAIN") return RI_MASK_CAPTAIN;
    if (symbol == "RI_MASK_CIRCUS_LEADER") return RI_MASK_CIRCUS_LEADER;
    if (symbol == "RI_MASK_COUPLE") return RI_MASK_COUPLE;
    if (symbol == "RI_MASK_DEKU") return RI_MASK_DEKU;
    if (symbol == "RI_MASK_DON_GERO") return RI_MASK_DON_GERO;
    if (symbol == "RI_MASK_FIERCE_DEITY") return RI_MASK_FIERCE_DEITY;
    if (symbol == "RI_MASK_GARO") return RI_MASK_GARO;
    if (symbol == "RI_MASK_GIANT") return RI_MASK_GIANT;
    if (symbol == "RI_MASK_GIBDO") return RI_MASK_GIBDO;
    if (symbol == "RI_MASK_GORON") return RI_MASK_GORON;
    if (symbol == "RI_MASK_GREAT_FAIRY") return RI_MASK_GREAT_FAIRY;
    if (symbol == "RI_MASK_KAFEIS_MASK") return RI_MASK_KAFEIS_MASK;
    if (symbol == "RI_MASK_KAMARO") return RI_MASK_KAMARO;
    if (symbol == "RI_MASK_KEATON") return RI_MASK_KEATON;
    if (symbol == "RI_MASK_POSTMAN") return RI_MASK_POSTMAN;
    if (symbol == "RI_MASK_ROMANI") return RI_MASK_ROMANI;
    if (symbol == "RI_MASK_SCENTS") return RI_MASK_SCENTS;
    if (symbol == "RI_MASK_STONE") return RI_MASK_STONE;
    if (symbol == "RI_MASK_TRUTH") return RI_MASK_TRUTH;
    if (symbol == "RI_MASK_ZORA") return RI_MASK_ZORA;
    return std::nullopt;
}

[[nodiscard]] std::optional<int> DungeonItemFromSymbol(std::string_view symbol) {
    if (symbol == "DUNGEON_BOSS_KEY") return DUNGEON_BOSS_KEY;
    if (symbol == "DUNGEON_COMPASS") return DUNGEON_COMPASS;
    if (symbol == "DUNGEON_MAP") return DUNGEON_MAP;
    return std::nullopt;
}

[[nodiscard]] std::optional<int> DungeonSceneFromSymbol(std::string_view symbol) {
    if (symbol == "DUNGEON_SCENE_INDEX_WOODFALL_TEMPLE") return DUNGEON_SCENE_INDEX_WOODFALL_TEMPLE;
    if (symbol == "DUNGEON_SCENE_INDEX_SNOWHEAD_TEMPLE") return DUNGEON_SCENE_INDEX_SNOWHEAD_TEMPLE;
    if (symbol == "DUNGEON_SCENE_INDEX_GREAT_BAY_TEMPLE") return DUNGEON_SCENE_INDEX_GREAT_BAY_TEMPLE;
    if (symbol == "DUNGEON_SCENE_INDEX_STONE_TOWER_TEMPLE") return DUNGEON_SCENE_INDEX_STONE_TOWER_TEMPLE;
    return std::nullopt;
}

[[nodiscard]] std::optional<int> QuestFromSymbol(std::string_view symbol) {
    if (symbol == "QUEST_SONG_SONATA") return QUEST_SONG_SONATA;
    if (symbol == "QUEST_SONG_LULLABY") return QUEST_SONG_LULLABY;
    if (symbol == "QUEST_SONG_BOSSA_NOVA") return QUEST_SONG_BOSSA_NOVA;
    if (symbol == "QUEST_SONG_ELEGY") return QUEST_SONG_ELEGY;
    if (symbol == "QUEST_SONG_OATH") return QUEST_SONG_OATH;
    if (symbol == "QUEST_SONG_TIME") return QUEST_SONG_TIME;
    if (symbol == "QUEST_SONG_HEALING") return QUEST_SONG_HEALING;
    if (symbol == "QUEST_SONG_EPONA") return QUEST_SONG_EPONA;
    if (symbol == "QUEST_SONG_SOARING") return QUEST_SONG_SOARING;
    if (symbol == "QUEST_SONG_STORMS") return QUEST_SONG_STORMS;
    if (symbol == "QUEST_SONG_SUN") return QUEST_SONG_SUN;
    return std::nullopt;
}

// Traps (MM_TRAP_*): OoTMM trap items hit the player instead of granting. Enqueued as GIEventTrap for
// safe-state deferral (matches ootmm_core Play_UpdateTraps); reaction types 3=freeze/4=shock/0=normal/1=knockback per traps.c. Silent like OoTMM.
enum MmTrapType {
    MM_TRAP_T_ICE = 0,
    MM_TRAP_T_FIRE,
    MM_TRAP_T_SHOCK,
    MM_TRAP_T_DRAIN,
    MM_TRAP_T_ANTI_MAGIC,
    MM_TRAP_T_KNOCKBACK,
    MM_TRAP_T_RUPOOR,
};

[[nodiscard]] int MmTrapTypeForId(const std::string& id) {
    // OoTMM traps are cross-game OOT_TRAP_* items (no MM_TRAP_*); effect is game-local (applied to MM's player).
    static const std::unordered_map<std::string, int> kTrapIds = {
        { "OOT_TRAP_ICE", MM_TRAP_T_ICE },           { "OOT_TRAP_FIRE", MM_TRAP_T_FIRE },
        { "OOT_TRAP_SHOCK", MM_TRAP_T_SHOCK },       { "OOT_TRAP_DRAIN", MM_TRAP_T_DRAIN },
        { "OOT_TRAP_ANTI_MAGIC", MM_TRAP_T_ANTI_MAGIC }, { "OOT_TRAP_KNOCKBACK", MM_TRAP_T_KNOCKBACK },
        { "OOT_TRAP_RUPOOR", MM_TRAP_T_RUPOOR },
    };
    const auto it = kTrapIds.find(id);
    return it != kTrapIds.end() ? it->second : -1;
}

void EnqueueMmTrap(int type) {
    GameInteractor::Instance->events.emplace_back(GIEventTrap{ .action = [type]() {
        if (gPlayState == nullptr) {
            return;
        }
        Player* player = GET_PLAYER(gPlayState);
        if (player == nullptr) {
            return;
        }
        switch (type) {
            case MM_TRAP_T_ICE:
                player->actor.colChkInfo.damage = 0;
                func_80833B18(gPlayState, player, 3, 0.0f, 0.0f, 0, 20);
                break;
            case MM_TRAP_T_FIRE:
                // Goron form is fire/lava immune (matches ootmm_core's Player_IsGoronOrGoronTunic guard).
                if (player->transformation == PLAYER_FORM_GORON) {
                    break;
                }
                for (int i = 0; i < 18; i++) {
                    player->bodyFlameTimers[i] = static_cast<u8>(Rand_S16Offset(0, 200));
                }
                player->bodyIsBurning = true;
                player->actor.colChkInfo.damage = 0;
                func_80833B18(gPlayState, player, 0, 0.0f, 0.0f, 0, 20);
                break;
            case MM_TRAP_T_SHOCK:
                player->actor.colChkInfo.damage = 0;
                func_80833B18(gPlayState, player, 4, 0.0f, 0.0f, 0, 20);
                break;
            case MM_TRAP_T_DRAIN:
                gSaveContext.save.saveInfo.playerData.health = 1;
                player->actor.colChkInfo.damage = 0;
                func_80833B18(gPlayState, player, 0, 0.0f, 0.0f, 0, 20);
                break;
            case MM_TRAP_T_ANTI_MAGIC:
                gSaveContext.save.saveInfo.playerData.magic = 0;
                CLEAR_WEEKEVENTREG(WEEKEVENTREG_DRANK_CHATEAU_ROMANI); // revoke Chateau Romani's infinite magic
                player->actor.colChkInfo.damage = 0;
                func_80833B18(gPlayState, player, 0, 0.0f, 0.0f, 0, 20);
                break;
            case MM_TRAP_T_KNOCKBACK:
                player->actor.colChkInfo.damage = 0;
                func_80833B18(gPlayState, player, 1, Rand_ZeroFloat(20.0f), Rand_ZeroFloat(15.0f),
                              static_cast<s16>(Rand_Next() & 0xffff), 20);
                break;
            case MM_TRAP_T_RUPOOR:
                Rupees_ChangeBy(-10);
                break;
            default:
                break;
        }
    } });
}

void ApplyNativeAction(const NativeGrantAction& action) {
    switch (action.kind) {
        case NativeGrantActionKind::GiveRawItem:
            if (const std::optional<int> item = ItemFromSymbol(action.primarySymbol)) {
                Item_Give(gPlayState, static_cast<u8>(*item));
            }
            break;
        case NativeGrantActionKind::GiveRandomizerItem:
            if (const std::optional<RandoItemId> item = RandoItemFromSymbol(action.primarySymbol)) {
                Rando::GiveItem(*item);
            }
            break;
        case NativeGrantActionKind::ChangeRupees:
            Rupees_ChangeBy(static_cast<s16>(action.amount));
            break;
        case NativeGrantActionKind::ChangeAmmo:
            if (const std::optional<int> item = ItemFromSymbol(action.primarySymbol)) {
                Inventory_ChangeAmmo(static_cast<s16>(*item), static_cast<s16>(action.amount));
            }
            break;
        case NativeGrantActionKind::ChangeHealth:
            Health_ChangeBy(gPlayState, static_cast<s16>(action.amount));
            break;
        case NativeGrantActionKind::AddHealthCapacity:
            gSaveContext.save.saveInfo.playerData.healthCapacity += static_cast<u16>(action.amount);
            gSaveContext.save.saveInfo.playerData.health += static_cast<s16>(action.amount);
            break;
        case NativeGrantActionKind::AddMagic:
            Magic_Add(gPlayState, static_cast<s16>(action.amount));
            break;
        case NativeGrantActionKind::AddToken:
            SET_QUEST_ITEM(QUEST_SKULL_TOKEN);
            break;
        case NativeGrantActionKind::SetDungeonItem: {
            const std::optional<int> dungeonItem = DungeonItemFromSymbol(action.primarySymbol);
            const std::optional<int> scene = DungeonSceneFromSymbol(action.secondarySymbol);
            if (dungeonItem.has_value() && scene.has_value()) {
                SET_DUNGEON_ITEM(*dungeonItem, *scene);
            }
            break;
        }
        case NativeGrantActionKind::AddDungeonKey:
            if (const std::optional<int> scene = DungeonSceneFromSymbol(action.primarySymbol)) {
                DUNGEON_KEY_COUNT(*scene) += static_cast<s8>(action.amount);
            }
            break;
        case NativeGrantActionKind::SetQuestFlag:
            if (const std::optional<int> quest = QuestFromSymbol(action.primarySymbol)) {
                SET_QUEST_ITEM(*quest);
            }
            break;
        case NativeGrantActionKind::ActivateOwl:
            break;
    }
}

} // namespace

// Defined in Ootmm2s2hRandoSync.cpp: full OoTMM MM item id -> 2S2H RandoItemId map.
std::optional<RandoItemId> MmItemIdToRI(const std::string& itemId);

namespace {

// og OoTMM Item_Decoy port: presents items not arriving via a native check pickup — junk plays the
// pickup jingle only, anything bigger opens the freezing get-item prompt (og ItemDecoy_HandlerImportantItem).
struct PendingDecoy {
    std::string message; // empty = junk (sound + overhead flash only)
    std::string itemId;  // drives the overhead model (foreign draw for OoT items)
};
// Each queued decoy is keyed by a sequence id in the event param (CUSTOM_ITEM_PARAM) so concurrent decoy
// actors each draw their own item; shared front-of-queue globals rendered every live decoy as the same model (the "stacked garbled model" bug).
std::map<int16_t, PendingDecoy> gDecoysById;
int16_t gNextDecoyId = 0;

const PendingDecoy* DecoyById(int16_t id) {
    const auto it = gDecoysById.find(id);
    return it != gDecoysById.end() ? &it->second : nullptr;
}

void DecoyDraw(Actor* actor, PlayState* play) {
    const PendingDecoy* decoy = DecoyById(static_cast<int16_t>(CUSTOM_ITEM_PARAM));
    // og: the Nothing item has no model (DRAWGI_NONE); previously fell through to the junk stand-in (the "green rupee" bug).
    if (decoy != nullptr && decoy->itemId == "NOTHING") {
        return;
    }
    // og Item_Decoy draws at ABSOLUTE 0.35; normalize by the live actor scale (mirror of the CheckQueue showcase).
    if (actor->scale.x > 0.0001f) {
        const float s = 0.35f / actor->scale.x;
        Matrix_Scale(s, s, s, MTXMODE_APPLY);
    }
    if (decoy != nullptr && !decoy->itemId.empty()) {
        // Share the ground draw's resolution order: exact native MM art, ported foreign model, then OOT_-normalized SHARED_.
        if (const std::optional<RandoItemId> exact = OotmmExactDrawRI(decoy->itemId)) {
            Rando::DrawItem(*exact, RC_UNKNOWN, actor);
            return;
        }
        if (Ootmm2s2hDrawForeignModelById(play, decoy->itemId.c_str())) {
            return;
        }
        if (decoy->itemId.rfind("SHARED_", 0) == 0 &&
            Ootmm2s2hDrawForeignModelById(play, ("OOT_" + decoy->itemId.substr(7)).c_str())) {
            return;
        }
    }
    Rando::DrawItem(RI_JUNK, RC_UNKNOWN, actor);
}

void DecoyGive(Actor* actor, PlayState* play) {
    (void)play;
    const PendingDecoy* decoy = DecoyById(static_cast<int16_t>(CUSTOM_ITEM_PARAM));
    if (decoy == nullptr) {
        return;
    }
    if (decoy->message.empty()) {
        Audio_PlaySfx(NA_SE_SY_GET_ITEM);
    } else if (CUSTOM_ITEM_FLAGS & CustomItem::GIVE_ITEM_CUTSCENE) {
        // og comboPlayItemFanfare: every announced pickup gets its jingle, including other-player/other-game items.
        Audio_PlayFanfare(NA_BGM_GET_ITEM);
        CustomMessage::Entry entry = { .textboxType = 2, .msg = decoy->message };
        CustomMessage::SetActiveCustomMessage(entry.msg, entry);
    } else {
        Audio_PlaySfx(NA_SE_SY_GET_ITEM);
        CustomMessage::Entry entry = { .textboxType = 2, .msg = decoy->message };
        CustomMessage::StartTextbox(entry.msg + "\x1C\x02\x10", entry);
    }
}

// message empty = junk presentation (fanfare + overhead flash, no prompt, no freeze).
void EnqueueDecoy(std::string message, std::string itemId) {
    if (gPlayState == nullptr) {
        return; // boot-time grant (no play state to present in); the item itself still applied
    }
    const bool junk = message.empty();
    const int16_t id = gNextDecoyId++;
    gDecoysById[id] = PendingDecoy{ std::move(message), std::move(itemId) };
    // Keep the registry bounded: entries this old have long finished presenting.
    gDecoysById.erase(static_cast<int16_t>(id - 128));
    GameInteractor::Instance->events.emplace_back(GIEventGiveItem{
        .showGetItemCutscene = !junk,
        .param = id,
        .giveItem = DecoyGive,
        .drawItem = DecoyDraw,
    });
}

} // namespace

// Announce a pickup for checks collected outside the native check flow (xflag collectibles); items routed
// to the other game/player never reach ApplyGrant, so without this the pickup is silent. Mirrors the OoT side's OotmmEnqueueForeignItemPrompt.
void Ootmm2s2hAnnounceForeignPickup(const char* checkId) {
    if (checkId == nullptr) {
        return;
    }
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    const ootmm::ItemPlacement* p = seed != nullptr ? seed->FindPlacement(Game::Mm, checkId) : nullptr;
    if (p == nullptr) {
        return;
    }
    const bool otherPlayer = p->ownerPlayer != seed->playerId && p->ownerPlayer != 0;
    // Concrete item game by id prefix (mirror of ootmm_core ConcreteItemGame): SHARED_* resolve in the
    // active game, only OOT_-prefixed leave for the other game; OOT_TRAP_* are game-local and fire here.
    std::optional<Game> itemGame;
    if (p->item.id.rfind("MM_", 0) == 0) {
        itemGame = Game::Mm;
    } else if (p->item.id.rfind("OOT_", 0) == 0 && p->item.id.rfind("OOT_TRAP_", 0) != 0) {
        itemGame = Game::Oot;
    }
    const bool crossGame = itemGame.has_value() && *itemGame != Game::Mm;
    if (!otherPlayer && !crossGame) {
        return; // delivered locally in MM — ApplyGrant's own presentation covers it
    }
    if (OotmmIsFastBuyItemId(p->item.id)) {
        // og: another player's junk still gets junk feedback (jingle + overhead flash, empty-message decoy), no textbox.
        EnqueueDecoy(std::string(), p->item.id);
        return;
    }
    std::string name = !p->item.name.empty() ? p->item.name : p->item.id;
    // og foreign display: progressives show the BASE tier name, never the seed's generic label.
    {
        const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
        if (seed != nullptr) {
            const std::string baseName =
                ootmm::ProgressiveTierName(*seed, itemGame.value_or(Game::Mm), p->item.id, 0);
            if (!baseName.empty()) {
                name = baseName;
            }
        }
    }
    const char* gameName = itemGame.has_value() ? (*itemGame == Game::Oot ? "Ocarina of Time" : "Majora's Mask")
                                                : nullptr;
    std::string dest;
    if (otherPlayer) {
        dest = "%bPlayer " + std::to_string(p->ownerPlayer) + "%w";
        dest += gameName != nullptr ? (std::string("'s ") + gameName) : "'s world";
    } else {
        dest = gameName != nullptr ? gameName : "Ocarina of Time";
    }
    EnqueueDecoy("You found %g" + name + "%w!\x11It was sent to %r" + dest + "%w.", p->item.id);
}

Game TwoS2HGrantOperationAdapter::ActiveGame() const {
    return Game::Mm;
}

void TwoS2HGrantOperationAdapter::ApplyGrant(const ResolvedGrant& grant) {
    // A grant can complete a cross-game count condition (e.g. custom moon gate); re-evaluate so the gate opens without a reload.
    Ootmm2s2hEvaluateMoonCondition();

    // Multiworld attribution: an item received from another player names its sender in the pickup textbox.
    std::string fromSuffix;
    {
        const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
        if (grant.delivery.fromRemote && grant.delivery.sourcePlayer != 0 && seed != nullptr &&
            grant.delivery.sourcePlayer != seed->playerId) {
            fromSuffix = "%w from %bPlayer " + std::to_string(grant.delivery.sourcePlayer);
        }
    }

    // Presentation policy (og Item_Decoy): already-announced check pickups and starting items apply
    // silently; everything else presents through the decoy (junk = jingle, bigger = freezing prompt).
    const bool presentedByCheck =
        !grant.delivery.fromRemote && OotmmConsumeCheckPresented(grant.delivery.sourceCheckId);
    const bool startingItem = grant.delivery.sourceCheckId == "starting";
    const bool silent = presentedByCheck || startingItem || OotmmConsumeSilentReplayGrant();
    std::string itemName =
        !grant.delivery.item.name.empty() ? grant.delivery.item.name : grant.operation.itemId;
    // og Item_Progressive naming: announce the tier this grant unlocks; PortBridge grants before RecordGrant, so the prior count IS the tier.
    {
        const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
        if (seed != nullptr) {
            const std::string tierName = ootmm::ProgressiveTierName(
                *seed, ootmm::Game::Mm, grant.operation.itemId, rt->CountGrantedItemId(grant.operation.itemId));
            if (!tierName.empty()) {
                itemName = tierName;
            }
        }
    }
    const auto present = [&](const std::string& message) {
        if (!silent) {
            EnqueueDecoy(message, grant.operation.itemId);
        }
    };
    const bool fastBuy = OotmmIsFastBuyItemId(grant.operation.itemId) && fromSuffix.empty();

    // OoTMM soul items have no native MM item; grant them as owned souls that gate actor spawns.
    Ootmm_GrantSoulMm(grant.operation.itemId.c_str());
    Ootmm_GrantOcarinaButtonMm(grant.operation.itemId.c_str());

    // Souls and ocarina buttons are fully granted above; announce and return so they don't fall through the item map silently.
    if (grant.operation.itemId.rfind("MM_SOUL_", 0) == 0 || grant.operation.itemId.rfind("OOT_SOUL_", 0) == 0 ||
        grant.operation.itemId.rfind("MM_BUTTON_", 0) == 0 || grant.operation.itemId.rfind("OOT_BUTTON_", 0) == 0) {
        present("You got %g" + itemName + fromSuffix + "%w!");
        return;
    }

    // Clock items (MM_CLOCK / MM_CLOCK1..6): ownership lives in the runtime ledger, so the grant is just
    // feedback + cache refresh. og progressiveClock resolves the prompt to the half-day unlocked, not the generic name.
    if (grant.operation.itemId.rfind("MM_CLOCK", 0) == 0) {
        InvalidateClockOwnership();
        std::string clockName = itemName;
        if (const std::string resolved = ResolveGrantedClockName(grant.operation.itemId); !resolved.empty()) {
            clockName = resolved;
        }
        present("You got %g" + clockName + fromSuffix + "%w! Time now flows through it.");
        return;
    }

    // (Shared hookshot tier naming is covered by the ProgressiveTierName resolution above.)

    // Traps apply an effect instead of an item: enqueue on the safe-state queue and return (must not fall through to item-give).
    if (const int trap = MmTrapTypeForId(grant.operation.itemId); trap >= 0) {
        present("You got %r" + itemName + fromSuffix + "%w!");
        EnqueueMmTrap(trap);
        return;
    }

    // The intentional NOTHING item gives nothing; announce it so an empty check reads as deliberate (og parity).
    if (grant.operation.itemId == "NOTHING") {
        present("You found %bnothing%w!");
        return;
    }

    // og container gates (item_add.c addBombsRawMm / bombchu.c): ammo is voided without its container
    // (native Item_Give would fill the slot unclamped). Bombchus follow the seed's bombchuBehaviorMm; a gated pack still presents.
    {
        const std::string& iid = grant.operation.itemId;
        const bool bombPack = iid == "MM_BOMB" || iid.rfind("MM_BOMBS_", 0) == 0;
        const bool chuPack = (iid == "MM_BOMBCHU" || iid.rfind("MM_BOMBCHU_", 0) == 0) && iid != "MM_BOMBCHU_BAG";
        bool blocked = false;
        if (bombPack && CUR_CAPACITY(UPG_BOMB_BAG) == 0) {
            blocked = true;
        } else if (chuPack) {
            const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
            const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
            const std::string behavior =
                seed != nullptr ? seed->GetStringSetting("bombchuBehaviorMm", "free") : "free";
            if (behavior == "bombBag") {
                blocked = CUR_CAPACITY(UPG_BOMB_BAG) == 0;
            } else if (behavior == "bagFirst" || behavior == "bagSeparate") {
                blocked = rt == nullptr || (rt->CountGrantedItemId("MM_BOMBCHU_BAG") == 0 &&
                                            rt->CountGrantedItemId("SHARED_BOMBCHU_BAG") == 0);
            }
        }
        if (blocked) {
            present(fastBuy ? std::string() : "You got %g" + itemName + fromSuffix + "%w!");
            return;
        }
    }

    // og addItemBottleNewMm (item_add.c:956): grant a NEW bottle already holding the content; full slots fall through to RI_BOTTLE_EMPTY.
    u8 bottleContent = ITEM_NONE;
    if (grant.operation.itemId == "MM_BOTTLE_FAIRY") {
        bottleContent = ITEM_FAIRY;
    } else if (grant.operation.itemId == "MM_BOTTLE_BIG_POE") {
        bottleContent = ITEM_BIG_POE;
    } else if (grant.operation.itemId == "MM_BOTTLE_POTION_BLUE") {
        bottleContent = ITEM_POTION_BLUE;
    } else if (grant.operation.itemId == "MM_BOTTLE_POE") {
        bottleContent = ITEM_POE;
    } else if (grant.operation.itemId == "MM_BOTTLE_POTION_GREEN") {
        bottleContent = ITEM_POTION_GREEN;
    }
    // og-custom contents MM has no item for (blue fire / Ruto's letter) deliver as an empty bottle via the map below.
    if (bottleContent != ITEM_NONE) {
        for (s32 slot = SLOT_BOTTLE_1; slot <= SLOT_BOTTLE_6; ++slot) {
            if (gSaveContext.save.saveInfo.inventory.items[slot] == ITEM_NONE) {
                gSaveContext.save.saveInfo.inventory.items[slot] = bottleContent;
                present(fastBuy ? std::string() : "You got %g" + itemName + fromSuffix + "%w!");
                return;
            }
        }
        // No empty slot: fall through and grant a plain empty bottle (RI_BOTTLE_EMPTY below).
    }

    // og addItemBottleRefillMm (item_add.c:973): fill the first owned EMPTY bottle, else void (never creates a bottle).
    {
        u8 refillContent = ITEM_NONE;
        const std::string& iid = grant.operation.itemId;
        if (iid == "MM_BUGS") {
            refillContent = ITEM_BUG;
        } else if (iid == "MM_MILK") {
            // og MM_MILK is refill-only junk; must NOT fall through to the map's RI_BOTTLE_MILK (grants a NEW bottle).
            refillContent = ITEM_MILK_BOTTLE;
        } else if (iid == "MM_GOLD_DUST") {
            refillContent = ITEM_GOLD_DUST; // og MM_GOLD_DUST: refill-only (bottled gold dust is the MAJOR variant)
        } else if (iid == "MM_WEIRD_MUSHROOM") {
            refillContent = ITEM_MUSHROOM; // og MM_WEIRD_MUSHROOM: refill-only
        } else if (iid == "MM_SEAHORSE2") {
            refillContent = ITEM_SEAHORSE; // og MM_SEAHORSE2: refill-only
        } else if (iid == "MM_FISH") {
            refillContent = ITEM_FISH;
        } else if (iid == "MM_POE") {
            refillContent = ITEM_POE;
        } else if (iid == "MM_BIG_POE") {
            refillContent = ITEM_BIG_POE;
        } else if (iid == "MM_BLUE_FIRE") {
            // og custom blue-fire content: 2s2h has none, bottle spring water instead.
            refillContent = ITEM_SPRING_WATER;
        }
        if (refillContent != ITEM_NONE) {
            for (s32 slot = SLOT_BOTTLE_1; slot <= SLOT_BOTTLE_6; ++slot) {
                if (gSaveContext.save.saveInfo.inventory.items[slot] == ITEM_BOTTLE) {
                    gSaveContext.save.saveInfo.inventory.items[slot] = refillContent;
                    break;
                }
            }
            present(fastBuy ? std::string() : "You got %g" + itemName + fromSuffix + "%w!");
            return;
        }
    }

    // og addItemBigFairyMm: a loose Big Fairy heals 8 hearts and restores 0x60 magic.
    if (grant.operation.itemId == "MM_FAIRY_BIG") {
        gSaveContext.save.saveInfo.playerData.health = static_cast<s16>(
            std::min<int>(gSaveContext.save.saveInfo.playerData.health + 8 * 0x10,
                          gSaveContext.save.saveInfo.playerData.healthCapacity));
        if (gSaveContext.save.saveInfo.playerData.isMagicAcquired && gPlayState != nullptr) {
            Magic_Add(gPlayState, 0x60);
        }
        present(fastBuy ? std::string() : "You got %g" + itemName + fromSuffix + "%w!");
        return;
    }

    // og cross-content MM upgrades (progressive.c:188-307 + item_add.c): tiers persist via MM's unused UPG_* fields + the granted ledger.
    {
        const std::string& iid = grant.operation.itemId;
        const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
        bool handled = false;
        if (iid == "MM_STRENGTH") {
            // Goron Bracelet -> Silver Gauntlets -> Golden Gauntlets (og progressiveStrengthMm).
            const uint32_t cur = CUR_UPG_VALUE(UPG_STRENGTH);
            if (cur < 3) {
                Inventory_ChangeUpgrade(UPG_STRENGTH, cur + 1);
            }
            handled = true;
        } else if (iid == "MM_SCALE") {
            // og progressiveDiveMm: the bronze rung (bronzeScale only) has no upgrade write; without it the first copy is Silver.
            const bool bronzeRung = seed != nullptr && seed->GetBoolSetting("bronzeScale", false);
            std::size_t n = rt != nullptr
                                ? rt->CountGrantedItemId("MM_SCALE") + rt->CountGrantedItemId("SHARED_SCALE")
                                : 0;
            if (!bronzeRung) {
                ++n;
            }
            if (n >= 1) {
                const uint32_t tier = n >= 2 ? 2u : 1u;
                if (CUR_UPG_VALUE(UPG_SCALE) < tier) {
                    Inventory_ChangeUpgrade(UPG_SCALE, tier);
                }
            }
            handled = true;
        } else if (iid == "MM_NUT_UPGRADE") {
            // og progressiveUpgradeNutMm: capacity tier 2 then 3.
            Inventory_ChangeUpgrade(UPG_DEKU_NUTS, CUR_UPG_VALUE(UPG_DEKU_NUTS) < 2 ? 2 : 3);
            handled = true;
        } else if (iid == "MM_STICK_UPGRADE") {
            // og progressiveUpgradeStickMm: capacity tier 2 then 3.
            Inventory_ChangeUpgrade(UPG_DEKU_STICKS, CUR_UPG_VALUE(UPG_DEKU_STICKS) < 2 ? 2 : 3);
            handled = true;
        } else if (iid == "MM_BOMBCHU_BAG") {
            // og bombchu.c: bag ownership makes bombchus carryable; register the inventory item.
            INV_CONTENT(ITEM_BOMBCHU) = ITEM_BOMBCHU;
            handled = true;
        } else if (iid == "MM_SHIELD") {
            // og progressiveShieldMm: (Deku ->) Hero -> Mirror; Hero's Shield stands in for the missing Deku rung.
            const bool dekuRung = seed != nullptr && (seed->GetBoolSetting("dekuShieldMm", false) ||
                                                      seed->GetBoolSetting("sharedShields", false));
            std::size_t n = rt != nullptr
                                ? rt->CountGrantedItemId("MM_SHIELD") + rt->CountGrantedItemId("SHARED_SHIELD")
                                : 0;
            if (!dekuRung) {
                ++n;
            }
            Rando::GiveItem(n >= 2 ? RI_SHIELD_MIRROR : RI_SHIELD_HERO);
            handled = true;
        } else if (iid == "MM_SHIELD_DEKU") {
            // Standalone Deku Shield (dekuShieldMm): no native MM equivalent; deliver the Hero's Shield.
            Rando::GiveItem(RI_SHIELD_HERO);
            handled = true;
        } else if (iid.rfind("MM_KEY_RING_", 0) == 0 || iid == "MM_SKELETON_KEY") {
            // og addItemKeyRingMm/addItemSkeletonKeyMm: grant the dungeon's WHOLE key set (skeleton key: all dungeons).
            struct Ring {
                const char* suffix;
                RandoItemId key;
                int count;
            };
            static constexpr Ring kRings[] = {
                { "WF", RI_WOODFALL_SMALL_KEY, 1 },
                { "SH", RI_SNOWHEAD_SMALL_KEY, 3 },
                { "GB", RI_GREAT_BAY_SMALL_KEY, 1 },
                { "ST", RI_STONE_TOWER_SMALL_KEY, 4 },
            };
            for (const Ring& ring : kRings) {
                if (iid == "MM_SKELETON_KEY" || iid == std::string("MM_KEY_RING_") + ring.suffix) {
                    for (int i = 0; i < ring.count; ++i) {
                        Rando::GiveItem(ring.key);
                    }
                }
            }
            handled = true;
        } else if (iid == "MM_TRANSCENDENT_FAIRY") {
            // og addItemTranscendentFairy: heal 20 hearts, town fairy, max all four dungeons' stray fairies.
            gSaveContext.save.saveInfo.playerData.health = static_cast<s16>(
                std::min<int>(gSaveContext.save.saveInfo.playerData.health + 20 * 0x10,
                              gSaveContext.save.saveInfo.playerData.healthCapacity));
            for (int i = 0; i < 4; ++i) {
                gSaveContext.save.saveInfo.inventory.strayFairies[i] = 15;
            }
            Rando::GiveItem(RI_CLOCK_TOWN_STRAY_FAIRY);
            handled = true;
        } else if (iid == "MM_PLATINUM_TOKEN") {
            // og addItemGsTokenPlatinumMm: max both spider houses (30 swamp / 30 ocean).
            gSaveContext.save.saveInfo.skullTokenCount = (30u << 0x10) | 30u;
            SET_QUEST_ITEM(QUEST_QUIVER); // token-count display flag (see z_parameter.c note)
            handled = true;
        } else if (iid == "MM_SWORD" && seed != nullptr &&
                   seed->GetStringSetting("progressiveGFS", "separate") == "progressive" &&
                   GET_CUR_EQUIP_VALUE(EQUIP_TYPE_SWORD) == EQUIP_VALUE_SWORD_GILDED) {
            // og progressiveSwordMm: with progressiveGFS='progressive' the 4th sword tier is the Great Fairy Sword.
            Rando::GiveItem(RI_GREAT_FAIRY_SWORD);
            handled = true;
        }
        if (handled) {
            present(fastBuy ? std::string() : "You got %g" + itemName + fromSuffix + "%w!");
            return;
        }
    }

    // Deliver MM items through 2S2H's native randomizer give using the full item map (not just
    // RandoItemFromSymbol). Rando::GiveItem applies silently; presentation follows og's decoy rules.
    if (const std::optional<RandoItemId> ri = MmItemIdToRI(grant.operation.itemId)) {
        Rando::GiveItem(*ri);
        present(fastBuy ? std::string() : "You got %g" + itemName + fromSuffix + "%w!");
        return;
    }

    if (const std::optional<NativeGrantAction> action = ResolveNativeGrantAction(grant, NativePort::TwoShip2Harkinian)) {
        ApplyNativeAction(*action);
        present(fastBuy ? std::string() : "You got %g" + itemName + fromSuffix + "%w!");
        return;
    }

    // No native MM delivery path. Souls/buttons handled above; anything else is an OoTMM cross-content item
    // (OoT spells/tunics/etc.) with no native equivalent. Count + warn — the verify self-test fails on any non-zero count.
    const std::string& id = grant.operation.itemId;
    if (id.rfind("MM_SOUL", 0) != 0 && id.rfind("MM_BUTTON", 0) != 0) {
        Ootmm_SelftestNoteDeliveryFailure(id.c_str());
    }
}

// --- Delivery-failure accounting (verify self-test) -----------------------------------------
static int32_t gOotmmDeliveryFailuresMm = 0;

extern "C" void Ootmm_SelftestNoteDeliveryFailure(const char* itemId) {
    ++gOotmmDeliveryFailuresMm;
    SPDLOG_WARN("[OoTMM] DELIVERY FAILURE #{}: item '{}' reached a terminal no-delivery branch",
                gOotmmDeliveryFailuresMm, itemId != nullptr ? itemId : "<null>");
}

extern "C" int32_t Ootmm_SelftestDeliveryFailures(void) {
    return gOotmmDeliveryFailuresMm;
}

} // namespace ootmm::twos2h
