#include "2s2h/Enhancements/Ootmm/Ootmm2s2hUpgrades.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"

#include "ootmm/Runtime.hpp"

extern "C" {
#include "macros.h"
#include "variables.h"
#include "z64.h"
}

extern "C" float Ootmm_MaxDiveDepthMm(void) {
    // og mm/actors/Player.c sDiveDepths[] = { 120, 240, 360 } indexed by UPG_SCALE (only OoTMM delivery raises it).
    if (!ootmm::twos2h::HasPcSeed()) {
        return 120.0f;
    }
    uint32_t scale = CUR_UPG_VALUE(UPG_SCALE);
    if (scale > 2) {
        scale = 2;
    }
    return 120.0f + 120.0f * static_cast<float>(scale);
}

extern "C" int Ootmm_CritWiggleDisabledMm(void) {
    // og CRIT_WIGGLE_DISABLE: critWiggleDisable defaults TRUE in og, so a seed without the key still disables the wiggle.
    if (!ootmm::twos2h::HasPcSeed()) {
        return 0;
    }
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    return (seed == nullptr || seed->GetBoolSetting("critWiggleDisable", true)) ? 1 : 0;
}

extern "C" int Ootmm_EasierLightblockMm(void) {
    if (!ootmm::twos2h::HasPcSeed()) {
        return 0;
    }
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    return (seed != nullptr && seed->GetBoolSetting("mmEasierLightblock", false)) ? 1 : 0;
}

extern "C" unsigned char Ootmm_HumanStrengthMm(unsigned char formStrength) {
    // og Player_GetStrengthCustom (mm/actors/Player.c:1586): with CFG_MM_STRENGTH, human-form strength = delivered tier 0..3.
    if (!ootmm::twos2h::HasPcSeed()) {
        return formStrength;
    }
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    if (seed == nullptr || !seed->GetBoolSetting("strengthMm", false)) {
        return formStrength;
    }
    if (gSaveContext.save.playerForm != PLAYER_FORM_HUMAN) {
        return formStrength;
    }
    uint32_t strength = CUR_UPG_VALUE(UPG_STRENGTH);
    if (strength > 3) {
        strength = 3;
    }
    return static_cast<unsigned char>(strength);
}
