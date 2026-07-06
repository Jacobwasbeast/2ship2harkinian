#pragma once

#include "ootmm/GrantApplier.hpp"

namespace ootmm::twos2h {

class TwoS2HGrantOperationAdapter final : public IGrantOperationAdapter {
  public:
    [[nodiscard]] Game ActiveGame() const override;
    void ApplyGrant(const ResolvedGrant& grant) override;
};

// Announce a collectible-path pickup whose item leaves this seat (another player's, or the local player's
// OoT-bound item); such items never reach ApplyGrant, so without this the pickup is silent. No-op for locally-delivered items.
void Ootmm2s2hAnnounceForeignPickup(const char* checkId);

} // namespace ootmm::twos2h
