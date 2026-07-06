// OoTMM crossAge: ADULT LINK rendering inside Majora's Mask (human form only).
//
// Port of OoTMM's adult-in-MM support to the 2ship engine. OoTMM substitutes the whole
// OBJECT_LINK_CHILD object with a custom adult-link zobj and rewrites the player DL tables
// at Play init (packages/generator/src/mm/play/play.c ~line 616) plus the human age
// properties (packages/generator/src/mm/actors.c Actor_PatchPlayerFormProperties). On the
// 2ship side no object substitution is needed: every player DL/texture/skeleton is an OTR
// path resolved by the resource manager, so we point the same global tables at Ocarina of
// Time's real object_link_boy resources (cross-copied into mods/ootmm_oot_models.o2r by
// tools/build_foreign_model_mods.py) and copy/compose the age properties from the tables
// z_player.c already owns.
//
// OoTMM's custom zobj also contains hand-authored MM-equipment-on-adult combo models
// (Hero's Shield / Kokiri-Razor-Gilded swords rescaled for the adult body). Those models do
// not exist as extractable resources anywhere, so this port substitutes OoT's own adult
// equipment DLs of the same role (Master Sword, Hylian/Mirror Shield, Biggoron's Sword for
// the two-hand Great Fairy's Sword pose). Everything else (skeleton, body limbs, hands,
// first-person arms, bow string, hookshot hand, face textures) is the exact same model
// OoTMM ships.
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hAdultLink.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"

#include <spdlog/spdlog.h>

#include <cstring>

extern "C" {
#include "z64.h"
#include "macros.h"
#include "variables.h" // gPlayerSkeletons

// --- z_player_lib.c global DL tables (all non-static; OoTMM patched these via the raw
// --- 0x801Bxxxx/0x801Cxxxx addresses listed next to each assignment below). ---
extern Gfx* gPlayerWaistDLs[2 * PLAYER_FORM_MAX];                        // 0x801BFFFC
extern Gfx* gPlayerHandHoldingShields[2 * (PLAYER_SHIELD_MAX - 1)];      // 0x801C0024
extern Gfx* gPlayerSheath12DLs[2 * PLAYER_FORM_MAX];                     // 0x801C0034
extern Gfx* gPlayerSheath13DLs[2 * PLAYER_FORM_MAX];                     // 0x801C005C
extern Gfx* gPlayerSheath14DLs[2 * PLAYER_FORM_MAX];                     // 0x801C0084
extern Gfx* gPlayerShields[];                                            // 0x801C00AC (4)
extern Gfx* gPlayerSheathedSwords[];                                     // 0x801C00BC (6)
extern Gfx* gPlayerSwordSheaths[];                                       // 0x801C00D4 (6)
extern Gfx* gPlayerLeftHandTwoHandSwordDLs[2 * PLAYER_FORM_MAX];         // 0x801C00EC
extern Gfx* gPlayerLeftHandOpenDLs[2 * PLAYER_FORM_MAX];                 // 0x801C0114
extern Gfx* gPlayerLeftHandClosedDLs[2 * PLAYER_FORM_MAX];               // 0x801C013C
extern Gfx* gPlayerLeftHandOneHandSwordDLs[2 * PLAYER_FORM_MAX];         // 0x801C0164
extern Gfx* D_801C018C[];                                                // 0x801C018C (6)
extern Gfx* gPlayerRightHandOpenDLs[2 * PLAYER_FORM_MAX];                // 0x801C01A4
extern Gfx* gPlayerRightHandClosedDLs[2 * PLAYER_FORM_MAX];              // 0x801C01CC
extern Gfx* gPlayerRightHandBowDLs[2 * PLAYER_FORM_MAX];                 // 0x801C01F4
extern Gfx* gPlayerRightHandInstrumentDLs[2 * PLAYER_FORM_MAX];          // 0x801C021C
extern Gfx* gPlayerRightHandHookshotDLs[2 * PLAYER_FORM_MAX];            // 0x801C0244
extern Gfx* gPlayerLeftHandBottleDLs[2 * PLAYER_FORM_MAX];               // 0x801C026C
extern Gfx* sPlayerFirstPersonLeftForearmDLs[PLAYER_FORM_MAX];           // 0x801C0294
extern Gfx* sPlayerFirstPersonLeftHandDLs[PLAYER_FORM_MAX];              // 0x801C02A8
extern Gfx* sPlayerFirstPersonRightShoulderDLs[PLAYER_FORM_MAX];         // 0x801C02BC
extern Gfx* sPlayerFirstPersonRightHandDLs[PLAYER_FORM_MAX];             // 0x801C02D0
extern Gfx* sPlayerFirstPersonRightHandHookshotDLs[PLAYER_FORM_MAX];     // 0x801C02E4
extern TexturePtr sPlayerEyesTextures[PLAYER_FORM_MAX][PLAYER_EYES_MAX]; // face textures (segment 0x08)
extern TexturePtr sPlayerMouthTextures[PLAYER_FORM_MAX][PLAYER_MOUTH_MAX]; // face textures (segment 0x09)

// --- z_player.c globals (OoTMM: overlay addresses 0x8085BA38 / 0x8085BE84). ---
extern PlayerAgeProperties sPlayerAgeProperties[PLAYER_FORM_MAX];
extern PlayerAnimationHeader* D_8085BE84[PLAYER_ANIMGROUP_MAX][PLAYER_ANIMTYPE_MAX];
}

