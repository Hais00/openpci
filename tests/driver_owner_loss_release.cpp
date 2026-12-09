// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "OwnerLossRelease.hpp"
#include <cstdio>
#include <cstdlib>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); std::exit(1); } } while (0)

int main()
{
    using namespace extgpu_driver;
    using Ledger = OwnerLossRelease;

    /* Only a live provider's single, undisturbed owner is released. */
    const OwnerLossFacts sound = {false, false, true, false, false, false, false, false};
    CHECK(owner_loss_release_eligible(sound));
    for (unsigned field = 0; field < 8; ++field) {
        OwnerLossFacts facts = sound;
        bool *flags[] = {&facts.provider_stopping, &facts.quarantined, &facts.exclusive_claim, &facts.removal_session,
                         &facts.release_in_flight, &facts.companion_held, &facts.dma_retirement_failed,
                         &facts.irq_cancel_failed};
        *flags[field] = !*flags[field];
        CHECK(!owner_loss_release_eligible(facts));
    }

    /* With a function reset: every step in order, none twice. */
    Ledger flr{};
    CHECK(!flr.may_retire_dma() && !flr.may_close() && !flr.close());
    CHECK(!flr.interrupts_off(true));           // not before bus mastering is off
    CHECK(!flr.arm_reset(true) && !flr.verified_quiet(true) && !flr.dma_released(true));
    CHECK(flr.master_off(true));
    CHECK(!flr.master_off(true));
    CHECK(!flr.arm_reset(true));                // interrupts may still fire
    CHECK(!flr.may_retire_dma());
    CHECK(flr.interrupts_off(true));
    CHECK(!flr.may_retire_dma());               // quiet not proven yet
    CHECK(flr.arm_reset(true));
    CHECK(!flr.arm_reset(true));                // one reset only
    CHECK(!flr.verified_quiet(true));           // the reset has not returned
    CHECK(flr.reset_returned(true));
    CHECK(!flr.reset_returned(true));
    CHECK(!flr.may_retire_dma());
    CHECK(flr.verified_quiet(true));
    CHECK(flr.may_retire_dma() && !flr.may_close());
    CHECK(!flr.close());                        // DMA still mapped
    CHECK(flr.dma_released(true));
    CHECK(!flr.may_retire_dma() && flr.may_close());
    CHECK(!flr.trusted_quiescent());
    CHECK(flr.close());
    CHECK(!flr.close());
    CHECK(flr.trusted_quiescent());

    /* Without a reset (the device advertises none): quiet is still required,
     * and the next owner is not told the function was reset. */
    Ledger plain{};
    CHECK(plain.master_off(true) && plain.interrupts_off(true));
    CHECK(plain.verified_quiet(true));
    CHECK(!plain.arm_reset(true));              // too late for a reset
    CHECK(plain.dma_released(true) && plain.close());
    CHECK(!plain.trusted_quiescent());

    /* Any unproven step ends the attempt for good; DMA stays mapped. */
    Ledger a{};
    CHECK(!a.master_off(false));
    CHECK(a.phase == Ledger::failed && !a.interrupts_off(true) && !a.may_retire_dma() && !a.may_close());
    Ledger b{};
    CHECK(b.master_off(true) && !b.interrupts_off(false));
    CHECK(b.phase == Ledger::failed && !b.arm_reset(true) && !b.verified_quiet(true) && !b.may_retire_dma());
    Ledger c{};
    CHECK(c.master_off(true) && c.interrupts_off(true));
    CHECK(!c.arm_reset(false));                 // transactions pending: no reset
    CHECK(c.phase == Ledger::failed && !c.verified_quiet(true) && !c.may_retire_dma());
    Ledger d{};
    CHECK(d.master_off(true) && d.interrupts_off(true) && d.arm_reset(true));
    CHECK(!d.reset_returned(false));            // a failed reset proves nothing
    CHECK(d.phase == Ledger::failed && !d.verified_quiet(true) && !d.may_retire_dma() && !d.trusted_quiescent());
    Ledger e{};
    CHECK(e.master_off(true) && e.interrupts_off(true) && e.arm_reset(true) && e.reset_returned(true));
    CHECK(!e.verified_quiet(false));            // the function did not come back quiet
    CHECK(e.phase == Ledger::failed && !e.may_retire_dma() && !e.dma_released(true) && !e.close());
    Ledger f{};
    CHECK(f.master_off(true) && f.interrupts_off(true) && f.verified_quiet(true));
    CHECK(!f.dma_released(false));              // one CompleteDMA failed
    CHECK(f.phase == Ledger::failed && !f.may_close() && !f.close());
    return 0;
}
