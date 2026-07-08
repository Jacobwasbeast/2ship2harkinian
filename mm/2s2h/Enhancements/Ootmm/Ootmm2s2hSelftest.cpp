// OoTMM MM-stage self-test: collect every MM check through the real pipeline on an isolated
// "<tag>_verify" save; verdict streams to the shared JSONL report.

#include "2s2h/Enhancements/Ootmm/Ootmm2s2hSession.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hBoot.h"
#include "2s2h/Enhancements/Ootmm/Ootmm2s2hGoal.h"
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"

#include "ootmm/Runtime.hpp"

#include <libultraship/bridge/consolevariablebridge.h>
#include <spdlog/spdlog.h>

#include <fstream>
#include <string>

extern "C" {
#include "variables.h"
// Delivery-failure accounting (Ootmm2s2hGrantAdapter.cpp).
int32_t Ootmm_SelftestDeliveryFailures(void);
}

extern "C" PlayState* gPlayState;

namespace {

enum class Phase {
    Disarmed,
    WaitingForGame,
    Collect,
    Drain,
    Done,
};

Phase gPhase = Phase::Disarmed;
std::string gReportPath;
int gFrameCounter = 0;
int gFailuresAtCollect = 0;

void Report(const std::string& line) {
    if (gReportPath.empty()) {
        return;
    }
    std::ofstream out(gReportPath, std::ios::app);
    out << line << "\n";
}

void FinishCollect() {
    const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
    const ootmm::Seed* seed = rt != nullptr ? rt->ActiveSeed() : nullptr;
    if (seed == nullptr) {
        gPhase = Phase::Done;
        return;
    }
    int incomplete = 0;
    std::string missing;
    for (const ootmm::ItemPlacement& p : seed->placements) {
        if (p.check.game != ootmm::Game::Mm) {
            continue;
        }
        if (!rt->IsCheckCompleted(ootmm::Game::Mm, p.check.id)) {
            ++incomplete;
            if (!missing.empty()) {
                missing += "\",\"";
            }
            missing += p.check.id;
        }
    }
    const int failures = Ootmm_SelftestDeliveryFailures() - gFailuresAtCollect;
    const int leftover = static_cast<int>(rt->QueuedItemCount());
    // Simulate Majora's kill; on a "verify" chain the OoT stage already recorded goal:oot_ganon.
    const std::string goal = seed->GetStringSetting("goal", "both");
    Ootmm_OnMajoraDefeated();
    const int goalComplete = Ootmm_IsGoalCompleteMm();
    const bool goalOk =
        (goal == "majora" || goal == "any" || goal == "both") ? goalComplete == 1 : true;
    const bool pass = incomplete == 0 && failures == 0 && leftover == 0 && goalOk;
    SPDLOG_INFO("[OoTMM-selftest] VERIFY (mm): {} incomplete, {} delivery failures, {} queued leftover, "
                "goal({})={} — {}",
                incomplete, failures, leftover, goal, goalComplete, pass ? "PASS" : "FAIL");
    Report("{\"event\":\"verifySummary\",\"game\":\"mm\",\"incomplete\":" + std::to_string(incomplete) +
           ",\"deliveryFailures\":" + std::to_string(failures) + ",\"queuedLeftover\":" + std::to_string(leftover) +
           ",\"goal\":\"" + goal + "\",\"goalComplete\":" + std::to_string(goalComplete) +
           ",\"pass\":" + (pass ? "true" : "false") +
           (missing.empty() ? std::string(",\"incompleteChecks\":[]}")
                            : std::string(",\"incompleteChecks\":[\"") + missing + "\"]}"));
    // Persist the run: native save + co-save ledger (FlushGameSave triggers the ledger hook).
    ootmm::twos2h::FlushGameSave();
    const std::string& statePath = ootmm::twos2h::RuntimeStatePath();
    if (!statePath.empty()) {
        ootmm::twos2h::ConfirmGrantsOnSave();
        ootmm::twos2h::SaveRuntimeStateToFile(std::filesystem::path(statePath));
    }
    gPhase = Phase::Done;
}

void OnFrame() {
    if (gPhase == Phase::Disarmed || gPhase == Phase::Done) {
        return;
    }
    if (!ootmm::twos2h::HasPcSeed() || gPlayState == nullptr) {
        return; // still on title / file select — the run starts once the save loads
    }
    switch (gPhase) {
        case Phase::WaitingForGame:
            // A few settle frames so the boot reconcile/regrants land first.
            if (++gFrameCounter >= 60) {
                gPhase = Phase::Collect;
            }
            break;
        case Phase::Collect:
            gFailuresAtCollect = Ootmm_SelftestDeliveryFailures();
            SPDLOG_INFO("[OoTMM-selftest] collection run: unlocking every MM check through the pipeline");
            Report("{\"event\":\"collectStart\",\"game\":\"mm\"}");
            ootmm::twos2h::OotmmUnlockAllChecks("mm");
            gFrameCounter = 0;
            gPhase = Phase::Drain;
            break;
        case Phase::Drain: {
            ootmm::twos2h::PumpQueuedItems(64);
            const ootmm::Runtime* rt = ootmm::twos2h::ActiveRuntime();
            if (rt != nullptr && rt->QueuedItemCount() == 0) {
                FinishCollect();
            } else if (++gFrameCounter > 3600) {
                Report("{\"event\":\"error\",\"message\":\"drain timeout: grant queue never emptied\"}");
                FinishCollect();
            }
            break;
        }
        default:
            break;
    }
}

void RegisterOotmm2s2hSelftest() {
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnGameStateUpdate>([]() {
        if (gPhase == Phase::Disarmed) {
            if (CVarGetInteger("gOotmm.Selftest", 0) == 0) {
                return;
            }
            const std::string mode = CVarGetString("gOotmm.SelftestMode", "audit");
            if (mode == "audit") {
                return; // MM has no observational sweep yet; only collection runs arm here
            }
            gReportPath = CVarGetString("gOotmm.SelftestReportPath", "");
            gFrameCounter = 0;
            gPhase = Phase::WaitingForGame;
            SPDLOG_INFO("[OoTMM-selftest] armed (mm collect) — report: {}", gReportPath);
        }
        OnFrame();
    });
}

} // namespace

static RegisterShipInitFunc initFuncOotmm2s2hSelftest(RegisterOotmm2s2hSelftest);
