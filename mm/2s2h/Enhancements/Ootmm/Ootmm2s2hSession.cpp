#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hBoot.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hGoal.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hGrantAdapter.h"
#include "ootmm/AnchorBridge.hpp"
#include "ootmm/FilePacketBridge.hpp"
#include "ootmm/NativePortSession.hpp"
#include "Rando/StaticData/StaticData.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include <libultraship/bridge/consolevariablebridge.h>

#include <spdlog/spdlog.h>

#include <exception>
#include <string_view>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ootmm::twos2h {
namespace {

class BufferingNetworkAdapter final : public INetworkAdapter {
  public:
    std::vector<NetworkEvent> Drain() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<NetworkEvent> events;
        events.swap(events_);
        return events;
    }

    void SendEvent(const NetworkEvent& event) override {
        std::lock_guard<std::mutex> lock(mutex_);
        events_.push_back(event);
    }

  private:
    std::mutex mutex_;
    std::vector<NetworkEvent> events_;
};

TwoS2HGrantOperationAdapter gGrantAdapter;
BufferingNetworkAdapter gNetworkAdapter;
std::unique_ptr<NativePortSession> gSession;
std::filesystem::path gFileBridgeInboxPath;
uintmax_t gFileBridgeInboxOffset = 0;
// True until the first inbox drain: every (re)boot re-reads the whole inbox; live server orders must not re-execute during catch-up.
bool gFileBridgeInboxCatchUp = true;

NativePortSession& Session() {
    if (!gSession) {
        gSession = std::make_unique<NativePortSession>(gGrantAdapter, gNetworkAdapter, NativePort::TwoShip2Harkinian);
    }
    return *gSession;
}

} // namespace

