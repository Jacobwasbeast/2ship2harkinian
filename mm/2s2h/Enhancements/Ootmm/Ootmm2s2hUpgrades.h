// OoTMM cross-content MM upgrades (og strengthMm / scalesMm, mm/actors/Player.c): tiers live in
// the MM save's natively unused UPG_SCALE / UPG_STRENGTH; vanilla-identity when no PC seed is active.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// og Player_GetMaxDiveDepth: sDiveDepths[scale] = 120 / 240 / 360.
float Ootmm_MaxDiveDepthMm(void);

// og Player_GetStrengthCustom: with strengthMm, HUMAN form strength = the upgrade tier (0..3)
// instead of the fixed form value — strengthless until the Goron Bracelet is delivered.
unsigned char Ootmm_HumanStrengthMm(unsigned char formStrength);

// og CRIT_WIGGLE_DISABLE (critWiggleDisable — og-default TRUE, so every normally generated
// seed removes the low-health camera wiggle/zoom). 0 on non-OoTMM saves (vanilla behavior).
int Ootmm_CritWiggleDisabledMm(void);

// og MM_EASIER_LIGHTBLOCK (mmEasierLightblock, default false): sun blocks dissolve after one
// frame of Mirror Shield light instead of eight. 0 on non-OoTMM saves.
int Ootmm_EasierLightblockMm(void);

#ifdef __cplusplus
}
#endif
