// OoTMM crossAge: adult Link rendering inside MM. C-callable shims for the small guarded
// edits in decomp code (z_actor.c / z_player.c / z_player_lib.c / z_arms_hook.c / z_en_zog.c).
// The bulk of the swap (skeleton, DL tables, face textures, age properties) lives in
// Ootmm2s2hAdultLink.cpp and patches the z_player(_lib) global tables at save load.
#ifndef OOTMM_2S2H_ADULT_LINK_H
#define OOTMM_2S2H_ADULT_LINK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// True while the OoTMM seed has crossAge enabled AND Link entered MM as adult
// (latched at boot from the handoff packet; cannot change within an MM session).
int32_t Ootmm2s2hIsAdultLink(void);

// Adult bow string display list (object_link_boy gLinkAdultBowStringDL), or defaultDL when
// not adult. Mirrors OoTMM mm/play/play.c writing CUSTOM_OBJECT_MM_ADULT_LINK_29 into
// D_801C0D94. Returned pointer is an OTR path, valid wherever a Gfx* table entry is.
void* Ootmm2s2hAdultLinkBowStringDL(void* defaultDL);

// Adult right-hand-holding-hookshot display list for ArmsHook_Draw, or defaultDL when not
// adult. Mirrors OoTMM mm/actors/Misc/Arms_Hook.c ArmsHook_GetPlayerDisplayList.
void* Ootmm2s2hAdultLinkHookshotHandDL(void* defaultDL);

// Adult melee weapon (blade trail/collider) length. Mirrors OoTMM mm/play/play.c
// meleeWeaponLengths patch: Kokiri/Razor 3000 -> 4000, Gilded 4000 -> 5500. Returns
// defaultLength when not adult or for untouched weapon slots.
float Ootmm2s2hAdultLinkMeleeWeaponLength(int32_t meleeWeapon, float defaultLength);

#ifdef __cplusplus
}
#endif

#endif // OOTMM_2S2H_ADULT_LINK_H