bool LoadPcSeedFile(const std::filesystem::path& path) {
    try {
        Session().LoadSeedFile(path);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool HasPcSeed() {
    return gSession != nullptr && gSession->HasSeed();
}

void NotifyCheckCollected(const std::string& checkId) {
    if (!HasPcSeed()) {
        return;
    }

    try {
        Session().OnCheckCollected(Game::Mm, checkId);
    } catch (const std::exception&) {
    }
}

// --- Goal / win condition ------------------------------------------------------------------
// Mirror of the OoT side: boss-goal flags live in the runtime ledger, serialized in the shared
// state file, so a goal like "both" spans Ganon (OoT) and Majora (MM).

void OotmmUnlockAllChecks(const std::string& scope) {
    if (!HasPcSeed()) {
        return;
    }
    const Runtime* runtime = ActiveRuntime();
    const Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return;
    }
    const bool wantOot = scope != "mm";
    const bool wantMm = scope != "oot";
    const std::size_t queuedBefore = Session().GetRuntime().QueuedItemCount();
    for (const ItemPlacement& placement : seed->placements) {
        if (placement.check.game == Game::Oot && !wantOot) {
            continue;
        }
        if (placement.check.game == Game::Mm && !wantMm) {
            continue;
        }
        if (runtime->IsCheckCompleted(placement.check.game, placement.check.id)) {
            continue;
        }
        try {
            // Full pipeline for either game's checks regardless of running port; foreign items are
            // held for their engine, flushed to the relay by the outbox pump.
            Session().OnCheckCollected(placement.check.game, placement.check.id);
        } catch (const std::exception&) {
        }
    }
    const std::size_t queuedAfter = Session().GetRuntime().QueuedItemCount();
    if (queuedAfter > queuedBefore) {
        OotmmAddSilentReplayBudget(queuedAfter - queuedBefore);
    }
}

// Defined in Ootmm2s2hEntrances.cpp: executes a server /teleport destination locally.
extern "C" void Ootmm2s2h_ExecuteTeleportDest(const char* dest);

extern "C" void Ootmm_OnMajoraDefeated(void) {
    if (!HasPcSeed()) {
        return;
    }
    ootmm::Runtime& runtime = Session().GetRuntime();
    if (runtime.IsItemGranted("goal:mm_majora")) {
        return;
    }
    runtime.MarkItemGranted("goal:mm_majora");
    // Persist immediately: the flag must survive a quit during the cycle-restart warp (unconfirmed
    // grants replay on load, so an early persist is safe).
    const std::string& statePath = RuntimeStatePath();
    if (!statePath.empty()) {
        SaveRuntimeStateToFile(std::filesystem::path(statePath));
    }
}

extern "C" int32_t Ootmm_IsGoalCompleteMm(void) {
    if (!HasPcSeed()) {
        return 1;
    }
    const ootmm::Runtime& runtime = Session().GetRuntime();
    const ootmm::Seed* seed = runtime.ActiveSeed();
    if (seed == nullptr) {
        return 1;
    }
    const std::string goal = seed->GetStringSetting("goal", "both");
    const bool ganon = runtime.IsItemGranted("goal:oot_ganon");
    const bool majora = runtime.IsItemGranted("goal:mm_majora");
    if (goal == "any") return (ganon || majora) ? 1 : 0;
    if (goal == "ganon") return ganon ? 1 : 0;
    if (goal == "majora") return majora ? 1 : 0;
    if (goal == "both") return (ganon && majora) ? 1 : 0;
    if (goal == "triforce") {
        const int need = seed->GetIntSetting("triforceGoal", 20);
        const std::size_t owned = runtime.CountGrantedItemIdOnce("OOT_TRIFORCE") +
                                  runtime.CountGrantedItemIdOnce("MM_TRIFORCE") +
                                  runtime.CountGrantedItemIdOnce("SHARED_TRIFORCE");
        return owned >= static_cast<std::size_t>(need > 0 ? need : 1) ? 1 : 0;
    }
    if (goal == "triforce3") {
        const auto has = [&](const char* a, const char* b, const char* c) {
            return runtime.CountGrantedItemIdOnce(a) + runtime.CountGrantedItemIdOnce(b) +
                       runtime.CountGrantedItemIdOnce(c) >
                   0;
        };
        return (has("OOT_TRIFORCE_POWER", "MM_TRIFORCE_POWER", "SHARED_TRIFORCE_POWER") &&
                has("OOT_TRIFORCE_COURAGE", "MM_TRIFORCE_COURAGE", "SHARED_TRIFORCE_COURAGE") &&
                has("OOT_TRIFORCE_WISDOM", "MM_TRIFORCE_WISDOM", "SHARED_TRIFORCE_WISDOM"))
                   ? 1
                   : 0;
    }
    SPDLOG_WARN("[OoTMM] unknown goal setting '{}' — treating the goal as complete", goal);
    return 1;
}

// 2S2H RandoCheckId -> OoTMM checkId, filled by SyncSeedToRandoSaveChecks (see header).
static std::unordered_map<RandoCheckId, std::string> gRcToCheckId;
// Reverse view of checkIds the native 2S2H rando path owns; xflag fallback layers consult it so
// each check is dropped/delivered by exactly one owner.
static std::unordered_set<std::string> gNativeOwnedCheckIds;

void RegisterRcToCheckId(RandoCheckId rc, const std::string& checkId) {
    gRcToCheckId[rc] = checkId;
    gNativeOwnedCheckIds.insert(checkId);
}

void ClearRcToCheckIdMap() {
    gRcToCheckId.clear();
    gNativeOwnedCheckIds.clear();
}

bool CheckHasNativeRc(const std::string& checkId) {
    return gNativeOwnedCheckIds.count(checkId) != 0;
}

const std::string* CheckIdForRc(RandoCheckId rc) {
    const auto it = gRcToCheckId.find(rc);
    return it != gRcToCheckId.end() ? &it->second : nullptr;
}

const ootmm::ItemPlacement* OotmmPlacementForRc(RandoCheckId rc) {
    const std::string* checkId = CheckIdForRc(rc);
    if (checkId == nullptr) {
        return nullptr;
    }
    const ootmm::Runtime* rt = ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    return seed != nullptr ? seed->FindPlacement(ootmm::Game::Mm, *checkId) : nullptr;
}

// Single display name for an OoTMM placement, shared by every shop/NPC textbox; static keeps the C string alive.
static const char* PlacementDisplayName(const ootmm::ItemPlacement& p) {
    const ootmm::Runtime* rt = ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    static std::string result;
    result = !p.item.name.empty() ? p.item.name : p.item.id;
    if (seed != nullptr) {
        // og progressive naming parity: announce the level the shared hookshot resolves to.
        if (p.item.id == "SHARED_HOOKSHOT" && rt != nullptr) {
            result = rt->CountGrantedItemId("SHARED_HOOKSHOT") == 0 ? "Hookshot" : "Longshot";
        }
        // og cloakTraps: every text surface names the DISGUISE, never the trap.
        if (p.item.id.find("_TRAP_") != std::string::npos) {
            const std::string& visualId = OotmmVisualItemId(p, *seed);
            if (visualId != p.item.id) {
                for (const ootmm::ItemPlacement& q : seed->placements) {
                    if (q.item.id == visualId && !q.item.name.empty()) {
                        result = q.item.name;
                        break;
                    }
                }
            }
        }
    }
    return result.c_str();
}

const char* OotmmShopItemName(RandoCheckId rc) {
    const ootmm::ItemPlacement* p = OotmmPlacementForRc(rc);
    if (p == nullptr) {
        return nullptr;
    }
    return PlacementDisplayName(*p);
}

const char* OotmmCheckItemNameById(const char* checkId) {
    if (checkId == nullptr) {
        return nullptr;
    }
    const ootmm::Runtime* rt = ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    const ootmm::ItemPlacement* p = seed != nullptr ? seed->FindPlacement(ootmm::Game::Mm, checkId) : nullptr;
    if (p == nullptr) {
        return nullptr;
    }
    return PlacementDisplayName(*p);
}

bool OotmmIsFastBuyItemId(const std::string& itemId) {
    // Strip the game prefix so OOT_/MM_/SHARED_ variants match one list (og isItemFastBuy).
    std::string suffix = itemId;
    for (const char* prefix : { "OOT_", "MM_", "SHARED_" }) {
        if (suffix.rfind(prefix, 0) == 0) {
            suffix = suffix.substr(std::string(prefix).size());
            break;
        }
    }
    static const std::unordered_set<std::string> kFastBuy = {
        // og item_buy_fast.c, both games' GI lists merged by suffix.
        "RECOVERY_HEART", "STICK", "STICKS_5", "STICKS_10", "NUT", "NUTS_5", "NUTS_5_ALT", "NUTS_10", "BOMB",
        "BOMBS_5", "BOMBS_10", "BOMBS_20", "BOMBS_30", "BOMBCHU", "BOMBCHU_5", "BOMBCHU_10", "BOMBCHU_20", "ARROWS_5",
        "ARROWS_10", "ARROWS_30", "ARROWS_40", "DEKU_SEEDS_5", "DEKU_SEEDS_30", "RUPEE_GREEN", "RUPEE_BLUE",
        "RUPEE_RED", "RUPEE_PURPLE", "RUPEE_HUGE", "RUPEE_SILVER", "RUPEE_GOLD", "POTION_RED", "POTION_GREEN",
        "POTION_BLUE", "FISH", "BUGS", "BLUE_FIRE", "POE", "BIG_POE", "FAIRY", "FAIRY_BIG", "MILK", "CHATEAU",
        "MAGIC_JAR_SMALL", "MAGIC_JAR_LARGE",
    };
    return kFastBuy.count(suffix) != 0;
}

namespace {
std::unordered_set<std::string> gPresentedCheckIds;
} // namespace

void OotmmMarkCheckPresented(const std::string& checkId) {
    if (!checkId.empty()) {
        gPresentedCheckIds.insert(checkId);
        // A live pickup means the load-time replay queue has drained; drop any leftover silence
        // budget so a count mismatch can never swallow a real pickup's presentation.
        OotmmClearSilentReplayBudget();
    }
}

bool OotmmConsumeCheckPresented(const std::string& checkId) {
    return !checkId.empty() && gPresentedCheckIds.erase(checkId) != 0;
}

void NotifyRandomizerCheckCollected(RandoCheckId check) {
    // Prefer the checkId recorded at sync time: a check resolved by physical identity or the curated
    // map has a 2S2H name that is not an OoTMM alias, so the name path below silently misses.
    const auto rev = gRcToCheckId.find(check);
    if (rev != gRcToCheckId.end()) {
        NotifyCheckCollected(rev->second);
        return;
    }
    const auto it = Rando::StaticData::Checks.find(check);
    if (it == Rando::StaticData::Checks.end()) {
        return;
    }

    NotifyCheckCollected(it->second.name);
}

namespace {
bool gLinkAdultInMm = false;
} // namespace

void SetLinkAdultInMm(bool adult) {
    gLinkAdultInMm = adult;
}

bool IsLinkAdultInMm() {
    return gLinkAdultInMm;
}

std::optional<uint32_t> FindNativeEntranceOverride(uint32_t entranceIndex) {
    if (!HasPcSeed()) {
        return std::nullopt;
    }

    const EntranceMapping* entrance = Session().FindEntranceOverride(Game::Mm, entranceIndex);
    if (entrance == nullptr || entrance->toGame != Game::Mm || !entrance->toNativeId.has_value() ||
        *entrance->toNativeId > 0xFFFFu) {
        return std::nullopt;
    }

    return *entrance->toNativeId;
}

std::optional<uint32_t> FindMmEntranceOverrideRaw(uint32_t entranceId) {
    if (!HasPcSeed()) {
        return std::nullopt;
    }

    // Unlike FindNativeEntranceOverride this keeps EXTENDED targets (>0xFFFF); caller resolves them
    // through ResolveMmEntrance.
    const EntranceMapping* entrance = Session().FindEntranceOverride(Game::Mm, entranceId);
    if (entrance == nullptr || entrance->toGame != Game::Mm || !entrance->toNativeId.has_value()) {
        return std::nullopt;
    }

    return *entrance->toNativeId;
}

bool QueueRemoteGiveItemJson(const std::string& jsonText) {
    return HasPcSeed() && Session().OnRemoteGiveItemJson(jsonText);
}

std::size_t PumpQueuedItems(std::size_t maxItems) {
    return HasPcSeed() ? Session().PumpQueuedItems(maxItems) : 0;
}

std::vector<NetworkEvent> DrainOutboundEvents() {
    return gNetworkAdapter.Drain();
}

std::vector<std::string> DrainOutboundAnchorPackets() {
    const Runtime* runtime = ActiveRuntime();
    const Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return {};
    }

    std::vector<std::string> packets;
    for (const NetworkEvent& event : DrainOutboundEvents()) {
        const std::vector<std::string> eventPackets = anchor::BuildPacketsForEvent(*seed, event);
        packets.insert(packets.end(), eventPackets.begin(), eventPackets.end());
    }
    return packets;
}

