#include "MiscBehavior.h"
#include <spdlog/spdlog.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/CustomItem/CustomItem.h"
#include "2s2h/CustomMessage/CustomMessage.h"
#include "2s2h/BenGui/Notification.h"
#include "2s2h/Rando/StaticData/StaticData.h"
#include "2s2h/ShipUtils.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hBoot.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hEntrances.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hGoal.h"
#include "Traps.h"

extern "C" {
#include "variables.h"
#include <functions.h>
extern TexturePtr gItemIcons[131];
extern s16 D_801CFF94[250];
}

// Ootmm2s2hRandoSync.cpp: CAMC-aware representative (incl. trap cloak) for a check's placed
// item — the same resolver the drop model uses, so textbox and ground model agree.
namespace ootmm::twos2h {
RandoItemId OotmmDrawItemForCheck(const std::string& checkId);
}

static bool queued = false;

static void ApplyOotmmEntranceOverride() {
    static constexpr uint32_t kNoOotmmEntranceOverride = 0xFFFFFFFFu;
    static uint32_t lastOotmmEntranceOverrideTo = kNoOotmmEntranceOverride;

    if (gPlayState != nullptr && gPlayState->transitionTrigger == TRANS_TRIGGER_START) {
        const uint32_t nextEntrance = static_cast<uint32_t>(gPlayState->nextEntrance);
        // The transition's OoTMM identity: usually the native entrance, but generic/cow grotto
        // entries and exits carry extended ids the shared 0x1440/0x14A0/respawn machinery hides
        // (see Ootmm2s2hEntrances.cpp).
        const uint32_t sourceId = ootmm::twos2h::ComputeMmExtendedSourceId(gPlayState).value_or(nextEntrance);
        if (sourceId != lastOotmmEntranceOverrideTo && nextEntrance != lastOotmmEntranceOverrideTo) {
            // Cross-game first: a transition into OoT hands off to the coordinator (boots SoH at
            // the target entrance) instead of an MM scene load.
            if (ootmm::twos2h::HandleCrossGameTransition(sourceId)) {
                lastOotmmEntranceOverrideTo = sourceId;
            } else {
                const std::optional<uint32_t> overrideEntrance =
                    ootmm::twos2h::FindMmEntranceOverrideRaw(sourceId);
                if (overrideEntrance.has_value() && *overrideEntrance != sourceId) {
                    const int32_t resolved = ootmm::twos2h::ResolveMmEntrance(*overrideEntrance, gPlayState);
                    gPlayState->nextEntrance = static_cast<uint16_t>(resolved);
                    lastOotmmEntranceOverrideTo = static_cast<uint32_t>(static_cast<uint16_t>(resolved));
                }
            }
        }
    } else {
        lastOotmmEntranceOverrideTo = kNoOotmmEntranceOverride;
    }
}