namespace {

// OTR path constants for the REAL Ocarina of Time adult Link object (object_link_boy),
// cross-loaded from mods/ootmm_oot_models.o2r. The 2ship graphics interpreter, skeleton
// loader and segment resolver all accept these path pointers wherever a resource pointer
// is expected (same mechanism the vanilla tables use for object_link_child symbols).
#define ADULT_SYM(name) \
    alignas(4) static const char name[] = "__OTR__objects/object_link_boy/" #name
ADULT_SYM(gLinkAdultSkel);
ADULT_SYM(gLinkAdultWaistNearDL);
ADULT_SYM(gLinkAdultRightHandHoldingHylianShieldNearDL);
ADULT_SYM(gLinkAdultRightHandHoldingMirrorShieldNearDL);
ADULT_SYM(gLinkAdultHylianShieldAndSheathNearDL);
ADULT_SYM(gLinkAdultMirrorShieldAndSheathNearDL);
ADULT_SYM(gLinkAdultMasterSwordAndSheathNearDL);
ADULT_SYM(gLinkAdultSheathNearDL);
ADULT_SYM(gLinkAdultLeftHandHoldingBgsNearDL);
ADULT_SYM(gLinkAdultLeftHandNearDL);
ADULT_SYM(gLinkAdultLeftHandClosedNearDL);
ADULT_SYM(gLinkAdultLeftHandHoldingMasterSwordNearDL);
ADULT_SYM(gLinkAdultRightHandNearDL);
ADULT_SYM(gLinkAdultRightHandClosedNearDL);
ADULT_SYM(gLinkAdultRightHandHoldingBowNearDL);
ADULT_SYM(gLinkAdultRightHandHoldingOotNearDL);
ADULT_SYM(gLinkAdultRightHandHoldingHookshotNearDL);
ADULT_SYM(gLinkAdultHandHoldingBottleDL);
ADULT_SYM(gLinkAdultRightShoulderNearDL);
ADULT_SYM(gLinkAdultRightHandOutNearDL);
ADULT_SYM(gLinkAdultBowStringDL);
ADULT_SYM(gLinkAdultEyesOpenTex);
ADULT_SYM(gLinkAdultEyesHalfTex);
ADULT_SYM(gLinkAdultEyesClosedfTex);
ADULT_SYM(gLinkAdultEyesRollRightTex);
ADULT_SYM(gLinkAdultEyesRollLeftTex);
ADULT_SYM(gLinkAdultEyesUnk1Tex);
ADULT_SYM(gLinkAdultEyesUnk2Tex);
ADULT_SYM(gLinkAdultEyesShockTex);
ADULT_SYM(gLinkAdultMouth1Tex);
ADULT_SYM(gLinkAdultMouth2Tex);
ADULT_SYM(gLinkAdultMouth3Tex);
ADULT_SYM(gLinkAdultMouth4Tex);
#undef ADULT_SYM

#define ADULT_DL(name) ((Gfx*)(name))

// OoTMM maps the human sheath-without-sword slots and the first-person left forearm to an
// empty display list (mm_adult_link.zobj wrapper _4 starts with gsSPEndDisplayList); the
// MM child DLs in those slots draw child-scaled geometry that has no adult counterpart.
alignas(8) static Gfx sAdultEmptyDL[] = {
    gsSPEndDisplayList(),
};

constexpr int kHuman = PLAYER_FORM_HUMAN; // 4
constexpr int kHumanNear = 2 * PLAYER_FORM_HUMAN;
constexpr int kHumanFar = 2 * PLAYER_FORM_HUMAN + 1;

bool sApplied = false;

// Original (child) values, captured before the first swap so a non-crossAge save loaded in
// the same session gets vanilla visuals back.
Gfx* sBackupDLs[64];
int sBackupCount = 0;
FlexSkeletonHeader* sBackupSkel;
TexturePtr sBackupEyes[PLAYER_EYES_MAX];
TexturePtr sBackupMouth[PLAYER_MOUTH_MAX];
PlayerAgeProperties sBackupAgeProperties;
PlayerAnimationHeader* sBackupDoorA[PLAYER_ANIMTYPE_MAX];
PlayerAnimationHeader* sBackupDoorB[PLAYER_ANIMTYPE_MAX];

struct DlPatch {
    Gfx** slot;
    Gfx* value;
};

// One row per patched table slot; OoTMM source: packages/generator/src/mm/play/play.c
// lines ~618-716 (the CUSTOM_OBJECT_MM_ADULT_LINK_n assignments), mapped by role onto the
// real object_link_boy display lists.
const DlPatch kDlPatches[] = {
    // playerWaistDLs (_1)
    { &gPlayerWaistDLs[kHumanNear], ADULT_DL(gLinkAdultWaistNearDL) },
    { &gPlayerWaistDLs[kHumanFar], ADULT_DL(gLinkAdultWaistNearDL) },
    // playerHandHoldingShieldDLs (_2/_3): Hero's Shield -> Hylian, Mirror -> Mirror
    { &gPlayerHandHoldingShields[0], ADULT_DL(gLinkAdultRightHandHoldingHylianShieldNearDL) },
    { &gPlayerHandHoldingShields[1], ADULT_DL(gLinkAdultRightHandHoldingHylianShieldNearDL) },
    { &gPlayerHandHoldingShields[2], ADULT_DL(gLinkAdultRightHandHoldingMirrorShieldNearDL) },
    { &gPlayerHandHoldingShields[3], ADULT_DL(gLinkAdultRightHandHoldingMirrorShieldNearDL) },
    // playerSheath12/13/14DLs (_4 = empty wrapper): swordless back shows nothing
    { &gPlayerSheath12DLs[kHumanNear], sAdultEmptyDL },
    { &gPlayerSheath12DLs[kHumanFar], sAdultEmptyDL },
    { &gPlayerSheath13DLs[kHumanNear], sAdultEmptyDL },
    { &gPlayerSheath13DLs[kHumanFar], sAdultEmptyDL },
    { &gPlayerSheath14DLs[kHumanNear], sAdultEmptyDL },
    { &gPlayerSheath14DLs[kHumanFar], sAdultEmptyDL },
    // playerShieldDLs (_5/_6): shield on the back. OoT has no standalone back-shield DL,
    // so the shield+sheath combos are used; their sheath mesh coincides exactly with the
    // gLinkAdultSheathNearDL drawn by the sheath tables below.
    { &gPlayerShields[0], ADULT_DL(gLinkAdultHylianShieldAndSheathNearDL) },
    { &gPlayerShields[1], ADULT_DL(gLinkAdultHylianShieldAndSheathNearDL) },
    { &gPlayerShields[2], ADULT_DL(gLinkAdultMirrorShieldAndSheathNearDL) },
    { &gPlayerShields[3], ADULT_DL(gLinkAdultMirrorShieldAndSheathNearDL) },
    // playerSheathedSwordDLs (_7/_8/_9): Kokiri/Razor/Gilded sheathed on the back
    { &gPlayerSheathedSwords[0], ADULT_DL(gLinkAdultMasterSwordAndSheathNearDL) },
    { &gPlayerSheathedSwords[1], ADULT_DL(gLinkAdultMasterSwordAndSheathNearDL) },
    { &gPlayerSheathedSwords[2], ADULT_DL(gLinkAdultMasterSwordAndSheathNearDL) },
    { &gPlayerSheathedSwords[3], ADULT_DL(gLinkAdultMasterSwordAndSheathNearDL) },
    { &gPlayerSheathedSwords[4], ADULT_DL(gLinkAdultMasterSwordAndSheathNearDL) },
    { &gPlayerSheathedSwords[5], ADULT_DL(gLinkAdultMasterSwordAndSheathNearDL) },
    // playerSwordSheathsDLs (_10/_11/_12): scabbard alone while the sword is drawn
    { &gPlayerSwordSheaths[0], ADULT_DL(gLinkAdultSheathNearDL) },
    { &gPlayerSwordSheaths[1], ADULT_DL(gLinkAdultSheathNearDL) },
    { &gPlayerSwordSheaths[2], ADULT_DL(gLinkAdultSheathNearDL) },
    { &gPlayerSwordSheaths[3], ADULT_DL(gLinkAdultSheathNearDL) },
    { &gPlayerSwordSheaths[4], ADULT_DL(gLinkAdultSheathNearDL) },
    { &gPlayerSwordSheaths[5], ADULT_DL(gLinkAdultSheathNearDL) },
    // playerLeftHandTwoHandSwordDLs (_13): Great Fairy's Sword pose -> adult BGS grip
    { &gPlayerLeftHandTwoHandSwordDLs[kHumanNear], ADULT_DL(gLinkAdultLeftHandHoldingBgsNearDL) },
    { &gPlayerLeftHandTwoHandSwordDLs[kHumanFar], ADULT_DL(gLinkAdultLeftHandHoldingBgsNearDL) },
    // playerLeftHandOpenDLs (_14)
    { &gPlayerLeftHandOpenDLs[kHumanNear], ADULT_DL(gLinkAdultLeftHandNearDL) },
    { &gPlayerLeftHandOpenDLs[kHumanFar], ADULT_DL(gLinkAdultLeftHandNearDL) },
    // playerLeftHandClosedDLs (_15)
    { &gPlayerLeftHandClosedDLs[kHumanNear], ADULT_DL(gLinkAdultLeftHandClosedNearDL) },
    { &gPlayerLeftHandClosedDLs[kHumanFar], ADULT_DL(gLinkAdultLeftHandClosedNearDL) },
    // playerLeftHandOneHandSwordDLs (_16)
    { &gPlayerLeftHandOneHandSwordDLs[kHumanNear], ADULT_DL(gLinkAdultLeftHandHoldingMasterSwordNearDL) },
    { &gPlayerLeftHandOneHandSwordDLs[kHumanFar], ADULT_DL(gLinkAdultLeftHandHoldingMasterSwordNearDL) },
    // playerEquipValueDLs (_17/_18/_19): per-sword left hand while a sword is equipped
    { &D_801C018C[0], ADULT_DL(gLinkAdultLeftHandHoldingMasterSwordNearDL) },
    { &D_801C018C[1], ADULT_DL(gLinkAdultLeftHandHoldingMasterSwordNearDL) },
    { &D_801C018C[2], ADULT_DL(gLinkAdultLeftHandHoldingMasterSwordNearDL) },
    { &D_801C018C[3], ADULT_DL(gLinkAdultLeftHandHoldingMasterSwordNearDL) },
    { &D_801C018C[4], ADULT_DL(gLinkAdultLeftHandHoldingMasterSwordNearDL) },
    { &D_801C018C[5], ADULT_DL(gLinkAdultLeftHandHoldingMasterSwordNearDL) },
    // playerRightHandOpenDLs (_20)
    { &gPlayerRightHandOpenDLs[kHumanNear], ADULT_DL(gLinkAdultRightHandNearDL) },
    { &gPlayerRightHandOpenDLs[kHumanFar], ADULT_DL(gLinkAdultRightHandNearDL) },
    // playerRightHandClosedDLs (_21)
    { &gPlayerRightHandClosedDLs[kHumanNear], ADULT_DL(gLinkAdultRightHandClosedNearDL) },
    { &gPlayerRightHandClosedDLs[kHumanFar], ADULT_DL(gLinkAdultRightHandClosedNearDL) },
    // playerRightHandBowDLs (_22): MM Hero's Bow rendered with OoT's Fairy Bow model
    { &gPlayerRightHandBowDLs[kHumanNear], ADULT_DL(gLinkAdultRightHandHoldingBowNearDL) },
    { &gPlayerRightHandBowDLs[kHumanFar], ADULT_DL(gLinkAdultRightHandHoldingBowNearDL) },
    // playerRightHandInstrumentDLs (_23): adult hand holding the Ocarina of Time
    { &gPlayerRightHandInstrumentDLs[kHumanNear], ADULT_DL(gLinkAdultRightHandHoldingOotNearDL) },
    { &gPlayerRightHandInstrumentDLs[kHumanFar], ADULT_DL(gLinkAdultRightHandHoldingOotNearDL) },
    // playerRightHandHookshotDLs (_24)
    { &gPlayerRightHandHookshotDLs[kHumanNear], ADULT_DL(gLinkAdultRightHandHoldingHookshotNearDL) },
    { &gPlayerRightHandHookshotDLs[kHumanFar], ADULT_DL(gLinkAdultRightHandHoldingHookshotNearDL) },
    // playerLeftHandBottleDLs (_25)
    { &gPlayerLeftHandBottleDLs[kHumanNear], ADULT_DL(gLinkAdultHandHoldingBottleDL) },
    { &gPlayerLeftHandBottleDLs[kHumanFar], ADULT_DL(gLinkAdultHandHoldingBottleDL) },
    // First-person tables (_4/_15/_26/_27/_28)
    { &sPlayerFirstPersonLeftForearmDLs[kHuman], sAdultEmptyDL },
    { &sPlayerFirstPersonLeftHandDLs[kHuman], ADULT_DL(gLinkAdultLeftHandClosedNearDL) },
    { &sPlayerFirstPersonRightShoulderDLs[kHuman], ADULT_DL(gLinkAdultRightShoulderNearDL) },
    { &sPlayerFirstPersonRightHandDLs[kHuman], ADULT_DL(gLinkAdultRightHandOutNearDL) },
    { &sPlayerFirstPersonRightHandHookshotDLs[kHuman], ADULT_DL(gLinkAdultRightHandHoldingHookshotNearDL) },
};

// Adult eyes: OoT order mapped onto MM's PLAYER_EYES_* indices. OoT has no dedicated
// up/down textures; its two half-lidded variants (Unk1/Unk2) take those slots and the
// shock texture stands in for wincing.
const TexturePtr kAdultEyes[PLAYER_EYES_MAX] = {
    (TexturePtr)gLinkAdultEyesOpenTex,      // PLAYER_EYES_OPEN
    (TexturePtr)gLinkAdultEyesHalfTex,      // PLAYER_EYES_HALF
    (TexturePtr)gLinkAdultEyesClosedfTex,   // PLAYER_EYES_CLOSED
    (TexturePtr)gLinkAdultEyesRollRightTex, // PLAYER_EYES_RIGHT
    (TexturePtr)gLinkAdultEyesRollLeftTex,  // PLAYER_EYES_LEFT
    (TexturePtr)gLinkAdultEyesUnk1Tex,      // PLAYER_EYES_UP
    (TexturePtr)gLinkAdultEyesUnk2Tex,      // PLAYER_EYES_DOWN
    (TexturePtr)gLinkAdultEyesShockTex,     // PLAYER_EYES_WINCING
};

const TexturePtr kAdultMouth[PLAYER_MOUTH_MAX] = {
    (TexturePtr)gLinkAdultMouth1Tex, // PLAYER_MOUTH_CLOSED
    (TexturePtr)gLinkAdultMouth2Tex, // PLAYER_MOUTH_HALF
    (TexturePtr)gLinkAdultMouth3Tex, // PLAYER_MOUTH_OPEN
    (TexturePtr)gLinkAdultMouth4Tex, // PLAYER_MOUTH_SMILE
};

// OoTMM's sPlayerAgePropertiesAdult (packages/generator/src/mm/actors.c ~line 945) is,
// field for field, MM's ZORA age properties (identical floats, sfx step offset and climb
// animation set) with the FIERCE DEITY ledge-climb offsets and the adult voice bank
// (offset 0, the bank Fierce Deity also uses). Composing it from the live entries keeps
// every animation pointer identical to the ones z_player.c compares against.
void BuildAdultAgeProperties(PlayerAgeProperties* out) {
    const PlayerAgeProperties* zora = &sPlayerAgeProperties[PLAYER_FORM_ZORA];
    const PlayerAgeProperties* fd = &sPlayerAgeProperties[PLAYER_FORM_FIERCE_DEITY];

    *out = *zora;
    out->unk_44 = fd->unk_44;
    for (int i = 0; i < 4; i++) {
        out->unk_4A[i] = fd->unk_4A[i];
        out->unk_62[i] = fd->unk_62[i];
    }
    // out->unk_7A stays the zora/human row, matching OoTMM's table.
    out->voiceSfxIdOffset = 0;    // adult voice bank (shared with Fierce Deity)
    out->surfaceSfxIdOffset = 0x80;
}

void ApplyAdultLink() {
    if (sApplied) {
        return;
    }
    sApplied = true;

    // Capture the vanilla values once so the swap can be undone for non-crossAge sessions.
    static bool sBackedUp = false;
    if (!sBackedUp) {
        sBackedUp = true;
        sBackupSkel = gPlayerSkeletons[kHuman];
        sBackupCount = 0;
        for (const DlPatch& p : kDlPatches) {
            sBackupDLs[sBackupCount++] = *p.slot;
        }
        std::memcpy(sBackupEyes, sPlayerEyesTextures[kHuman], sizeof(sBackupEyes));
        std::memcpy(sBackupMouth, sPlayerMouthTextures[kHuman], sizeof(sBackupMouth));
        sBackupAgeProperties = sPlayerAgeProperties[kHuman];
        std::memcpy(sBackupDoorA, D_8085BE84[PLAYER_ANIMGROUP_doorA], sizeof(sBackupDoorA));
        std::memcpy(sBackupDoorB, D_8085BE84[PLAYER_ANIMGROUP_doorB], sizeof(sBackupDoorB));
    }

    // OoTMM play.c: playerSkeletons[MM_PLAYER_FORM_HUMAN] = CUSTOM_OBJECT_MM_ADULT_LINK_0.
    // SkelAnime_InitLink sig-checks the pointer and resolves it via the resource manager,
    // so the OTR path of OoT's real adult skeleton drops straight in (same 21-limb layout;
    // MM's human animations drive it correctly — OoTMM ships exactly this combination).
    gPlayerSkeletons[kHuman] = (FlexSkeletonHeader*)gLinkAdultSkel;

    for (const DlPatch& p : kDlPatches) {
        *p.slot = p.value;
    }

    std::memcpy(sPlayerEyesTextures[kHuman], kAdultEyes, sizeof(kAdultEyes));
    std::memcpy(sPlayerMouthTextures[kHuman], kAdultMouth, sizeof(kAdultMouth));

    // OoTMM actors.c Actor_PatchPlayerFormProperties: adult body metrics (camera/ledge/
    // water heights, wall radius, shadow scale 90, chest-open + climb animation set).
    BuildAdultAgeProperties(&sPlayerAgeProperties[kHuman]);

    // OoTMM actors.c: playerAnimationHeaders[0x36..0x3B] / [0x42..0x47] — the child
    // door-opening rows replaced with an adult-height door animation injected into
    // gameplay_keep. That custom animation is not extractable, so use MM's own tall-form
    // (doorA_free/doorB_free) rows: same intent, native asset.
    for (int t = 0; t < PLAYER_ANIMTYPE_MAX; t++) {
        D_8085BE84[PLAYER_ANIMGROUP_doorA][t] = D_8085BE84[PLAYER_ANIMGROUP_doorA_free][t];
        D_8085BE84[PLAYER_ANIMGROUP_doorB][t] = D_8085BE84[PLAYER_ANIMGROUP_doorB_free][t];
    }

    SPDLOG_INFO("[OoTMM] Adult Link visuals enabled for MM (crossAge)");
}

void RestoreChildLink() {
    if (!sApplied) {
        return;
    }
    sApplied = false;

    gPlayerSkeletons[kHuman] = sBackupSkel;
    for (int i = 0; i < sBackupCount; i++) {
        *kDlPatches[i].slot = sBackupDLs[i];
    }
    std::memcpy(sPlayerEyesTextures[kHuman], sBackupEyes, sizeof(sBackupEyes));
    std::memcpy(sPlayerMouthTextures[kHuman], sBackupMouth, sizeof(sBackupMouth));
    sPlayerAgeProperties[kHuman] = sBackupAgeProperties;
    std::memcpy(D_8085BE84[PLAYER_ANIMGROUP_doorA], sBackupDoorA, sizeof(sBackupDoorA));
    std::memcpy(D_8085BE84[PLAYER_ANIMGROUP_doorB], sBackupDoorB, sizeof(sBackupDoorB));
}

void UpdateAdultLink() {
    if (ootmm::twos2h::IsLinkAdultInMm()) {
        ApplyAdultLink();
    } else {
        RestoreChildLink();
    }
}

} // namespace