// Raw packet lines (PvP hits, ...) queued by other systems for the next outbox flush.
static std::vector<std::string> gOutboundRawPackets;

void QueueOutboundRawPacket(std::string packet) {
    gOutboundRawPackets.push_back(std::move(packet));
}

std::size_t PumpFilePacketBridge(const std::filesystem::path& inboxPath, const std::filesystem::path& outboxPath) {
    std::size_t processed = 0;

    try {
        if (!outboxPath.empty()) {
            std::vector<std::string> outbound = DrainOutboundAnchorPackets();
            outbound.insert(outbound.end(), std::make_move_iterator(gOutboundRawPackets.begin()),
                            std::make_move_iterator(gOutboundRawPackets.end()));
            gOutboundRawPackets.clear();
            processed += AppendPacketLines(outboxPath, outbound);
        }

        if (!inboxPath.empty() && HasPcSeed()) {
            if (inboxPath != gFileBridgeInboxPath) {
                gFileBridgeInboxPath = inboxPath;
                gFileBridgeInboxOffset = 0;
                gFileBridgeInboxCatchUp = true;
            }

            const bool catchUp = gFileBridgeInboxCatchUp;
            gFileBridgeInboxCatchUp = false;
            FilePacketReadResult inbound = ReadPacketLines(inboxPath, gFileBridgeInboxOffset);
            gFileBridgeInboxOffset = inbound.nextOffset;
            for (const std::string& packet : inbound.packets) {
                // Server /teleport orders (addressed + dest-resolved by the launcher) execute
                // directly; they are not items. LIVE only: never replay past teleports on the catch-up drain.
                if (packet.find("\"OOTMM_TELEPORT\"") != std::string::npos) {
                    const size_t key = packet.find("\"dest\":\"");
                    if (!catchUp && key != std::string::npos) {
                        const size_t start = key + 8;
                        const size_t end = packet.find('"', start);
                        if (end != std::string::npos) {
                            Ootmm2s2h_ExecuteTeleportDest(packet.substr(start, end - start).c_str());
                            ++processed;
                        }
                    }
                    continue;
                }
                // Server /unlock-all order (addressed by the launcher): complete every scoped check
                // through the normal collection pipeline. Not an item packet.
                if (packet.find("\"OOTMM_ADMIN_UNLOCK_ALL\"") != std::string::npos) {
                    const size_t key = packet.find("\"game\":\"");
                    std::string scope = "all";
                    if (key != std::string::npos) {
                        const size_t start = key + 8;
                        const size_t end = packet.find('"', start);
                        if (end != std::string::npos) {
                            scope = packet.substr(start, end - start);
                        }
                    }
                    if (!catchUp) { // live order only — never re-run on the boot catch-up drain
                        OotmmUnlockAllChecks(scope);
                        ++processed;
                    }
                    continue;
                }
                if (QueueRemoteGiveItemJson(packet)) {
                    ++processed;
                }
            }
        }
    } catch (const std::exception&) {
    }

    return processed;
}

