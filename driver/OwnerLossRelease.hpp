// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef EXTGPU_OWNER_LOSS_RELEASE_HPP
#define EXTGPU_OWNER_LOSS_RELEASE_HPP

#include <stdint.h>

namespace extgpu_driver {

/* Release of a function whose owner's connection ended while it still held the
 * claim (its process died, or it closed without a release). Nobody is left to
 * ask for a release, so the driver ends the ownership itself, in the order every
 * warm release uses:
 *
 *   bus mastering off -> interrupt sources drained -> function reset where the
 *   device advertises one -> device proven quiet -> DMA retired -> claim closed
 *
 * The ledger admits each step only after the one before it. A step that cannot
 * be proven ends the attempt: the function then stays quarantined, exactly as
 * it was before this release existed. DMA is never retired while the device
 * could still be a bus master.
 */
struct OwnerLossFacts {
    bool provider_stopping;      /* the PCI provider is going away: no PCI access */
    bool quarantined;            /* an earlier failure already holds the function */
    bool exclusive_claim;        /* this connection is the one opener, one claim reference */
    bool removal_session;        /* cold or surprise removal owns the retirement */
    bool release_in_flight;      /* an explicit warm release began and did not close */
    bool companion_held;         /* a group release holds the audio companion */
    bool dma_retirement_failed;  /* an earlier CompleteDMA failed: that mapping is unproven */
    bool irq_cancel_failed;      /* an earlier Cancel failed: that source is unproven */
};

inline bool owner_loss_release_eligible(const OwnerLossFacts &facts)
{
    return !facts.provider_stopping && !facts.quarantined && facts.exclusive_claim &&
        !facts.removal_session && !facts.release_in_flight && !facts.companion_held &&
        !facts.dma_retirement_failed && !facts.irq_cancel_failed;
}

struct OwnerLossRelease {
    enum Phase : uint8_t {
        idle = 0, master_disabled, interrupts_drained, reset_issued, quiet, dma_retired, closed, failed
    };
    uint8_t phase;
    bool reset_done;

    /* Bus mastering was read back as off on the exact function. */
    bool master_off(bool proven)
    {
        if (phase != idle) return false;
        phase = proven ? master_disabled : failed;
        return proven;
    }
    /* Every interrupt source was cancelled and its completion ran. */
    bool interrupts_off(bool proven)
    {
        if (phase != master_disabled) return false;
        phase = proven ? interrupts_drained : failed;
        return proven;
    }
    /* A function reset may only be issued on a function that is already quiet,
     * and only once. Its failure is not evidence that nothing happened. */
    bool arm_reset(bool quiet_before)
    {
        if (phase != interrupts_drained || reset_done) return false;
        if (!quiet_before) { phase = failed; return false; }
        phase = reset_issued;
        return true;
    }
    bool reset_returned(bool success)
    {
        if (phase != reset_issued || reset_done) return false;
        if (!success) { phase = failed; return false; }
        reset_done = true;
        return true;
    }
    /* The function answers with its identity, bus mastering off and no
     * transaction pending: after the reset, or without one when the device
     * advertises none. */
    bool verified_quiet(bool proven)
    {
        const bool admitted = phase == interrupts_drained || (phase == reset_issued && reset_done);
        if (!admitted) return false;
        phase = proven ? quiet : failed;
        return proven;
    }
    bool may_retire_dma() const { return phase == quiet; }
    bool dma_released(bool all_retired)
    {
        if (phase != quiet) return false;
        phase = all_retired ? dma_retired : failed;
        return all_retired;
    }
    bool may_close() const { return phase == dma_retired; }
    bool close()
    {
        if (phase != dma_retired) return false;
        phase = closed;
        return true;
    }
    /* The next owner may skip its own reset only after a verified one here. */
    bool trusted_quiescent() const { return phase == closed && reset_done; }
};

} // namespace extgpu_driver
#endif
