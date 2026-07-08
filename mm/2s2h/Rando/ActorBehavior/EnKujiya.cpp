#include "ActorBehavior.h"
#include <libultraship/bridge/consolevariablebridge.h>
#include "2s2h/CustomMessage/CustomMessage.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hGrantAdapter.h"

extern "C" {
#include "variables.h"
#include "src/overlays/actors/ovl_En_Kujiya/z_en_kujiya.h"
void EnKujiya_Wait(EnKujiya* enKujiya, PlayState* play);
}

// og has THREE per-night lottery checks (pool_mm.csv LOTTERY_NIGHT_*) vs 2s2h's single RC — under OoTMM, key win and prize name on the current night.
static const char* LotteryNightCheckId() {
    // CURRENT_DAY is 1..3.
    switch (CURRENT_DAY) {
        case 1:
            return "MM_LOTTERY_PRIZE_NIGHT_1";
        case 2:
            return "MM_LOTTERY_PRIZE_NIGHT_2";
        default:
            return "MM_LOTTERY_PRIZE_NIGHT_3";
    }
}

// Advertised prize name: current night's OoTMM placement (cloak-aware), else the native single-check name.
static std::string LotteryPrizeName() {
    if (ootmm::twos2h::HasPcSeed()) {
        if (const char* name = ootmm::twos2h::OotmmCheckItemNameById(LotteryNightCheckId())) {
            return name;
        }
    }
    RandoItemId randoItemId = RANDO_SAVE_CHECKS[RC_CLOCK_TOWN_WEST_LOTTERY].randoItemId;
    return Rando::StaticData::GetItemName(randoItemId, true, RC_CLOCK_TOWN_WEST_LOTTERY);
}

void Rando::ActorBehavior::InitEnKujiyaBehavior() {
    COND_VB_SHOULD(VB_GIVE_LOTTERY_WINNINGS, IS_RANDO, {
        EnKujiya* refActor = va_arg(args, EnKujiya*);

        if (ootmm::twos2h::HasPcSeed()) {
            // Announce covers cross-game/other-player prizes that never reach the grant adapter.
            const char* checkId = LotteryNightCheckId();
            ootmm::twos2h::Ootmm2s2hAnnounceForeignPickup(checkId);
            ootmm::twos2h::NotifyCheckCollected(checkId);
        } else {
            RANDO_SAVE_CHECKS[RC_CLOCK_TOWN_WEST_LOTTERY].eligible = true;
        }
        refActor->actionFunc = EnKujiya_Wait;
        *should = false;
    });

    COND_ID_HOOK(OnOpenText, 0x2b5c, IS_RANDO, [](u16* textId, bool* loadFromMessageTable) {
        auto entry = CustomMessage::LoadVanillaMessageTableEntry(*textId);
        entry.msg = "Step right up! For a measly %p10 Rupees%w, your dreams could come true!\x11\x13\x12";
        entry.msg += "Guess all three numbers to win %p{{itemName}}%w!\x19";
        CustomMessage::Replace(&entry.msg, "{{itemName}}", LotteryPrizeName());

        CustomMessage::LoadCustomMessageIntoFont(entry);
        *loadFromMessageTable = false;
    });

    COND_ID_HOOK(OnOpenText, 0x2b66, IS_RANDO, [](u16* textId, bool* loadFromMessageTable) {
        auto entry = CustomMessage::LoadVanillaMessageTableEntry(*textId);
        entry.msg = "Congratulations! You win the jackpot: %p{{itemName}}%w!\x19";
        CustomMessage::Replace(&entry.msg, "{{itemName}}", LotteryPrizeName());

        CustomMessage::LoadCustomMessageIntoFont(entry);
        *loadFromMessageTable = false;
    });
}