const Runtime* ActiveRuntime() {
    return HasPcSeed() ? &Session().GetRuntime() : nullptr;
}

Runtime* ActiveRuntimeMutable() {
    return HasPcSeed() ? &Session().GetRuntime() : nullptr;
}

std::string ActiveSeedTag() {
    const Runtime* runtime = ActiveRuntime();
    const Seed* seed = runtime ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return {};
    }
    // Prefer the settings hash (stable per-seed id in the artifact filename), else seed id; keep
    // only filesystem-safe characters.
    const std::string& source = !seed->settingsHash.empty() ? seed->settingsHash : seed->seedId;
    std::string tag;
    for (const char c : source) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (ok) {
            tag.push_back(c);
        }
        if (tag.size() >= 32) {
            break;
        }
    }
    // Multiworld seeds share one settingsHash across players; without this their saves collide in
    // "saves/ootmm-<tag>". Mirrors SeedSessionKey in the launcher.
    if (seed->playerCount > 1) {
        tag += "_p" + std::to_string(seed->playerId);
    }
    // Verify/collect self-test runs isolate on a sibling tag so a real playthrough of the same seed is never touched (mirror of SoH).
    const char* mode = CVarGetString("gOotmm.SelftestMode", "audit");
    if (CVarGetInteger("gOotmm.Selftest", 0) != 0 && mode != nullptr && std::string_view(mode) != "audit") {
        tag += "_verify";
    }
    return tag;
}

