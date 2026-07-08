// OoTMM ocarina-button shuffle (MM side, mirror of OotmmSohOcarinaButtons.cpp): note buttons
// are items; filter the ocarina controller input (code_8019AF00.c) to drop un-owned notes.

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hOcarinaButtons.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"

#include "ootmm/Runtime.hpp"

#include <cstdint>
#include <string>

namespace {

// Standard N64 controller button bits.
constexpr uint32_t kBtnA = 0x8000, kBtnCUp = 0x0008, kBtnCDown = 0x0004, kBtnCLeft = 0x0002, kBtnCRight = 0x0001;

enum OwnedBit : uint8_t { OWN_A = 1, OWN_CUP = 2, OWN_CLEFT = 4, OWN_CRIGHT = 8, OWN_CDOWN = 16 };
uint8_t gOwned = 0;
int gActive = -1;

// sharedOcarinaButtons: an OoT button item also unlocks the same MM note (og OoTMM ORs both
// save masks on either add).
bool SharedButtons() {
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    return seed != nullptr && seed->GetBoolSetting("sharedOcarinaButtons");
}

bool IsMmButtonItem(const std::string& id) {
    return id.rfind("MM_BUTTON", 0) == 0 || (SharedButtons() && id.rfind("OOT_BUTTON", 0) == 0);
}

bool Active() {
    if (gActive < 0) {
        gActive = 0;
        const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
        const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
        if (seed != nullptr) {
            for (const ootmm::ItemPlacement& p : seed->placements) {
                if (IsMmButtonItem(p.item.id)) { gActive = 1; break; }
            }
        }
    }
    return gActive == 1;
}

void RebuildOwned() {
    gOwned = 0;
    gActive = -1;
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    if (seed == nullptr) return;
    for (const ootmm::ItemPlacement& p : seed->placements) {
        if (!IsMmButtonItem(p.item.id)) continue;
        if (rt->IsCheckCompleted(p.check.game, p.check.id)) Ootmm_GrantOcarinaButtonMm(p.item.id.c_str());
    }
    // Durable obtained set: starting items / regrants / multiworld deliveries are absent from local placements.
    for (const std::string& id : rt->ObtainedItemIds()) {
        if (IsMmButtonItem(id)) Ootmm_GrantOcarinaButtonMm(id.c_str());
    }
}

} // namespace

extern "C" void Ootmm_GrantOcarinaButtonMm(const char* itemId) {
    if (itemId == nullptr) return;
    std::string id = itemId;
    // Shared buttons: an OoT button grant unlocks the same MM note.
    if (id.rfind("OOT_BUTTON", 0) == 0 && SharedButtons()) {
        id = "MM_BUTTON" + id.substr(10);
    }
    if (id == "MM_BUTTON_A") gOwned |= OWN_A;
    else if (id == "MM_BUTTON_C_UP") gOwned |= OWN_CUP;
    else if (id == "MM_BUTTON_C_LEFT") gOwned |= OWN_CLEFT;
    else if (id == "MM_BUTTON_C_RIGHT") gOwned |= OWN_CRIGHT;
    else if (id == "MM_BUTTON_C_DOWN") gOwned |= OWN_CDOWN;
}

extern "C" uint32_t Ootmm_FilterOcarinaButtonsMm(uint32_t buttons) {
    if (!ootmm::twos2h::HasPcSeed() || !Active()) return buttons;
    if (!(gOwned & OWN_A)) buttons &= ~kBtnA;
    if (!(gOwned & OWN_CUP)) buttons &= ~kBtnCUp;
    if (!(gOwned & OWN_CDOWN)) buttons &= ~kBtnCDown;
    if (!(gOwned & OWN_CLEFT)) buttons &= ~kBtnCLeft;
    if (!(gOwned & OWN_CRIGHT)) buttons &= ~kBtnCRight;
    return buttons;
}

static void RegisterOotmm2s2hOcarinaButtons() {
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSaveLoad>([](s16 fileNum) {
        if (ootmm::twos2h::HasPcSeed()) RebuildOwned();
    });
}

static RegisterShipInitFunc initFuncOotmm2s2hOcarinaButtons(RegisterOotmm2s2hOcarinaButtons);
