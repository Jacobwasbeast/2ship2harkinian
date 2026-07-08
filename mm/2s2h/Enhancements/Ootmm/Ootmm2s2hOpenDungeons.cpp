// og openDungeonsMm 'ST' (z2_f40_room_0.S + Bg_F40_Switch.S): veto Bg_F40_Switch spawns and pre-set their flags so Stone Tower is climbable without the Elegy (softlock guard).

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"

#include "ootmm/Runtime.hpp"

extern "C" {
#include "variables.h"
#include "functions.h"
#include "overlays/actors/ovl_Bg_F40_Switch/z_bg_f40_switch.h"
}

namespace {

bool StoneTowerOpen() {
    if (!ootmm::twos2h::HasPcSeed()) {
        return false;
    }
    const ootmm::Runtime* runtime = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    return seed != nullptr && seed->WorldFlagContains("openDungeonsMm", "ST");
}

void RegisterOotmm2s2hOpenDungeons() {
    GameInteractor::Instance->RegisterGameHookForID<GameInteractor::ShouldActorInit>(
        ACTOR_BG_F40_SWITCH, [](Actor* actor, bool* should) {
            if (!StoneTowerOpen()) {
                return;
            }
            // og kills the switches; the blocks poll their flag live, so spawn ordering doesn't matter.
            const s32 switchFlag = BGF40SWITCH_GET_SWITCH_FLAG(actor);
            if (switchFlag > 0 && switchFlag < 0x80 && gPlayState != nullptr) {
                Flags_SetSwitch(gPlayState, switchFlag);
            }
            *should = false;
        });
}

} // namespace

static RegisterShipInitFunc initFuncOotmm2s2hOpenDungeons(RegisterOotmm2s2hOpenDungeons);
