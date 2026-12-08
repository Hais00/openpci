#pragma once
#include <extgpu/extgpu_driver_abi.h>

namespace extgpu_driver {
struct ResetFunction {
    uint64_t registry;
    uint32_t vendor, device, class_code;
    uint8_t bus, slot, function;
};

/* A group reset domain is recognized from topology: a display-class
 * function 0 and an HDA function 1 of the same vendor on one slot. The
 * trusted host additionally proves that they are the only functions below
 * their bridge. No vendor, device or board table applies. */
struct PCIResetScope {
    uint64_t bridge, display, audio;
    bool valid_ids() const
    {
        return bridge && display && audio && bridge != display &&
            bridge != audio && display != audio;
    }
    bool matches(const PCIResetScope &other) const
    {
        return bridge == other.bridge && display == other.display && audio == other.audio;
    }
    bool is_pair(const ResetFunction &gpu, const ResetFunction &hda) const
    {
        return valid_ids() && gpu.registry == display && hda.registry == audio &&
            gpu.bus == hda.bus && gpu.slot == hda.slot && gpu.function == 0 && hda.function == 1 &&
            (gpu.class_code >> 16) == 0x03 && (hda.class_code >> 8) == 0x0403 &&
            gpu.vendor == hda.vendor && gpu.vendor && gpu.vendor != 0xffff;
    }
};

constexpr bool is_group_release_selector(uint64_t selector)
{
    return selector == EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP ||
        selector == EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_35 ||
        selector == EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37 ||
        selector == EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_QUIESCE;
}

/* Each receipt number reads the release that used the matching number. */
constexpr uint64_t group_release_for_receipt(uint64_t selector)
{
    return selector == EXTGPU_SELECTOR_GROUP_RELEASE_RECEIPT ? EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP :
        selector == EXTGPU_SELECTOR_GROUP_RELEASE_RECEIPT_ALIAS_36 ? EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_35 :
        selector == EXTGPU_SELECTOR_GROUP_RELEASE_RECEIPT_ALIAS_38 ? EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37 : 0;
}
}
