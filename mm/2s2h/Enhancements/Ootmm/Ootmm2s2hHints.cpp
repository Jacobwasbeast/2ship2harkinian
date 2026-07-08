// og OoTMM hint display for the MM (2S2H) side: gossip stones show their hint from the seed's `hints`
// section (verbatim port of og src/common/hint.c), free on talk like og's EnGs_MessageBox patch.

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/CustomMessage/CustomMessage.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"

#include "ootmm/Hints.hpp"
#include "ootmm/Runtime.hpp"

#include <string>

extern "C" {
#include "z64actor.h"
#include "variables.h"
#include "overlays/actors/ovl_En_Gs/z_en_gs.h"
}

extern "C" PlayState* gPlayState;

namespace {

const ootmm::Seed* ActiveSeedWithHints() {
    if (!ootmm::twos2h::HasPcSeed()) {
        return nullptr;
    }
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    if (seed == nullptr || !ootmm::hints::HasHints(*seed)) {
        return nullptr;
    }
    return seed;
}

// Translate the core builder's markup into MM message control bytes (og text.h codes); '\n' -> \x11 (TEXT_NL), "@b" -> \x10 (TEXT_BB).
std::string FromMarkup(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];
        if (c == '\n') {
            out += '\x11';
            continue;
        }
        if (c != '@' || i + 1 >= in.size()) {
            out += c;
            continue;
        }
        ++i;
        switch (in[i]) {
            case '0': out += '\x00'; break;
            case 'R': out += '\x01'; break;
            case 'G': out += '\x02'; break;
            case 'B': out += '\x03'; break;
            case 'Y': out += '\x04'; break;
            case 'T': out += '\x05'; break;
            case 'P': out += '\x06'; break;
            case 'S': out += '\x07'; break;
            case 'O': out += '\x08'; break;
            case 'b': out += '\x10'; break;
            default: break;
        }
    }
    return out;
}

// og MM EnGs_MessageBox key: grotto stones (params 1/2) use grotto id | 0x20; field stones use their stone index; Moon trial statues OR 0x40.
int GossipStoneKey(EnGs* gs) {
    if (gs->actor.params == 1 || gs->actor.params == 2) {
        return (static_cast<uint16_t>(gs->unk_198) & 0x1f) | 0x20;
    }
    int key = gs->unk_195 & 0x1f;
    if (gPlayState != nullptr) {
        switch (gPlayState->sceneId) {
            case SCENE_LAST_DEKU:
            case SCENE_LAST_GORON:
            case SCENE_LAST_ZORA:
            case SCENE_LAST_LINK:
                key |= 0x40;
                break;
            default:
                break;
        }
    }
    return key;
}

void RegisterOotmm2s2hHints() {
    REGISTER_VB_SHOULD(VB_GS_START_TEXTBOX, {
        EnGs* gs = va_arg(args, EnGs*);
        if (!*should || gs == nullptr) return;
        const ootmm::Seed* seed = ActiveSeedWithHints();
        if (seed == nullptr) return;
        const std::string text =
            FromMarkup(ootmm::hints::GossipText(*seed, ootmm::Game::Mm, GossipStoneKey(gs)));
        CustomMessage::StartTextbox(text);
        *should = false;
    });

    // og Dm_Stk hint surface: Skull Kid's 0x2013 taunt is replaced with the Oath to Order hint (og DmStk_Start hijack).
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnOpenText>(
        0x2013, [](u16* textId, bool* loadFromMessageTable) {
            const ootmm::Seed* seed = ActiveSeedWithHints();
            if (seed == nullptr) {
                return;
            }
            CustomMessage::Entry entry;
            entry.msg = FromMarkup(ootmm::hints::OathToOrderText(*seed));
            *loadFromMessageTable = false;
            CustomMessage::LoadCustomMessageIntoFont(entry);
        });

    // og comboTextHijackDungeonRewardHints (text.c:1206-1220): green target spot (text 0x1C18) reveals the four temple-remains regions (dungeonRewards[9..12]).
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::OnOpenText>(
        0x1C18, [](u16* textId, bool* loadFromMessageTable) {
            const ootmm::Seed* seed = ActiveSeedWithHints();
            if (seed == nullptr) {
                return;
            }
            CustomMessage::Entry entry;
            entry.msg = FromMarkup(ootmm::hints::RemainsHintText(*seed));
            *loadFromMessageTable = false;
            CustomMessage::LoadCustomMessageIntoFont(entry);
        });
}

} // namespace

static RegisterShipInitFunc initFuncOotmm2s2hHints(RegisterOotmm2s2hHints);
