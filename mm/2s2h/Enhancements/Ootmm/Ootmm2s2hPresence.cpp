// OoTMM co-op presence (MM side): each frame, write the local pose to the presence-out file
// (atomic last-value, launcher-relayed) and mirror the remote roster as puppet actors. Puppets
// are hosted on CustomItem-spawned En_Item00 shells with heavy state (SkelAnime + joint buffers)
// in a side map, replaying the sender's exact PlayerAnimationFrame for a 1:1 animation.

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/CustomItem/CustomItem.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/NameTag/NameTag.h"
#include "2s2h/ShipInit.hpp"

#include "ootmm/Presence.hpp"
#include "ootmm/Runtime.hpp"

#include <libultraship/libultraship.h>
#include <libultraship/bridge/consolevariablebridge.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>

extern "C" {
#include "z64player.h"
#include "variables.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"

extern FlexSkeletonHeader* gPlayerSkeletons[PLAYER_FORM_MAX];
extern PlayerAgeProperties sPlayerAgeProperties[PLAYER_FORM_MAX];

uint8_t ResourceMgr_FileExists(const char* filePath);
void OTRExtScanner();

void Player_DrawImpl(PlayState* play, void** skeleton, Vec3s* jointTable, s32 dListCount, s32 lod,
                     PlayerTransformation playerForm, s32 boots, s32 face, OverrideLimbDrawFlex overrideLimbDraw,
                     PostLimbDrawFlex postLimbDraw, Actor* actor);

// Equipment DL names the local player's draw chose this frame (z_player_lib.c) and the mask
// display-list table (worn-mask resource names, indexed currentMask - 1).
extern const char* gOotmmEquipDlCapture[4];
extern const char* D_801C0B20[];
}

extern "C" PlayState* gPlayState;

// --- puppet face-texture namespace hook ---------------------------------------------------------
// Player_DrawImpl fills segments 0x08/0x09 from CANONICAL face texture symbols, which would resolve
// through alternate-asset substitution to the LOCAL player's face; this global redirects that
// resolution into the drawing puppet's own pNNobjs/ namespace.
extern "C" const char* gOotmmPuppetFacePrefix = NULL; // "pNNobjs/" during a puppet draw
int32_t gOotmmPuppetForm = -1;                        // puppet form during a puppet draw
int32_t gOotmmPuppetMoveFlags = 0;                    // sender's skelAnime.movementFlags
// Synced equipment for the puppet CURRENTLY drawing ("" = keep skeleton limb DL, "-" = none).
static const char* gOotmmPuppetEquipDl[4] = { NULL, NULL, NULL, NULL };
static int32_t gOotmmPuppetMask = 0; // worn mask of the puppet currently drawing

// Resolve a canonical resource path inside the drawing puppet's namespace (else keep canonical).
// Returns an interned "__OTR__..." name string — 2ship display lists accept resource-name pointers.
static Gfx* OotmmPuppetResolveDl(const char* canonicalPath) {
    if (canonicalPath == NULL || canonicalPath[0] == '\0') {
        return NULL;
    }
    std::string key = canonicalPath;
    if (gOotmmPuppetFacePrefix != NULL && std::strncmp(canonicalPath, "objects/", 8) == 0) {
        std::string namespaced = std::string(gOotmmPuppetFacePrefix) + (canonicalPath + 8);
        if (ResourceMgr_FileExists(namespaced.c_str())) {
            key = std::move(namespaced);
        }
    }
    static std::map<std::string, std::string> interned;
    const auto [it, inserted] = interned.try_emplace(key);
    if (inserted) {
        it->second = "__OTR__" + key;
    }
    return (Gfx*)it->second.c_str();
}

