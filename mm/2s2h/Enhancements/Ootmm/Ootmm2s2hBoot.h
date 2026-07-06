#pragma once

#include "ootmm/Types.hpp"

#include <cstdint>
#include <optional>

namespace ootmm::twos2h {

// Reads the coordinator's BootConfig (path in the OOTMM_BOOT_CONFIG environment
// variable) once at startup: points the OoTMM bridge CVars at the coordinator's
// files, loads the seed, restores shared progress, and records the boot game plus
// an optional spawn entrance. No-op when launched standalone.
void InitOotmmCoordinator();

[[nodiscard]] bool CoordinatorActive();
// True when the port may expose its debug / cheats / enhancements menus. Standalone
// runs always may; coordinator sessions only when the launcher's runtime manager
// explicitly opted in (BootConfig.allowDebugMenus) so players cannot cheat mid-seed.
[[nodiscard]] bool CoordinatorAllowDebugMenus();
[[nodiscard]] Game CoordinatorBootGame();
[[nodiscard]] std::optional<uint32_t> CoordinatorBootEntrance();
// OoT Link's age carried by the handoff packet (0 = adult, 1 = child), when the seed's
// crossAge lets the age persist into MM. nullopt when standalone or not provided.
[[nodiscard]] std::optional<uint32_t> CoordinatorOotAge();

// Call from the entrance-transition hook. If fromNativeEntrance is a foreign
// (cross-game) load zone, persists progress, signals the coordinator to switch
// to OoT, and returns true (the caller must NOT perform the normal MM transition).
[[nodiscard]] bool HandleCrossGameTransition(uint32_t fromNativeEntrance);

// Synchronously flush the live MM SaveContext to the persistent owl-save slot so a
// cross-game handoff out of MM does not lose MM-local progress. Must be called while
// gPlayState is valid (during Play); a no-op otherwise. Pairs with the load-on-boot in
// OotmmBootIntoEntrance.
void FlushGameSave();

// The coordinator's runtime-state (ledger) file path for this session; empty when
// launched standalone. Lets features persist the ledger outside the save hooks
// (e.g. recording the Majora goal flag the moment the boss dies).
[[nodiscard]] const std::string& RuntimeStatePath();

} // namespace ootmm::twos2h
