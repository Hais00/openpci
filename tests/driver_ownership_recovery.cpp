#include "OwnershipRecovery.hpp"
#include "WarmVMRelease.hpp"
#include "BarAssignments.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); std::exit(1); } } while (0)

int main()
{
    using extgpu_driver::preserves_pristine_claim;
    for (uint64_t selector = 0; selector <= EXTGPU_SELECTOR_RETIRE_INTERRUPTS; ++selector) {
        const bool observational = selector == EXTGPU_SELECTOR_QUERY_PROTOCOL ||
            selector == EXTGPU_SELECTOR_GET_IDENTITY || selector == EXTGPU_SELECTOR_GET_BAR_INFO ||
            selector == EXTGPU_SELECTOR_CLAIM || selector == EXTGPU_SELECTOR_RELEASE_OWNER;
        CHECK(preserves_pristine_claim(selector, nullptr, 0) == observational);
    }
    using Ledger = extgpu_driver::WarmVMRelease;
    const extgpu_driver::WarmVMKey key = {71, 0x40000000, 0x20000000};
    Ledger warm{};
    CHECK(!warm.advance(Ledger::reset_verified));
    CHECK(!warm.begin(key, 0));
    CHECK(warm.begin(key, 42));
    CHECK(!warm.begin(key, 42));
    CHECK(!warm.advance(Ledger::dma_retired)); // Cannot free when reset outcome is unknown.
    CHECK(!warm.key.matches({72, key.registration, key.bytes}));
    CHECK(!warm.key.matches({71, key.registration, key.bytes - 16384}));
    CHECK(!warm.arm_reset(true)); // No reset before both masters are disabled.
    CHECK(!warm.advance(Ledger::draining));
    CHECK(warm.advance(Ledger::quiescing));
    CHECK(!warm.arm_reset(true)); // The owner is known and command reads may still be pending.
    CHECK(warm.advance(Ledger::draining));
    CHECK(!warm.arm_reset(false));
    CHECK(warm.phase == Ledger::draining);
    CHECK(!warm.advance(Ledger::armed));
    CHECK(warm.arm_reset(true));
    CHECK(!warm.arm_reset(true)); // Only one reset on this ticket.
    CHECK(!warm.advance(Ledger::reset_verified));
    CHECK(warm.advance(Ledger::reset_returned));
    CHECK(!warm.advance(Ledger::dma_retired)); // A native reset return alone does not release RAM.
    CHECK(warm.advance(Ledger::reset_verified));
    CHECK(!warm.advance(Ledger::closed)); // CompleteDMA ACK is required.
    CHECK(warm.advance(Ledger::dma_retired));
    CHECK(warm.advance(Ledger::closed));
    CHECK(warm.key.matches(key) && warm.pci_registry == 42);
    CHECK(!warm.advance(Ledger::closed));
    const extgpu_driver::PCIResetScope scope{40, 41, 42};
    constexpr uint32_t group = EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP;
    CHECK(!warm.has_group_release_receipt(key, scope, group));
    Ledger startup{};
    CHECK(!startup.begin({71, 1, 0}, scope.display, scope, group));
    CHECK(startup.begin({71, 0, 0}, scope.display, scope, group));
    CHECK(!startup.has_group_release_receipt({71, 0, 0}, scope, group));
    CHECK(!startup.key.matches(key));
    Ledger paired{};
    CHECK(!paired.begin(key, scope.display, {40, 41, 41}, group)); // A pair needs three distinct services.
    CHECK(!paired.has_group_release_receipt(key, scope, group));
    CHECK(paired.begin(key, scope.display, scope, group));
    CHECK(!paired.advance(Ledger::draining)); // No retryable quiesce while audio Open is unproven.
    CHECK(paired.advance(Ledger::quiescing));
    CHECK(!paired.arm_reset(true));
    CHECK(paired.advance(Ledger::draining));
    CHECK(!paired.has_group_release_receipt(key, scope, group));
    CHECK(paired.arm_reset(true));
    CHECK(paired.advance(Ledger::reset_returned));
    CHECK(paired.advance(Ledger::reset_verified));
    CHECK(paired.advance(Ledger::dma_retired));
    CHECK(!paired.has_group_release_receipt(key, scope, group));
    CHECK(paired.advance(Ledger::closed));
    CHECK(paired.has_group_release_receipt(key, scope, group));
    // A receipt reads only the release number that produced it.
    CHECK(!paired.has_group_release_receipt(key, scope, EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_35));
    CHECK(!paired.has_group_release_receipt(key, scope, EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37));
    CHECK(!paired.has_group_release_receipt(key, scope, EXTGPU_SELECTOR_WARM_RELEASE_VM_FLR));
    CHECK(!paired.has_group_release_receipt({72, key.registration, key.bytes}, scope, group));
    CHECK(!paired.has_group_release_receipt({71, key.registration + 16384, key.bytes}, scope, group));
    CHECK(!paired.has_group_release_receipt({71, key.registration, key.bytes - 16384}, scope, group));
    CHECK(!paired.has_group_release_receipt(key, {40, 41, 43}, group));
    Ledger alias{};
    CHECK(alias.begin(key, scope.display, scope, EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37));
    CHECK(alias.advance(Ledger::quiescing) && alias.advance(Ledger::draining) && alias.arm_reset(true));
    CHECK(alias.advance(Ledger::reset_returned) && alias.advance(Ledger::reset_verified));
    CHECK(alias.advance(Ledger::dma_retired) && alias.advance(Ledger::closed));
    CHECK(alias.has_group_release_receipt(key, scope, EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37));
    CHECK(!alias.has_group_release_receipt(key, scope, group));
    // The quiesced release (no bus reset) keeps the same ledger and its own receipt.
    Ledger quiesced{};
    CHECK(quiesced.begin(key, scope.display, scope, EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_QUIESCE));
    CHECK(quiesced.advance(Ledger::quiescing) && quiesced.advance(Ledger::draining) && quiesced.arm_reset(true));
    CHECK(quiesced.advance(Ledger::reset_returned) && quiesced.advance(Ledger::reset_verified));
    CHECK(quiesced.advance(Ledger::dma_retired) && quiesced.advance(Ledger::closed));
    CHECK(quiesced.has_group_release_receipt(key, scope, EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_QUIESCE));
    CHECK(!quiesced.has_group_release_receipt(key, scope, group));
    for (uint64_t selector = 0; selector < 64; ++selector) {
        const bool release = selector == group || selector == EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_35 ||
            selector == EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37 ||
            selector == EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_QUIESCE;
        CHECK(extgpu_driver::is_group_release_selector(selector) == release);
    }
    CHECK(extgpu_driver::group_release_for_receipt(EXTGPU_SELECTOR_GROUP_RELEASE_RECEIPT) == group);
    CHECK(extgpu_driver::group_release_for_receipt(EXTGPU_SELECTOR_GROUP_RELEASE_RECEIPT_ALIAS_36) ==
          EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_35);
    CHECK(extgpu_driver::group_release_for_receipt(EXTGPU_SELECTOR_GROUP_RELEASE_RECEIPT_ALIAS_38) ==
          EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37);
    CHECK(extgpu_driver::group_release_for_receipt(group) == 0);
    Ledger probe{};
    const extgpu_driver::WarmVMKey probe_key = {71, 0, 0};
    CHECK(!probe.begin({71, 0x40000000, 0x20000000}, scope.display, scope, EXTGPU_SELECTOR_PROBE_GROUP_WARM_RESET));
    CHECK(probe.begin(probe_key, scope.display, scope, EXTGPU_SELECTOR_PROBE_GROUP_WARM_RESET));
    CHECK(probe.advance(Ledger::quiescing));
    CHECK(probe.advance(Ledger::draining));
    CHECK(probe.arm_reset(true));
    CHECK(probe.advance(Ledger::reset_returned));
    CHECK(probe.advance(Ledger::reset_verified));
    CHECK(probe.advance(Ledger::dma_retired));
    CHECK(probe.advance(Ledger::closed));
    CHECK(!probe.has_group_release_receipt(probe_key, scope, group));

    // The reset domain follows topology alone. Any vendor and device pass.
    for (const uint32_t vendor : {0x0001u, 0x1234u, 0xabcdu, 0xfffeu}) {
        const extgpu_driver::ResetFunction gpu{41, vendor, vendor ^ 0x5a5a, 0x030000, 5, 0, 0};
        extgpu_driver::ResetFunction audio{42, vendor, vendor ^ 0xa5a5, 0x040300, 5, 0, 1};
        CHECK(scope.is_pair(gpu, audio));
        extgpu_driver::ResetFunction other = gpu;
        other.class_code = 0x038000; // Any display subclass.
        CHECK(scope.is_pair(other, audio));
        other.class_code = 0x020000;
        CHECK(!scope.is_pair(other, audio));
        other = gpu;
        other.function = 1;
        CHECK(!scope.is_pair(other, audio));
        extgpu_driver::ResetFunction hda = audio;
        hda.bus++;
        CHECK(!scope.is_pair(gpu, hda));
        hda = audio;
        hda.slot++;
        CHECK(!scope.is_pair(gpu, hda));
        hda = audio;
        hda.function = 2;
        CHECK(!scope.is_pair(gpu, hda));
        hda = audio;
        hda.registry++;
        CHECK(!scope.is_pair(gpu, hda));
        hda = audio;
        hda.vendor ^= 1; // Both functions belong to one device.
        CHECK(!scope.is_pair(gpu, hda));
        hda = audio;
        hda.class_code = 0x040100; // Not an HDA controller.
        CHECK(!scope.is_pair(gpu, hda));
        CHECK(!scope.is_pair(audio, gpu));
    }
    for (const uint32_t absent : {0x0000u, 0xffffu}) {
        const extgpu_driver::ResetFunction gpu{41, absent, 1, 0x030000, 5, 0, 0};
        const extgpu_driver::ResetFunction audio{42, absent, 2, 0x040300, 5, 0, 1};
        CHECK(!scope.is_pair(gpu, audio));
    }
    CHECK(!scope.matches({43, 41, 42}));
    const extgpu_driver::PCIResetScope incomplete{40, 41, 0};
    const extgpu_driver::ResetFunction display{41, 1, 1, 0x030000, 5, 0, 0}, hda{0, 1, 2, 0x040300, 5, 0, 1};
    CHECK(!incomplete.is_pair(display, hda));

    using Assignments = extgpu_driver::BarAssignments;
    // Native Apple Silicon cells observed on a physical GPU: two prefetchable
    // windows, a register BAR and the expansion ROM.
    uint32_t assignments[] = {
        0xc2050010, 0xc0000000, 0, 0x10000000, 0,
        0xc2050018, 0xd0000000, 0, 0x00200000, 0,
        0x82050024, 0x80100000, 0, 0x00080000, 0,
        0x82050030, 0x80180000, 0, 0x00020000, 0,
    };
    auto bytes = reinterpret_cast<uint8_t *>(assignments);
    Assignments bars{};
    CHECK(bars.parse(bytes, sizeof assignments, 0x00050000));
    CHECK(bars.bars[0].assigned && bars.bars[0].address == 0xc0000000 && bars.bars[0].size == 0x10000000);
    CHECK(bars.bars[0].prefetchable && !bars.bars[0].wide);
    CHECK(bars.bars[2].address == 0xd0000000 && bars.bars[2].prefetchable);
    CHECK(bars.bars[5].address == 0x80100000 && !bars.bars[5].prefetchable);
    CHECK(!bars.bars[1].assigned && !bars.bars[3].assigned && !bars.bars[4].assigned);
    CHECK(bars.rom.assigned && bars.rom.address == 0x80180000);
    CHECK(!bars.parse(bytes, sizeof assignments - 1, 0x00050000));
    CHECK(!bars.parse(bytes, sizeof assignments, 0x00060000));
    CHECK(!bars.parse(bytes, sizeof assignments, 0x01050000)); // Not a bus/device/function.
    CHECK(!bars.parse(nullptr, sizeof assignments, 0x00050000));
    assignments[16] = 0x80100000;
    CHECK(!bars.parse(bytes, sizeof assignments, 0x00050000)); // Overlapping ROM.
    assignments[16] = 0x80180000;
    assignments[8] = 0x00300000;
    CHECK(!bars.parse(bytes, sizeof assignments, 0x00050000)); // Size is not a power of two.
    assignments[8] = 0x00200000;
    assignments[6] = 0xd0100000;
    CHECK(!bars.parse(bytes, sizeof assignments, 0x00050000)); // Misaligned base.
    assignments[6] = 0xd0000000;
    assignments[5] = 0xc2050010;
    CHECK(!bars.parse(bytes, sizeof assignments, 0x00050000)); // One register assigned twice.
    assignments[5] = 0xc2050018;
    assignments[5] |= 0x04000000;
    CHECK(!bars.parse(bytes, sizeof assignments, 0x00050000)); // Unknown tag bits.
    assignments[5] = 0xc205002c;
    CHECK(!bars.parse(bytes, sizeof assignments, 0x00050000)); // Not a BAR register.
    assignments[5] = 0xc2050018;
    CHECK(bars.parse(bytes, sizeof assignments, 0x00050000));

    // A window above 4 GiB occupies the following register as well.
    uint32_t wide[] = {
        0xc3050010, 0x00000000, 0x4, 0x40000000, 0,
        0x81050020, 0x00001000, 0, 0x00000100, 0, // I/O is skipped.
        0x82050024, 0x80100000, 0, 0x00040000, 0,
    };
    auto wide_bytes = reinterpret_cast<uint8_t *>(wide);
    CHECK(bars.parse(wide_bytes, sizeof wide, 0x00050000));
    CHECK(bars.bars[0].wide && bars.bars[0].address == UINT64_C(0x400000000) && !bars.bars[4].assigned);
    wide[5] = 0xc2050014;
    wide[6] = 0x80000000;
    wide[8] = 0x00001000;
    CHECK(!bars.parse(wide_bytes, sizeof wide, 0x00050000)); // Register 0x14 belongs to BAR0.
    wide[5] = 0xc3050024;
    wide[10] = 0xc3050024;
    CHECK(!bars.parse(wide_bytes, sizeof wide, 0x00050000)); // BAR5 has no following register.
    const uint32_t io_only[] = {0x81050020, 0x00001000, 0, 0x00000100, 0};
    CHECK(!bars.parse(reinterpret_cast<const uint8_t *>(io_only), sizeof io_only, 0x00050000));
    CHECK(!preserves_pristine_claim(UINT64_MAX, nullptr, 0));
    const uint64_t widths[] = {0, 1, 2, 3, 4, 8, UINT64_MAX};
    for (uint64_t width : widths) {
        for (uint64_t offset = 0; offset <= 68; ++offset) {
            const uint64_t inputs[] = {offset, width};
            const bool expected = (width == 1 || width == 2 || width == 4) &&
                offset < 64 && offset + width <= 64 && offset % width == 0;
            CHECK(preserves_pristine_claim(EXTGPU_SELECTOR_CONFIG_READ, inputs, 2) == expected);
            CHECK(!preserves_pristine_claim(EXTGPU_SELECTOR_CONFIG_READ, inputs, 1));
        }
        const uint64_t overflow[] = {UINT64_MAX, width};
        CHECK(!preserves_pristine_claim(EXTGPU_SELECTOR_CONFIG_READ, overflow, 2));
    }
    std::puts("PASS claim history, BAR assignment bounds, topology reset domain and warm release ledger; no hardware");
}