// Replay the root-limb correction the joint table does NOT carry (Player_OverrideLimbDraw* root):
// root translation scaled by the form's ageProperties factor (human 11/17, deku 0.3, goron 0.74;
// Fierce Deity skips), conditioned on the animation's movement flags — else puppets float/sink.
extern "C" s32 OotmmPuppet_OverrideLimbDraw(PlayState* play, s32 limbIndex, Gfx** dList, Vec3f* pos, Vec3s* rot,
                                            Actor* actor) {
    (void)play;
    (void)rot;
    (void)actor;
    if (limbIndex == PLAYER_LIMB_ROOT && gOotmmPuppetForm >= 0 && gOotmmPuppetForm < PLAYER_FORM_MAX &&
        gOotmmPuppetForm != PLAYER_FORM_FIERCE_DEITY) {
        const f32 scale = sPlayerAgeProperties[gOotmmPuppetForm].unk_08;
        const int32_t mf = gOotmmPuppetMoveFlags;
        if (!(mf & 4) || (mf & 1)) {
            pos->x *= scale;
            pos->z *= scale;
        }
        if (!(mf & 4) || (mf & 2)) {
            pos->y *= scale;
        }
    }
    // Equipment limbs are ALWAYS substituted by the real player draw (skeleton limb DLs there are
    // never rendered); substitute the synced sender-side choice, re-rooted into this namespace.
    if (dList != NULL) {
        const char* name = NULL;
        if (limbIndex == PLAYER_LIMB_LEFT_HAND) {
            name = gOotmmPuppetEquipDl[0];
        } else if (limbIndex == PLAYER_LIMB_RIGHT_HAND) {
            name = gOotmmPuppetEquipDl[1];
        } else if (limbIndex == PLAYER_LIMB_SHEATH) {
            name = gOotmmPuppetEquipDl[2];
        } else if (limbIndex == PLAYER_LIMB_WAIST) {
            name = gOotmmPuppetEquipDl[3];
        }
        if (name != NULL && name[0] != '\0') {
            *dList = (name[0] == '-') ? NULL : OotmmPuppetResolveDl(name);
        }
    }
    return false;
}

// Worn mask: drawn at the head limb in post-limb-draw, inheriting its matrix. Mask DLs live in
// their own object archives (not the player model), so they resolve canonically. Special mask
// drawers (couple/blast/bunny) are player-state driven; puppets render the plain worn mask DL.
extern "C" void OotmmPuppet_PostLimbDraw(PlayState* play, s32 limbIndex, Gfx** dList1, Gfx** dList2, Vec3s* rot,
                                         Actor* actor) {
    (void)dList2;
    (void)rot;
    (void)actor;
    if (limbIndex != PLAYER_LIMB_HEAD || gOotmmPuppetMask < PLAYER_MASK_TRUTH ||
        gOotmmPuppetMask > PLAYER_MASK_DEKU || dList1 == NULL || *dList1 == NULL) {
        return;
    }
    // Transformed senders keep currentMask = their transformation mask; the real draw skips it (the
    // face IS the mask) and only shows OTHER transformation masks held up.
    if (gOotmmPuppetForm != PLAYER_FORM_HUMAN &&
        (gOotmmPuppetMask < PLAYER_MASK_FIERCE_DEITY ||
         gOotmmPuppetMask == gOotmmPuppetForm + PLAYER_MASK_FIERCE_DEITY)) {
        return;
    }
    OPEN_DISPS(play->state.gfxCtx);
    gSPDisplayList(POLY_OPA_DISP++, (Gfx*)D_801C0B20[gOotmmPuppetMask - 1]);
    CLOSE_DISPS(play->state.gfxCtx);
}

extern "C" void* OotmmPuppetFaceTexture(void* tex) {
    if (gOotmmPuppetFacePrefix == NULL || tex == NULL) {
        return tex;
    }
    const char* path = static_cast<const char*>(tex);
    if (std::strncmp(path, "__OTR__", 7) != 0 || std::strncmp(path + 7, "objects/", 8) != 0) {
        return tex;
    }
    const std::string key = std::string(gOotmmPuppetFacePrefix) + (path + 7 + 8);
    if (!ResourceMgr_FileExists(key.c_str())) {
        return tex; // namespace not mounted (yet); canonical is the only option
    }
    // Intern the rewritten path: the pointer goes into the display list and must stay valid for the
    // render thread. std::map nodes are stable; entries live forever (bounded by #players x #faces).
    static std::map<std::string, std::string> interned;
    const auto [it, inserted] = interned.try_emplace(key);
    if (inserted) {
        it->second = "__OTR__" + key;
    }
    return const_cast<char*>(it->second.c_str());
}

