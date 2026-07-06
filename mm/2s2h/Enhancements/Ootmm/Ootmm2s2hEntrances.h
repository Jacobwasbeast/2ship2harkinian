#ifndef OOTMM_2S2H_ENTRANCES_H
#define OOTMM_2S2H_ENTRANCES_H

// OoTMM MM extended-entrance resolver — 2S2H port of OoTMM mm/play/play.c
// applyCustomEntrance / applyGrottoExit / entrGrottoExit.
// Overrides are keyed by native MM entrance value except generic/cow grottos and their exits,
// which get extended ids:
//   - grotto entries 0x10000..0x1000C (generic) and 0x1000D/0x1000E (cow)
//   - grotto exits   0x10100..0x10117
// Everything else has a unique native id and passes through untouched.

#include <cstdint>
#include <optional>

struct PlayState;

namespace ootmm::twos2h {

// Vanilla OoTMM transition id when it differs from play->nextEntrance: a generic/cow grotto ENTRY
// (nextEntrance is the shared 0x1440/0x14A0 type) or a grotto EXIT (respawnFlag==4). nullopt otherwise.
std::optional<uint32_t> ComputeMmExtendedSourceId(PlayState* play);

// Resolve an OoTMM MM entrance id (possibly extended) to the native next-entrance value,
// applying grotto side effects (content bits, exit respawn point) like OoTMM's applyCustomEntrance.
int32_t ResolveMmEntrance(uint32_t id, PlayState* play);

// Keep in-grotto context durable (mirror of OoT's "oot.grottoExit" fix): respawn[UNK_3] +
// cow-grotto variant are session-only, so a save inside a grotto lost the way out on relaunch (the
// "wrong grotto / void" bug). MaintainMmGrottoContext (per-frame) snapshots into the runtime ledger
// while in the grotto scene; RestoreMmGrottoContext (on save load) restores it.
void MaintainMmGrottoContext(PlayState* play);
void RestoreMmGrottoContext();

} // namespace ootmm::twos2h

#endif // OOTMM_2S2H_ENTRANCES_H