// This function handles queuing up item gives that the player has been marked as eligible for. If you are looking for
// the behavior of the actual giving itself, the heavy lifting is done by the GameInteractor queue. This function is
// currently called every frame, and loops through the entire list of checks, this works for now but as the check list
// grows we should keep an eye on performance.
//
// Though it seems counter-intuitive, we currently only allow one thing from randommizer to be queued at a time,
// primarily because of the way an item can be converted may change as you queue up multiple items. This is actually
// fine for both the giving/drawing, as we can call ConvertItem() inside the Give/Draw lambda, but the message we
// pass to the queue is static and would need to be updated if we allowed multiple items to be queued at once.
void Rando::MiscBehavior::CheckQueue() {
    const std::string ootmmPacketBridgeInboxPath = CVarGetString("gOotmm.PacketBridgeInboxPath", "");
    const std::string ootmmPacketBridgeOutboxPath = CVarGetString("gOotmm.PacketBridgeOutboxPath", "");
    if (!ootmmPacketBridgeInboxPath.empty() || !ootmmPacketBridgeOutboxPath.empty()) {
        ootmm::twos2h::PumpFilePacketBridge(ootmmPacketBridgeInboxPath, ootmmPacketBridgeOutboxPath);
    }

    ApplyOotmmEntranceOverride();
    // Keep the in-grotto context (respawn[UNK_3] + cow variant) durable across saves made inside
    // a grotto — the exit resolver keys on it (see Ootmm2s2hEntrances.cpp).
    ootmm::twos2h::MaintainMmGrottoContext(gPlayState);

    // og goal=triforce/triforce3 (triggers.c:176-194): credits fire the moment the final piece is owned — no boss required.
    {
        static uint32_t sTriforceThrottle = 0;
        if (++sTriforceThrottle % 20 == 0 && ootmm::twos2h::HasPcSeed()) {
            ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntimeMutable();
            const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
            const std::string goal = seed != nullptr ? seed->GetStringSetting("goal", "both") : "both";
            if ((goal == "triforce" || goal == "triforce3") && !rt->IsItemGranted("goal:triforce_win") &&
                Ootmm_IsGoalCompleteMm() && gPlayState->transitionTrigger == TRANS_TRIGGER_OFF) {
                Player* player = GET_PLAYER(gPlayState);
                if (player != nullptr && !Player_InBlockingCsMode(gPlayState, player)) {
                    rt->MarkItemGranted("goal:triforce_win");
                    GameInteractor_ExecuteOnGameCompletion();
                    GameInteractor::Instance->events.emplace_back(
                        GIEventTransition{ .entrance = ENTRANCE(TERMINA_FIELD, 0),
                                           .cutsceneIndex = 0xFFF7,
                                           .transitionTrigger = TRANS_TRIGGER_START,
                                           .transitionType = TRANS_TYPE_FADE_BLACK });
                }
            }
        }
    }

    if (queued) {
        return;
    }

    // OoTMM grants are one-shot: the pump pops and records the grant even if its textbox is eaten
    // (opened while Link is airborne/mid-animation). Defer until Link is grounded and not already
    // presenting something.
    if (Player* player = GET_PLAYER(gPlayState)) {
        if (!(player->actor.bgCheckFlags & BGCHECKFLAG_GROUND) ||
            (player->stateFlags1 & PLAYER_STATE1_400) || Player_InBlockingCsMode(gPlayState, player)) {
            return;
        }
    }

    ootmm::twos2h::PumpQueuedItems();

    for (auto& [randoCheckId, randoStaticCheck] : Rando::StaticData::Checks) {
        auto randoSaveCheck = RANDO_SAVE_CHECKS[randoCheckId];

        if (randoSaveCheck.eligible) {
            // Eligible native rc with no OoTMM placement = stale remnant defaulting to RI_JUNK ("Junk (5 Deku Sticks)" textbox); skip the native give — OoTMM's own path delivers any real item.
            if (ootmm::twos2h::HasPcSeed() &&
                ootmm::twos2h::OotmmPlacementForRc(randoCheckId) == nullptr) {
                SPDLOG_INFO("[OoTMM] CheckQueue: skip native give for unmapped rc {} (no OoTMM placement).",
                            static_cast<int>(randoCheckId));
                RANDO_SAVE_CHECKS[randoCheckId].eligible = false;
                RANDO_SAVE_CHECKS[randoCheckId].obtained = true;
                continue;
            }

            queued = true;

            // og OoTMM presentation: the real placed item decides treatment — fast-buy junk flashes
            // overhead with the pickup sound; everything else (and items for another player) shows
            // the full freezing prompt.
            bool showGetItemCutscene =
                Rando::StaticData::ShouldShowGetItemCutscene(ConvertItem(randoSaveCheck.randoItemId, randoCheckId));
            if (ootmm::twos2h::HasPcSeed()) {
                if (const ootmm::ItemPlacement* p = ootmm::twos2h::OotmmPlacementForRc(randoCheckId)) {
                    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
                    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
                    const bool outgoing = seed != nullptr && p->ownerPlayer != seed->playerId;
                    showGetItemCutscene = outgoing || !ootmm::twos2h::OotmmIsFastBuyItemId(p->item.id);
                }
            }

            GameInteractor::Instance->events.emplace_back(GIEventGiveItem{
                .showGetItemCutscene = showGetItemCutscene,
                .param = (int16_t)randoCheckId,
                .giveItem =
                    [](Actor* actor, PlayState* play) {
                        auto& randoSaveCheck = RANDO_SAVE_CHECKS[CUSTOM_ITEM_PARAM];
                        RandoItemId randoItemId =
                            Rando::ConvertItem(randoSaveCheck.randoItemId, (RandoCheckId)CUSTOM_ITEM_PARAM);
                        std::string prefix = "You found";
                        std::string message =
                            Rando::StaticData::GetItemName(randoItemId, true, (RandoCheckId)CUSTOM_ITEM_PARAM);

                        if (randoItemId == RI_JUNK) {
                            randoItemId = Rando::CurrentJunkItem((RandoCheckId)CUSTOM_ITEM_PARAM);
                        }
                        if (randoItemId == RI_TRIFORCE_PIECE) {
                            if (gSaveContext.save.shipSaveInfo.rando.foundTriforcePieces + 1 >=
                                RANDO_SAVE_OPTIONS[RO_TRIFORCE_PIECES_REQUIRED]) {
                                prefix = "You";
                                message = "completed the Triforce";
                            }
                            randoItemId = RI_TRIFORCE_PIECE_PREVIOUS;
                        }

                        if (randoItemId == RI_TRAP) {
                            prefix = "";
                            message = GetTrapMessage();
                            // We need to remove the Color Codes if the player is skipping Item Get Cutscenes as the
                            // Notification Emit doesnt support it.
                            if (CVarGetInteger("gEnhancements.Cutscenes.SkipGetItemCutscenes", 0) >= 2) {
                                message = CustomMessage::RemoveColorCodes(message);
                            }
                        }

                        CustomMessage::Entry entry = {
                            .textboxType = 2,
                            .icon = Rando::StaticData::GetIconForZMessage(randoItemId),
                            .msg = (prefix == "" ? "" : prefix + " ") + message + (randoItemId == RI_TRAP ? "" : "!"),
                        };

                        // og OoTMM presentation: announce the real placed item (native message names
                        // the junk placeholder). Fast-buy junk gets no textbox (just the pickup
                        // jingle); items for other players name their recipient.
                        bool ootmmJunk = false;
                        if (ootmm::twos2h::HasPcSeed()) {
                            if (const ootmm::ItemPlacement* p =
                                    ootmm::twos2h::OotmmPlacementForRc((RandoCheckId)CUSTOM_ITEM_PARAM)) {
                                const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
                                const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
                                // ownerPlayer 0 = unowned/self in the seed export — never a real recipient.
                                const bool outgoing =
                                    seed != nullptr && p->ownerPlayer != seed->playerId && p->ownerPlayer != 0;
                                std::string realName = !p->item.name.empty() ? p->item.name : p->item.id;
                                // og cloakTraps: a cloaked trap announces its disguise too (naming
                                // the trap here spoils the cloak). og progressive naming: announce
                                // the level the shared hookshot resolves to, not "Progressive Hookshot".
                                if (p->item.id == "SHARED_HOOKSHOT" && rt != nullptr) {
                                    realName =
                                        rt->CountGrantedItemId("SHARED_HOOKSHOT") == 0 ? "Hookshot" : "Longshot";
                                }
                                if (seed != nullptr && p->item.id.find("_TRAP_") != std::string::npos &&
                                    ootmm::twos2h::OotmmVisualItemId(*p, *seed) != p->item.id) {
                                    const RandoItemId visRi =
                                        ootmm::twos2h::OotmmDrawItemForCheck(p->check.id);
                                    const auto itemIt = Rando::StaticData::Items.find(visRi);
                                    if (itemIt != Rando::StaticData::Items.end() &&
                                        itemIt->second.name != nullptr) {
                                        realName = itemIt->second.name;
                                    }
                                }
                                if (outgoing) {
                                    entry.msg = "You found %g" + realName + "%w for %bPlayer " +
                                                std::to_string(p->ownerPlayer) + "%w!";
                                } else if (ootmm::twos2h::OotmmIsFastBuyItemId(p->item.id)) {
                                    ootmmJunk = true;
                                } else {
                                    entry.msg = "You got %g" + realName + "%w!";
                                }
                                ootmm::twos2h::OotmmMarkCheckPresented(p->check.id);
                            }
                        }

                        if (ootmmJunk) {
                            Audio_PlaySfx(NA_SE_SY_GET_ITEM);
                        } else if (CUSTOM_ITEM_FLAGS & CustomItem::GIVE_ITEM_CUTSCENE) {
                            CustomMessage::SetActiveCustomMessage(entry.msg, entry);
                        } else if (ootmm::twos2h::HasPcSeed()) {
                            // Queue-time og classification already decided this deserves a prompt;
                            // the airborne fallback delivers it as a non-freezing box.
                            CustomMessage::StartTextbox(entry.msg + "\x1C\x02\x10", entry);
                        } else if (Rando::StaticData::ShouldShowGetItemCutscene(randoItemId)) {
                            CustomMessage::StartTextbox(entry.msg + "\x1C\x02\x10", entry);
                        } else {
                            if (Rando::StaticData::Items[randoItemId].randoItemType != RITYPE_JUNK) {
                                Notification::Emit({
                                    .itemIcon = Rando::StaticData::GetIconTexturePath(randoItemId),
                                    .message = prefix,
                                    .suffix = message,
                                });
                            }
                        }
                        // OoTMM combo: the placeholder is junk; ootmm_core delivers the real item via
                        // NotifyRandomizerCheckCollected below. Suppress the native give to avoid double-applying.
                        if (!ootmm::twos2h::HasPcSeed()) {
                            Rando::GiveItem(randoItemId);
                        }
                        randoSaveCheck.cycleObtained = true;
                        randoSaveCheck.obtained = true;
                        randoSaveCheck.eligible = false;
                        ootmm::twos2h::NotifyRandomizerCheckCollected((RandoCheckId)CUSTOM_ITEM_PARAM);
                        queued = false;
                        CUSTOM_ITEM_PARAM = randoItemId;
                    },
                .drawItem =
                    [](Actor* actor, PlayState* play) {
                        RandoItemId randoItemId;

                        // If the item has been given, the CUSTOM_ITEM_PARAM is set to the RI, prior to that it's the RC
                        if (CUSTOM_ITEM_FLAGS & CustomItem::CALLED_ACTION) {
                            if ((RandoItemId)CUSTOM_ITEM_PARAM == RI_TRAP) {
                                randoItemId = RI_MAX_TRAP;
                            } else {
                                randoItemId = (RandoItemId)CUSTOM_ITEM_PARAM;
                            }
                        } else {
                            auto& randoSaveCheck = RANDO_SAVE_CHECKS[CUSTOM_ITEM_PARAM];
                            randoItemId =
                                Rando::ConvertItem(randoSaveCheck.randoItemId, (RandoCheckId)CUSTOM_ITEM_PARAM);
                        }

                        { const float s = actor->scale.x > 0.0001f ? 0.35f / actor->scale.x : 30.0f; Matrix_Scale(s, s, s, MTXMODE_APPLY); }
                        Rando::DrawItem(randoItemId, (RandoCheckId)CUSTOM_ITEM_PARAM, actor);
                    } });
            return;
        }
    }
}

void Rando::MiscBehavior::CheckQueueReset() {
    queued = false;
    GameInteractor::Instance->currentEvent = GIEventNone{};
    GameInteractor::Instance->events.clear();
}
