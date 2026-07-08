#include <libultraship/bridge/consolevariablebridge.h>
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hBoot.h"

#include <cstdarg>

extern "C" {
#include "variables.h"
#include "functions.h"
}

// OoTMM: skip all Termina Field entry intros — one csId per entrance direction (bypasses SkipEntranceCutscenes), so suppress every actor=NULL CutsceneManager_Start in the scene plus the 0xFFF4 pan; HasPcSeed alone is false at this Play_Init.
void RegisterSkipTerminaFieldFirstEntry() {
    COND_VB_SHOULD(VB_TERMINA_FIELD_BE_EMPTY, 1, {
        if (*should && (ootmm::twos2h::CoordinatorActive() || ootmm::twos2h::HasPcSeed())) {
            *should = false;
        }
    });

    COND_VB_SHOULD(VB_START_CUTSCENE, 1, {
        if (*should && (ootmm::twos2h::CoordinatorActive() || ootmm::twos2h::HasPcSeed()) &&
            gPlayState != nullptr && gPlayState->sceneId == SCENE_00KEIKOKU) {
            (void)va_arg(args, s16*); // csId (unused; consumed to reach the actor arg)
            Actor* csActor = va_arg(args, Actor*);
            if (csActor == nullptr) {
                *should = false;
            }
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSkipTerminaFieldFirstEntry);
