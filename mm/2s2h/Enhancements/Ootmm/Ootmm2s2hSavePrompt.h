#ifndef OOTMM_2S2H_SAVE_PROMPT_H
#define OOTMM_2S2H_SAVE_PROMPT_H

// C-callable shims for the OoTMM save mechanic in MM (used by the kaleido overlay, a C file).
// OoTMM sessions get an OoT-style pause save: B on the pause menu opens the vanilla save prompt,
// the save persists via the pause-save (owl-slot + pauseSaveEntrance) path, and afterwards a real
// in-game three-choice prompt offers Continue / Return to Spawn / Quit to Menu.

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// True while an OoTMM coordinator session is active: the pause-save mechanic is forced on
// (equivalent to gEnhancements.Saving.PauseSave) regardless of the user's standalone CVar.
bool Ootmm2s2h_PauseSaveActive(void);

// True while an OoTMM PC seed is loaded — a C-callable HasPcSeed() for decomp actor files.
bool Ootmm2s2h_HasPcSeed(void);

// Queue the post-save options prompt; it opens once the pause menu has fully closed.
void Ootmm2s2h_QueueSaveOptionsPrompt(void);

#ifdef __cplusplus
}
#endif

#endif // OOTMM_2S2H_SAVE_PROMPT_H