namespace {

// 22 limbs + the appearance halfword slot (PlayerAnimationFrame) with headroom.
constexpr int kLimbBuf = 24;

struct PuppetState {
    SkelAnime skelAnime{};
    Vec3s jointTable[kLimbBuf]{};
    Vec3s morphTable[kLimbBuf]{};
    Vec3s netJoints[kLimbBuf]{};
    Vec3f targetPos{};
    s16 targetYaw = 0;
    float yOffset = 0.0f; // sender's shape.yOffset (swim bobbing, riding, ...)
    u8 moveFlags = 0;     // sender's skelAnime.movementFlags (conditions root-limb scaling)
    u8 form = PLAYER_FORM_HUMAN;
    uint16_t playerId = 0; // remote player this puppet mirrors (selects pNNobjs/)
    bool hasPose = false;
    bool skeletonReady = false;
    // Equipment visuals synced from the sender's own draw ("" = skeleton limb DL, "-" = none).
    std::string dlLeftHand;
    std::string dlRightHand;
    std::string dlSheath;
    std::string dlWaist;
    u8 boots = 0;
    u8 mask = 0;
    // PvP hurtbox (registered only while the session has PvP on) + outgoing-hit cooldown.
    ColliderCylinder collider{};
    bool colliderReady = false;
    u8 pvpCooldown = 0;
};

struct PuppetSlot {
    Actor* actor = nullptr;
    std::unique_ptr<PuppetState> state;
    int staleTicks = 0;
    uint32_t lastSeq = 0;
    // Per-player model (mirrors OoT side): launcher installs the remote model set as
    // "mods/zz_coop_pNN_*.o2r" under the "pNN..." namespace; puppet loads its per-form skeleton there.
    std::string modelHash;
    bool customSkel = false;
    int modelRetry = 0;
    uint32_t mountGen = 0;  // gCoopMountGen last applied (reload skeleton when it moves)
    std::string taggedName; // nametag currently registered on the actor ("" = none)
};

std::unordered_map<uint16_t, PuppetSlot> gPuppets;
std::unordered_map<Actor*, PuppetState*> gStateByActor;
uint32_t gLocalSeq = 0;

// --- PvP ----------------------------------------------------------------------------------
// Session flag mirrored from the roster meta + outgoing hits our hurtboxes detected this tick.
bool gPvpEnabled = false;
} // namespace

// Launcher "timer" slider: game-logic speed percentage (100 = vanilla), applied by
// Graph_ProcessGfxCommands (BenPort.cpp), written from the roster meta each presence tick.
extern "C" int gOotmmGameSpeedPercent = 100;
// Smooth pacing: fractional (x100) logic-rate pacing vs render frame rate instead of whole-Hz steps.
extern "C" int gOotmmGameSpeedSmooth = 1;

