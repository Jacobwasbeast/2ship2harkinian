#ifndef OOTMM_2S2H_GOAL_H
#define OOTMM_2S2H_GOAL_H

// C-callable shims for the OoTMM cross-game win condition, used by the MM decomp (z_boss_07.c).
// Boss-goal flags live in the shared runtime ledger, so goal "both" spans Ganon (OoT) and Majora (MM).

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Record that Majora has been defeated (durable: runtime ledger persisted immediately). No-op without a PC seed.
void Ootmm_OnMajoraDefeated(void);

// 1 when the seed's win condition (settings.goal: any/ganon/majora/both/triforce/triforce3) is satisfied. Always 1 without a PC seed.
int32_t Ootmm_IsGoalCompleteMm(void);

#ifdef __cplusplus
}
#endif

#endif // OOTMM_2S2H_GOAL_H
