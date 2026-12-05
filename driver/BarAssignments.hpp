#pragma once
#include <stddef.h>
#include <stdint.h>

namespace extgpu_driver {

/* The kernel's memory BAR assignments for one PCI function, parsed from the
 * IOPCIConfigurator "assigned-addresses" property. Native Apple Silicon cells
 * are five little-endian words: tag, base low, base high, size low, size high.
 * The tag carries relocatable, prefetchable and space bits, the function's
 * bus/device/function and the configuration register. Memory BARs and the
 * expansion ROM are accepted, I/O and configuration cells are skipped. The
 * ROM joins the overlap check and is never programmed. No vendor, device or
 * board is assumed. */
struct BarAssignments {
    static constexpr unsigned kMaxBars = 6;
    static constexpr unsigned kCellBytes = 20;
    static constexpr unsigned kRomRegister = 0x30;
    struct Range {
        uint64_t address = 0, size = 0;
        bool assigned = false, prefetchable = false, wide = false;
    };
    Range bars[kMaxBars];
    Range rom;

    static uint32_t word(const uint8_t *p)
    {
        return p[0] | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    static bool power_of_two(uint64_t value) { return value && !(value & (value - 1)); }

    bool parse(const uint8_t *bytes, size_t length, uint32_t bdf)
    {
        if (!bytes || !length || length % kCellBytes || length > 2 * (kMaxBars + 1) * kCellBytes ||
            (bdf & ~UINT32_C(0x00ffff00)))
            return false;
        BarAssignments candidate{};
        const Range *seen[kMaxBars + 1] = {};
        unsigned count = 0;
        for (size_t offset = 0; offset < length; offset += kCellBytes) {
            const auto *p = bytes + offset;
            const uint32_t tag = word(p);
            const unsigned reg = tag & 0xff;
            const uint32_t space = (tag >> 24) & 3; /* 2: 32-bit memory, 3: 64-bit memory */
            if ((tag & 0x00ffff00) != bdf || (tag & 0x1c000000)) return false;
            if (space < 2) continue;
            const uint64_t address = word(p + 4) | uint64_t(word(p + 8)) << 32;
            const uint64_t size = word(p + 12) | uint64_t(word(p + 16)) << 32;
            if (!address || !power_of_two(size) || address % size || address > UINT64_MAX - (size - 1u))
                return false;
            Range *range = nullptr;
            if (reg == kRomRegister) {
                range = &candidate.rom;
            } else {
                if (reg < 0x10 || reg > 0x24 || reg % 4) return false;
                range = &candidate.bars[(reg - 0x10) / 4];
            }
            if (range->assigned || count == kMaxBars + 1) return false;
            for (unsigned i = 0; i < count; ++i) {
                const Range &old = *seen[i];
                if (address < old.address + old.size && old.address < address + size) return false;
            }
            *range = {address, size, true, ((tag >> 30) & 1) != 0,
                      space == 3 || address + size - 1 > UINT32_MAX};
            seen[count++] = range;
        }
        /* A 64-bit BAR also occupies the following register. */
        for (unsigned i = 0; i < kMaxBars; ++i)
            if (candidate.bars[i].assigned && candidate.bars[i].wide &&
                (i + 1 == kMaxBars || candidate.bars[i + 1].assigned))
                return false;
        bool any = false;
        for (const auto &bar : candidate.bars) any = any || bar.assigned;
        if (!any) return false;
        *this = candidate;
        return true;
    }
};

}