extern "C" int32_t Ootmm2s2hIsAdultLink(void) {
    return ootmm::twos2h::IsLinkAdultInMm() ? 1 : 0;
}

extern "C" void* Ootmm2s2hAdultLinkBowStringDL(void* defaultDL) {
    if (!ootmm::twos2h::IsLinkAdultInMm()) {
        return defaultDL;
    }
    return (void*)gLinkAdultBowStringDL;
}

extern "C" void* Ootmm2s2hAdultLinkHookshotHandDL(void* defaultDL) {
    if (!ootmm::twos2h::IsLinkAdultInMm()) {
        return defaultDL;
    }
    return (void*)gLinkAdultRightHandHoldingHookshotNearDL;
}

extern "C" float Ootmm2s2hAdultLinkMeleeWeaponLength(int32_t meleeWeapon, float defaultLength) {
    if (!ootmm::twos2h::IsLinkAdultInMm()) {
        return defaultLength;
    }
    // OoTMM play.c meleeWeaponLengths patch: [1]=4000, [2]=4000, [3]=5500, [4]=5500.
    switch (meleeWeapon) {
        case PLAYER_MELEEWEAPON_SWORD_KOKIRI:
        case PLAYER_MELEEWEAPON_SWORD_RAZOR:
            return 4000.0f;
        case PLAYER_MELEEWEAPON_SWORD_GILDED:
        case PLAYER_MELEEWEAPON_SWORD_TWO_HANDED:
            return 5500.0f;
        default:
            return defaultLength;
    }
}

static void RegisterOotmm2s2hAdultLink() {
    // The adult latch (SetLinkAdultInMm) is set during the coordinator boot handoff,
    // strictly before GameInteractor_ExecuteOnSaveLoad fires, so hooking OnSaveLoad covers
    // both the cross-game boot and any subsequent save load in the session.
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSaveLoad>([](s16 /*fileNum*/) {
        UpdateAdultLink();
    });
}

static RegisterShipInitFunc initFuncOotmm2s2hAdultLink(RegisterOotmm2s2hAdultLink);