void EnableStandalonePersistence() {
    // The coordinator owns persistence when it booted this process.
    if (CoordinatorActive() || !HasPcSeed()) {
        return;
    }
    static bool enabled = false;
    if (enabled) {
        return;
    }
    enabled = true;
    const std::string tag = ActiveSeedTag();
    if (tag.empty()) {
        return;
    }
    // Per-seed ledger beside the per-seed native saves ("saves" is 2s2h's exe-relative root).
    const std::filesystem::path stateDir = std::filesystem::path("saves") / ("ootmm-" + tag);
    std::error_code ec;
    std::filesystem::create_directories(stateDir, ec);
    const std::string statePath = (stateDir / "state.json").string();
    SPDLOG_INFO("[OoTMM] standalone persistence enabled: {}", statePath);
    RestoreRuntimeStateFromFile(std::filesystem::path(statePath));
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSaveLoad>(
        [](s16 /*fileNum*/) { ReconcileRuntimeOnLoad(); });
    GameInteractor::Instance->RegisterGameHook<GameInteractor::AfterEndOfCycleSave>([statePath]() {
        if (HasPcSeed()) {
            ConfirmGrantsOnSave();
            SaveRuntimeStateToFile(std::filesystem::path(statePath));
        }
    });
}

void RestoreRuntimeStateFromFile(const std::filesystem::path& statePath) {
    if (!HasPcSeed() || statePath.empty()) {
        return;
    }
    std::ifstream input(statePath, std::ios::binary);
    if (!input) {
        return;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    const std::string text = buffer.str();
    if (text.empty()) {
        return;
    }
    try {
        Session().GetRuntime().RestoreState(text);
        // Shared-item parity: re-grant the MM_* copies of SHARED_* capabilities collected in OoT for
        // carried-over completed checks. Idempotent across reboots via the runtime delivery set.
        const std::size_t shared = Session().GetRuntime().RegrantSharedPersistentItems(Game::Mm);
        // Cross-game parity: an MM-bound item placed in an OoT check is held there and queued in MM
        // form now. Idempotent across reboots via the delivery set.
        const std::size_t crossGame = Session().GetRuntime().RegrantCrossGamePendingItems(Game::Mm);
        // RE-deliveries already announced where collected. This is the PRIMARY boot path; the
        // OnSaveLoad reconcile runs after and would budget 0, so grant the silent budget here or the
        // whole batch re-presents on every game switch.
        OotmmAddSilentReplayBudget(shared + crossGame);
    } catch (const std::exception&) {
    }
}

void SaveRuntimeStateToFile(const std::filesystem::path& statePath) {
    if (!HasPcSeed() || statePath.empty()) {
        return;
    }
    try {
        const std::string text = Session().GetRuntime().SerializeState();
        std::ofstream output(statePath, std::ios::binary | std::ios::trunc);
        output << text;
    } catch (const std::exception&) {
    }
}

void ConfirmGrantsOnSave() {
    if (!HasPcSeed()) {
        return;
    }
    // Clear the unconfirmed set now that a native save made every grant durable. MUST run before the
    // ledger is persisted, else a confirmed grant persists as "unconfirmed" and replays (double-grant).
    Session().GetRuntime().ConfirmGrants();
}

namespace {
// Grants queued by the load-time reconcile are RE-deliveries; presenting them again jams the
// get-item event queue and swallows real pickups. The reconcile counts what it queued and that many
// grants apply silently; FIFO queue order lines the budget up with the replays.
std::size_t gSilentReplayBudget = 0;
} // namespace

bool OotmmConsumeSilentReplayGrant() {
    if (gSilentReplayBudget == 0) {
        return false;
    }
    --gSilentReplayBudget;
    return true;
}

void OotmmClearSilentReplayBudget() {
    gSilentReplayBudget = 0;
}

void OotmmAddSilentReplayBudget(std::size_t count) {
    gSilentReplayBudget += count;
}

void ReconcileRuntimeOnLoad() {
    if (!HasPcSeed()) {
        return;
    }
    // Replay any grant recorded but never confirmed by a native save onto the freshly loaded save so
    // the item isn't lost. Steady state is empty (every persist follows a save+confirm) -> no-op.
    try {
        const std::size_t replayed = Session().GetRuntime().ReconcileUnconfirmedGrants();
        if (replayed > 0) {
            SPDLOG_WARN("[OoTMM] Save-load reconcile: replayed {} unconfirmed grant(s) the save had lost",
                        replayed);
        }
        // Re-run the idempotent shared / cross-game regrants against the current in-memory runtime.
        const std::size_t shared = Session().GetRuntime().RegrantSharedPersistentItems(Game::Mm);
        const std::size_t crossGame = Session().GetRuntime().RegrantCrossGamePendingItems(Game::Mm);
        gSilentReplayBudget += replayed + shared + crossGame;
    } catch (const std::exception&) {
    }
}

std::optional<CrossGameTransition> FindCrossGameTransition(uint32_t fromNativeId) {
    if (!HasPcSeed()) {
        return std::nullopt;
    }
    const EntranceMapping* entrance = Session().FindEntranceOverride(Game::Mm, fromNativeId);
    if (entrance == nullptr || !entrance->IsCrossGame()) {
        return std::nullopt;
    }
    return CrossGameTransition{ entrance->fromGame, entrance->toGame, entrance->to, entrance->toNativeId };
}

bool EmitCrossGameTransition(const CrossGameTransition& transition, const std::filesystem::path& statePath,
                             const std::filesystem::path& outboxPath) {
    if (!HasPcSeed() || outboxPath.empty()) {
        return false;
    }
    // Flush MM's native save BEFORE emitting the transition packet: the launcher kills this process
    // when it reads the packet, so the flush must persist MM-local progress first (else every MM->OoT
    // switch loses it). Reloaded on the next return to MM via OotmmBootIntoEntrance.
    FlushGameSave();
    // Confirm grants synchronously so the ledger persisted next records them confirmed, not as
    // replayable "pending" (which the load reconcile would double-grant).
    Session().GetRuntime().ConfirmGrants();
    SaveRuntimeStateToFile(statePath);

    const Runtime* runtime = ActiveRuntime();
    const Seed* seed = runtime != nullptr ? runtime->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        return false;
    }

    const std::string packet = anchor::BuildCrossGameTransitionPacket(*seed, transition);
    return AppendPacketLines(outboxPath, { packet }) > 0;
}

} // namespace ootmm::twos2h