namespace {

struct PendingPvpHit {
    uint16_t targetPlayer;
    int damage;
    s16 yaw;
};
std::vector<PendingPvpHit> gPendingPvpHits;

// Player-sized hurtbox the local player's attacks connect with as if it were an enemy.
ColliderCylinderInit sPuppetCylinderInit = {
    {
        COL_MATERIAL_HIT5,
        AT_NONE,
        AC_ON | AC_TYPE_PLAYER,
        OC1_ON | OC1_TYPE_ALL,
        OC2_TYPE_1,
        COLSHAPE_CYLINDER,
    },
    {
        ELEM_MATERIAL_UNK1,
        { 0x00000000, 0x00, 0x00 },
        { 0xF7CFFFFF, 0x00, 0x00 },
        ATELEM_NONE,
        ACELEM_ON,
        OCELEM_ON,
    },
    { 20, 60, 0, { 0, 0, 0 } },
};
// Bumped when a new co-op model archive is hot-mounted; puppets re-init their skeleton on a newer gen.
uint32_t gCoopMountGen = 0;

void PuppetInitSkeleton(PuppetState* state, PlayState* play, u8 form, const char* customSkelPath) {
    if (form >= PLAYER_FORM_MAX) {
        form = PLAYER_FORM_HUMAN;
    }
    FlexSkeletonHeader* header = gPlayerSkeletons[form];
    std::string otrPath;
    if (customSkelPath != nullptr) {
        otrPath = std::string("__OTR__") + customSkelPath;
        header = (FlexSkeletonHeader*)otrPath.c_str();
    }
    SkelAnime_InitPlayer(play, &state->skelAnime, header, (PlayerAnimationHeader*)gPlayerAnim_link_normal_wait, 1 | 8,
                         state->jointTable, state->morphTable, PLAYER_LIMB_MAX);
    state->form = form;
    state->skeletonReady = state->skelAnime.skeleton != nullptr;
}

// Vanilla skeleton resource for each transformation (gPlayerSkeletons order).
constexpr const char* kFormSkelPaths[PLAYER_FORM_MAX] = {
    "objects/object_link_boy/gLinkFierceDeitySkel", // PLAYER_FORM_FIERCE_DEITY
    "objects/object_link_goron/gLinkGoronSkel",     // PLAYER_FORM_GORON
    "objects/object_link_zora/gLinkZoraSkel",       // PLAYER_FORM_ZORA
    "objects/object_link_nuts/gLinkDekuSkel",       // PLAYER_FORM_DEKU
    "objects/object_link_child/gLinkHumanSkel",     // PLAYER_FORM_HUMAN
};

// Namespaced skeleton path for a remote player + form, or "" while not installed/mounted.
std::string FindCustomSkelPath(uint16_t playerId, u8 form) {
    if (form >= PLAYER_FORM_MAX) {
        form = PLAYER_FORM_HUMAN;
    }
    char prefix[16];
    std::snprintf(prefix, sizeof(prefix), "p%02xobjs/", playerId & 0xFF);
    const std::string candidate = std::string(prefix) + (kFormSkelPaths[form] + std::strlen("objects/"));
    if (ResourceMgr_FileExists(candidate.c_str())) {
        return candidate;
    }
    return {};
}

extern "C" void gfx_texture_cache_clear();

// Deferred namespace eviction. Unloading pNNobjs/* the instant a new archive mounts frees resource
// data live puppets and the in-flight gfx frame still reference — Fast3D then executes freed memory
// as a display list and dies on the "ucode < ucode_max" assert. So drop every puppet, let a few
// logic frames drain, THEN evict; puppets respawn from the fresh archive via the mount-gen bump.
std::set<std::string> gPendingEvict; // "pNNobjs/" namespaces awaiting a safe eviction
int gEvictCountdown = 0;             // logic ticks until the eviction runs

// Mount any per-player model archive the launcher dropped in mods mid-session and refresh the ext
// cache so FileExists sees it. A REAL model archive arriving on top of a boot-mounted vanilla fill
// needs its namespace evicted from the resource + texture caches (deferred, above) to take effect.
void MountCoopModelArchives() {
    static std::set<std::string> mounted;
    const std::string modsPath = Ship::Context::LocateFileAcrossAppDirs("mods", "2ship");
    std::error_code ec;
    std::set<std::string> newPrefixes; // "pNNobjs/" per newly mounted archive
    for (const auto& p : std::filesystem::directory_iterator(modsPath, ec)) {
        const std::string name = p.path().filename().string();
        if (name.rfind("zz_coop_", 0) != 0 || p.path().extension() != ".o2r") {
            continue;
        }
        const std::string full = p.path().generic_string();
        if (!mounted.insert(full).second) {
            continue;
        }
        // A failed mount (e.g. scan raced a non-atomic writer) must stay retryable: leaving the path
        // in `mounted` would permanently skip the archive, stranding the puppet on its vanilla fill.
        if (Ship::Context::GetInstance()->GetResourceManager()->GetArchiveManager()->AddArchive(full) == nullptr) {
            SPDLOG_WARN("[OoTMM] co-op archive '{}' failed to mount; will retry", full);
            mounted.erase(full);
            continue;
        }
        if (name.size() >= 11) { // "zz_coop_" + "pNN"
            newPrefixes.insert(name.substr(8, 3) + "objs/");
        }
    }
    if (!newPrefixes.empty()) {
        OTRExtScanner();
        gPendingEvict.insert(newPrefixes.begin(), newPrefixes.end());
        gEvictCountdown = std::max(gEvictCountdown, 3);
    }
}

void PuppetActionFunc(Actor* actor, PlayState* play) {
    (void)play;
    PuppetState* state = gStateByActor.count(actor) ? gStateByActor[actor] : nullptr;
    if (state == nullptr || !state->hasPose) {
        return;
    }
    const float dx = state->targetPos.x - actor->world.pos.x;
    const float dy = state->targetPos.y - actor->world.pos.y;
    const float dz = state->targetPos.z - actor->world.pos.z;
    if (dx * dx + dy * dy + dz * dz > 90000.0f) { // > 300 units: teleport snap
        actor->world.pos = state->targetPos;
    } else {
        actor->world.pos.x += dx * 0.4f;
        actor->world.pos.y += dy * 0.4f;
        actor->world.pos.z += dz * 0.4f;
    }
    Math_ScaledStepToS(&actor->shape.rot.y, state->targetYaw, 0x1800);
    actor->world.rot.y = actor->shape.rot.y;
    actor->shape.yOffset = 0.0f; // EnItem00 logic re-applies the display hover; keep grounded
    std::memcpy(state->skelAnime.jointTable, state->netJoints, sizeof(state->netJoints));

    // PvP: register the hurtbox and report connecting attacks. Hits are attacker-authoritative —
    // the victim's game applies the damage when the relay delivers it.
    if (gPvpEnabled && state->colliderReady) {
        if (state->pvpCooldown > 0) {
            state->pvpCooldown--;
        }
        if ((state->collider.base.acFlags & AC_HIT) && state->pvpCooldown == 0) {
            state->pvpCooldown = 8; // one hit per swing, not one per contact frame
            int damage = 4;         // quarter heart (MM: 1 heart = 16) if the attack reports none
            if (state->collider.elem.acHitElem != NULL && state->collider.elem.acHitElem->atDmgInfo.damage > 0) {
                damage = state->collider.elem.acHitElem->atDmgInfo.damage;
            }
            Player* attacker = GET_PLAYER(play);
            const s16 yaw = attacker != NULL ? Math_Vec3f_Yaw(&attacker->actor.world.pos, &actor->world.pos)
                                             : actor->shape.rot.y;
            gPendingPvpHits.push_back(PendingPvpHit{ state->playerId, damage, yaw });
        }
        state->collider.base.acFlags &= ~AC_HIT;
        Collider_UpdateCylinder(actor, &state->collider);
        CollisionCheck_SetAC(play, &play->colChkCtx, &state->collider.base);
        CollisionCheck_SetOC(play, &play->colChkCtx, &state->collider.base);
    }
}

void PuppetDrawFunc(Actor* actor, PlayState* play) {
    PuppetState* state = gStateByActor.count(actor) ? gStateByActor[actor] : nullptr;
    if (state == nullptr || !state->hasPose || !state->skeletonReady) {
        return;
    }
    // Rebuild the matrix from scratch (the EnItem00 shell's carries item-display hover/pulse) so the
    // puppet stands exactly at the actor's position. The sender's shape.yOffset is NOT replayed: MM's
    // own player draw compensates most of it back out (z_player.c Matrix_Translate(0, -unk_ABC, 0)),
    // so replaying it would float/sink the puppet (e.g. -10000 while hanging from a ledge).
    Matrix_Translate(actor->world.pos.x, actor->world.pos.y, actor->world.pos.z, MTXMODE_NEW);
    Matrix_RotateYS(actor->shape.rot.y, MTXMODE_APPLY);
    Matrix_Scale(0.01f, 0.01f, 0.01f, MTXMODE_APPLY);
    // Resolve face textures (and any canonical fallbacks) inside THIS puppet's namespace for the body draw.
    char facePrefix[16];
    std::snprintf(facePrefix, sizeof(facePrefix), "p%02xobjs/", state->playerId & 0xFF);
    gOotmmPuppetFacePrefix = facePrefix;
    gOotmmPuppetForm = state->form;
    gOotmmPuppetMoveFlags = state->moveFlags;
    gOotmmPuppetEquipDl[0] = state->dlLeftHand.c_str();
    gOotmmPuppetEquipDl[1] = state->dlRightHand.c_str();
    gOotmmPuppetEquipDl[2] = state->dlSheath.c_str();
    gOotmmPuppetEquipDl[3] = state->dlWaist.c_str();
    gOotmmPuppetMask = state->mask;
    Player_DrawImpl(play, state->skelAnime.skeleton, state->skelAnime.jointTable, state->skelAnime.dListCount, 0,
                    (PlayerTransformation)state->form, state->boots, 0, OotmmPuppet_OverrideLimbDraw,
                    OotmmPuppet_PostLimbDraw, actor);
    gOotmmPuppetEquipDl[0] = gOotmmPuppetEquipDl[1] = gOotmmPuppetEquipDl[2] = gOotmmPuppetEquipDl[3] = NULL;
    gOotmmPuppetMask = 0;
    gOotmmPuppetFacePrefix = NULL;
    gOotmmPuppetForm = -1;
}

void ApplyPoseToPuppet(PuppetSlot& slot, PlayState* play, const ootmm::presence::PlayerPose& pose) {
    PuppetState* state = slot.state.get();
    const u8 form = static_cast<u8>(pose.form);
    state->playerId = pose.playerId;

    // Skeleton selection: ALWAYS prefer the player's pNNobjs/ namespace — resolving at canonical
    // paths would go through alternate-asset substitution (= the LOCAL player's skin). Namespaced =
    // the synced model set when installed, vanilla-fill otherwise; lookups throttled while installing.
    bool reinit = !state->skeletonReady || form != state->form;
    if (pose.modelHash != slot.modelHash) {
        slot.modelHash = pose.modelHash;
        slot.customSkel = false;
        slot.modelRetry = 0;
        reinit = true;
    }
    if (slot.mountGen != gCoopMountGen) {
        // A co-op archive was hot-mounted (namespace content changed), so reload the skeleton.
        slot.mountGen = gCoopMountGen;
        slot.customSkel = false;
        reinit = true;
    }
    std::string customPath;
    if (reinit || !slot.customSkel) {
        if (reinit || ++slot.modelRetry >= 100) {
            slot.modelRetry = 0;
            customPath = FindCustomSkelPath(pose.playerId, form);
            if (customPath.empty()) {
                MountCoopModelArchives();
                customPath = FindCustomSkelPath(pose.playerId, form);
            }
            if (!customPath.empty() && !slot.customSkel) {
                reinit = true;
            }
        }
    }
    if (reinit) {
        PuppetInitSkeleton(state, play, form, customPath.empty() ? nullptr : customPath.c_str());
        slot.customSkel = !customPath.empty();
    }
    const size_t count = std::min(pose.jointTable.size() / 3, static_cast<size_t>(kLimbBuf));
    for (size_t i = 0; i < count; ++i) {
        state->netJoints[i].x = pose.jointTable[i * 3 + 0];
        state->netJoints[i].y = pose.jointTable[i * 3 + 1];
        state->netJoints[i].z = pose.jointTable[i * 3 + 2];
    }
    state->targetPos.x = pose.pos[0];
    state->targetPos.y = pose.pos[1];
    state->targetPos.z = pose.pos[2];
    state->targetYaw = pose.yaw;
    state->yOffset = pose.yOffset;
    state->moveFlags = static_cast<u8>(pose.moveFlags & 0xFF);
    state->dlLeftHand = pose.dlLeftHand;
    state->dlRightHand = pose.dlRightHand;
    state->dlSheath = pose.dlSheath;
    state->dlWaist = pose.dlWaist;
    state->boots = static_cast<u8>(pose.boots & 0xFF);
    state->mask = static_cast<u8>(pose.mask & 0xFF);
    if (!state->hasPose && slot.actor != nullptr) {
        slot.actor->world.pos = state->targetPos;
        slot.actor->shape.rot.y = state->targetYaw;
    }
    state->hasPose = true;
}

void DropPuppet(PuppetSlot& slot) {
    if (slot.actor != nullptr) {
        if (slot.state != nullptr && slot.state->colliderReady && gPlayState != nullptr) {
            Collider_DestroyCylinder(gPlayState, &slot.state->collider);
            slot.state->colliderReady = false;
        }
        gStateByActor.erase(slot.actor);
        Actor_Kill(slot.actor);
        slot.actor = nullptr;
    }
}

void PresenceTick() {
    if (gPlayState == nullptr || !ootmm::twos2h::HasPcSeed()) {
        return;
    }
    // OnGameStateUpdate fires per LOGIC frame (20Hz) = the intended network rate, so run the full
    // pose write + roster read every tick (throttling here drops puppets to visibly slow animation).
    const char* outPath = CVarGetString("gOotmm.PresenceOutPath", "");
    if (outPath == nullptr || outPath[0] == '\0') {
        return; // presence disabled
    }
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    Player* player = GET_PLAYER(gPlayState);
    if (seed == nullptr || player == nullptr) {
        return;
    }

    // --- publish the local pose ----------------------------------------------------------
    ootmm::presence::PlayerPose pose;
    pose.playerId = seed->playerId;
    pose.game = ootmm::Game::Mm;
    pose.sceneId = gPlayState->sceneId;
    pose.roomId = gPlayState->roomCtx.curRoom.num;
    pose.pos[0] = player->actor.world.pos.x;
    pose.pos[1] = player->actor.world.pos.y;
    pose.pos[2] = player->actor.world.pos.z;
    pose.yaw = player->actor.shape.rot.y;
    pose.yOffset = player->actor.shape.yOffset;
    pose.moveFlags = player->skelAnime.movementFlags;
    pose.form = player->transformation;
    pose.seq = ++gLocalSeq;
    // Equipment visuals captured from the local player's last draw (z_player_lib.c).
    const auto canonicalDl = [](const char* name) -> std::string {
        if (name == nullptr) {
            return {};
        }
        if (name[0] == '-') {
            return "-";
        }
        if (std::strncmp(name, "__OTR__", 7) == 0) {
            name += 7;
        }
        return name;
    };
    pose.dlLeftHand = canonicalDl(gOotmmEquipDlCapture[0]);
    pose.dlRightHand = canonicalDl(gOotmmEquipDlCapture[1]);
    pose.dlSheath = canonicalDl(gOotmmEquipDlCapture[2]);
    pose.dlWaist = canonicalDl(gOotmmEquipDlCapture[3]);
    pose.boots = player->currentBoots;
    pose.mask = player->currentMask;
    const Vec3s* joints = player->skelAnime.jointTable;
    if (joints != nullptr) {
        pose.jointTable.resize(kLimbBuf * 3);
        for (int i = 0; i < kLimbBuf; ++i) {
            pose.jointTable[i * 3 + 0] = joints[i].x;
            pose.jointTable[i * 3 + 1] = joints[i].y;
            pose.jointTable[i * 3 + 2] = joints[i].z;
        }
    }
    ootmm::presence::WritePoseFile(outPath, pose);

    // --- mirror the remote roster ----------------------------------------------------------
    const char* inPath = CVarGetString("gOotmm.PresenceInPath", "");
    if (inPath == nullptr || inPath[0] == '\0') {
        return;
    }
    // Model archives can arrive at ANY time (transfer completes mid-session); poll (~every 5s at 20Hz).
    static int mountPollTicks = 0;
    if (++mountPollTicks >= 100) {
        mountPollTicks = 0;
        MountCoopModelArchives();
    }
    // Pending eviction: drop every puppet until the countdown drains in-flight frames, then evict the
    // namespaces and bump the mount generation so respawned puppets re-init from the new archives.
    if (gEvictCountdown > 0) {
        for (auto& [id, slot] : gPuppets) {
            DropPuppet(slot);
        }
        gPuppets.clear();
        if (--gEvictCountdown == 0) {
            for (const std::string& prefix : gPendingEvict) {
                Ship::Context::GetInstance()->GetResourceManager()->UnloadResources(prefix + "*");
            }
            gPendingEvict.clear();
            gfx_texture_cache_clear();
            gCoopMountGen++;
        }
        return;
    }
    for (auto& [id, slot] : gPuppets) {
        slot.staleTicks++;
    }
    ootmm::presence::RosterMeta meta;
    std::vector<ootmm::presence::PvpHit> pvpHits;
    std::vector<ootmm::presence::DeathEvent> deaths;
    const std::vector<ootmm::presence::PlayerPose> roster =
        ootmm::presence::ReadRosterFile(inPath, &meta, &pvpHits, &deaths);
    gPvpEnabled = meta.pvp;

    // Launcher-driven game speed (the "timer" slider). Clamped so a hand-edited roster file can't run the loop wild.
    gOotmmGameSpeedPercent = std::clamp(meta.speedPercent, 0, 250);
    gOotmmGameSpeedSmooth = meta.speedSmooth ? 1 : 0;

    // --- Death link (server rule) -----------------------------------------------------------
    // Outgoing: announce OUR death once (health-zero edge). A death caused by an incoming
    // death-link kill is not re-announced (everyone is already dying).
    {
        static bool deadLatch = false;
        static bool diedFromLink = false;
        static uint32_t deathSeq = 0;
        const bool deadNow = gSaveContext.save.saveInfo.playerData.health <= 0;
        if (deadNow && !deadLatch && meta.deathLink && !diedFromLink) {
            ootmm::presence::DeathEvent ev;
            ev.sourcePlayer = seed->playerId;
            ev.seq = ++deathSeq;
            ootmm::twos2h::QueueOutboundRawPacket(ootmm::presence::BuildDeathLinkPacket(*seed, ev));
        }
        if (!deadNow) {
            diedFromLink = false;
        }
        deadLatch = deadNow;

        // Incoming: another player died — so do we. Dedup by (source, seq); first read after boot only primes the seen-set.
        static std::set<uint64_t> seenDeaths;
        static bool deathsPrimed = false;
        for (const ootmm::presence::DeathEvent& death : deaths) {
            const uint64_t key = (static_cast<uint64_t>(death.sourcePlayer) << 32) | death.seq;
            if (!seenDeaths.insert(key).second || !deathsPrimed || !meta.deathLink) {
                continue;
            }
            if (!deadNow && !(player->stateFlags1 & PLAYER_STATE1_DEAD)) {
                diedFromLink = true;
                // Lethal damage through the normal pipeline so the death plays out natively.
                const int lethal = std::max<int>(1, gSaveContext.save.saveInfo.playerData.health);
                func_800B8D50(gPlayState, &player->actor, 0.0f, player->actor.shape.rot.y, 0.0f,
                              static_cast<u32>(lethal));
            }
        }
        deathsPrimed = true;
    }

    // Outgoing PvP hits detected by our puppet hurtboxes -> outbox -> launcher -> relay.
    if (!gPendingPvpHits.empty()) {
        static uint32_t pvpHitSeq = 0;
        for (const PendingPvpHit& pending : gPendingPvpHits) {
            ootmm::presence::PvpHit hit;
            hit.sourcePlayer = seed->playerId;
            hit.targetPlayer = pending.targetPlayer;
            hit.damage = pending.damage;
            hit.yaw = pending.yaw;
            hit.seq = ++pvpHitSeq;
            ootmm::twos2h::QueueOutboundRawPacket(ootmm::presence::BuildPvpHitPacket(*seed, hit));
        }
        gPendingPvpHits.clear();
    }

    // Incoming PvP hits addressed to us: dedup by (attacker, seq); first read after boot only primes the seen-set.
    {
        static std::set<uint64_t> seenHits;
        static bool hitsPrimed = false;
        for (const ootmm::presence::PvpHit& hit : pvpHits) {
            if (hit.targetPlayer != seed->playerId) {
                continue;
            }
            const uint64_t key = (static_cast<uint64_t>(hit.sourcePlayer) << 32) | hit.seq;
            if (!seenHits.insert(key).second || !hitsPrimed || !gPvpEnabled) {
                continue;
            }
            if (player->invincibilityTimer == 0 && !(player->stateFlags1 & PLAYER_STATE1_DEAD)) {
                // Same call bosses use: knockback + damage + hurt reaction in one.
                Actor* source = &player->actor;
                if (const auto it = gPuppets.find(hit.sourcePlayer);
                    it != gPuppets.end() && it->second.actor != nullptr) {
                    source = it->second.actor;
                }
                const int damage = std::max(1, hit.damage);
                func_800B8D50(gPlayState, source, 6.0f, hit.yaw, 5.0f, static_cast<u32>(damage));
            }
        }
        hitsPrimed = true;
    }

    for (const ootmm::presence::PlayerPose& remote : roster) {
        if (remote.playerId == seed->playerId || remote.game != ootmm::Game::Mm ||
            remote.sceneId != gPlayState->sceneId) {
            continue;
        }
        PuppetSlot& slot = gPuppets[remote.playerId];
        if (slot.state == nullptr) {
            slot.state = std::make_unique<PuppetState>();
        }
        if (slot.actor == nullptr) {
            EnItem00* shell = CustomItem::Spawn(remote.pos[0], remote.pos[1], remote.pos[2], remote.yaw, 0, 0,
                                                (ActorFunc)PuppetActionFunc, (ActorFunc)PuppetDrawFunc);
            if (shell != nullptr) {
                slot.actor = &shell->actor;
                // Take the update over COMPLETELY: CustomItem00_Update is item logic — it
                // spins (shape.rot.y += 960), re-applies the display hover (shape.yOffset =
                // sin*150+1250 = the "floating" puppet) and, with no pickup flags set, never
                // calls the actionFunc at all (so the puppet neither moved nor animated).
                slot.actor->update = (ActorFunc)PuppetActionFunc;
                slot.actor->shape.yOffset = 0.0f;
                gStateByActor[slot.actor] = slot.state.get();
                Collider_InitCylinder(gPlayState, &slot.state->collider);
                Collider_SetCylinder(gPlayState, &slot.state->collider, slot.actor, &sPuppetCylinderInit);
                slot.state->colliderReady = true;
                slot.state->pvpCooldown = 0;
            }
        }
        if (slot.actor != nullptr) {
            ApplyPoseToPuppet(slot, gPlayState, remote);
            slot.staleTicks = 0;
            slot.lastSeq = remote.seq;
            // Nametag above the puppet (live-toggled from the launcher via roster meta).
            const std::string wanted = meta.showNames && !remote.clientName.empty()
                                           ? remote.clientName
                                           : (meta.showNames ? "Player " + std::to_string(remote.playerId) : "");
            if (wanted != slot.taggedName) {
                NameTag_RemoveAllForActor(slot.actor);
                if (!wanted.empty()) {
                    // Above the head (world.pos is at the feet; drawer adds +16) at a modest size (default reads huge).
                    NameTagOptions options = {};
                    options.tag = "ootmm_coop";
                    options.yOffset = 44;
                    options.scale = 0.35f;
                    NameTag_RegisterForActorWithOptions(slot.actor, wanted.c_str(), options);
                }
                slot.taggedName = wanted;
            }
        }
    }
    for (auto it = gPuppets.begin(); it != gPuppets.end();) {
        if (it->second.staleTicks > 60) { // ~3s at 20Hz: player left the scene / session
            DropPuppet(it->second);
            it = gPuppets.erase(it);
        } else {
            ++it;
        }
    }
}

void RegisterOotmm2s2hPresence() {
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnGameStateUpdate>([]() { PresenceTick(); });
    // Scene loads destroy every actor; drop the (now dangling) puppet pointers with them.
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSceneInit>([](s16 /*sceneId*/, s8 /*spawnNum*/) {
        gStateByActor.clear();
        for (auto& [id, slot] : gPuppets) {
            slot.actor = nullptr;
        }
        gPuppets.clear();
    });
}

} // namespace

// Same-scene teleport support (/teleport ... player-id=N): the target's last puppet position.
extern "C" int32_t Ootmm2s2hGetPuppetPosition(uint16_t playerId, float* outXyz) {
    const auto it = gPuppets.find(playerId);
    if (it == gPuppets.end() || it->second.actor == nullptr) {
        return 0;
    }
    outXyz[0] = it->second.actor->world.pos.x;
    outXyz[1] = it->second.actor->world.pos.y;
    outXyz[2] = it->second.actor->world.pos.z;
    return 1;
}

static RegisterShipInitFunc initFuncOotmm2s2hPresence(RegisterOotmm2s2hPresence);
