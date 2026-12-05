#pragma once
#include <DriverKit/IOLib.h>
#include <PCIDriverKit/IOPCIDevice.h>
#include <PCIDriverKit/IOPCIFamilyDefinitions.h>
#include <os/log.h>

/* Every external GPU link runs at the fastest rate that the GPU and its
 * upstream port both support, with ASPM off on both ends. The rate is read
 * from the device; the upstream port refuses targets it cannot reach. */
inline void openpci_maximize_link(IOPCIDevice *pci, const char *role)
{
    uint64_t cap = 0, registry = 0;
    pci->GetRegistryEntryID(&registry);
    const auto found = pci->FindPCICapability(kIOPCICapabilityIDPCIExpress, 0, &cap);
    if (found != kIOReturnSuccess || cap < 0x40 || cap > 0xd0 || cap % 4) {
        os_log(OS_LOG_DEFAULT, "OpenPCI link role=%{public}s provider=%#llx skipped=capability status=%#x offset=%#llx",
               role, registry, found, cap);
        return;
    }
    uint16_t flags = UINT16_MAX;
    uint32_t link_cap = UINT32_MAX, link_cap2 = 0;
    pci->ConfigurationRead16(static_cast<uint32_t>(cap + 2), &flags);
    pci->ConfigurationRead32(static_cast<uint32_t>(cap + 0x0c), &link_cap);
    if (flags == UINT16_MAX || link_cap == UINT32_MAX) {
        os_log(OS_LOG_DEFAULT, "OpenPCI link role=%{public}s provider=%#llx skipped=config flags=%#x link_cap=%#x",
               role, registry, flags, link_cap);
        return;
    }
    unsigned top = link_cap & 15u;
    if ((flags & 15u) >= 2) {
        pci->ConfigurationRead32(static_cast<uint32_t>(cap + 0x2c), &link_cap2);
        const uint32_t speeds = link_cap2 == UINT32_MAX ? 0 : (link_cap2 >> 1) & 0x7fu;
        for (unsigned bit = 7; bit > 0; --bit)
            if (speeds & (1u << (bit - 1))) { top = bit; break; }
    }
    if (top > kPCILinkSpeed_32_GTs) top = kPCILinkSpeed_32_GTs;
    const auto aspm = pci->SetASPMState(kIOPCILinkControlASPMBitsDisabled);
    /* An upstream port advertises no rate above its own Target Link Speed.
     * Raise it to the maximum before the retrain. The field is standard and
     * sticky; a port that hardwires it ignores the write. */
    uint16_t control2 = UINT16_MAX;
    unsigned own_target = 0;
    if ((flags & 15u) >= 2) {
        pci->ConfigurationRead16(static_cast<uint32_t>(cap + 0x30), &control2);
        if (control2 != UINT16_MAX) {
            own_target = control2 & 15u;
            if (own_target != top)
                pci->ConfigurationWrite16(static_cast<uint32_t>(cap + 0x30),
                                          static_cast<uint16_t>((control2 & ~15u) | top));
        }
    }
    IOPCILinkSpeed before{};
    const auto beforeStatus = pci->GetLinkSpeed(&before);
    kern_return_t set = kIOReturnUnsupported;
    unsigned target = top;
    bool retrained = false;
    for (; target > 0; --target) {
        const bool retrain = beforeStatus == kIOReturnSuccess && static_cast<unsigned>(before) < target;
        set = pci->SetLinkSpeed(static_cast<IOPCILinkSpeed>(target), retrain);
        if (set == kIOReturnSuccess) { retrained = retrain; break; }
    }
    /* The retrain completes asynchronously. Give the new rate a bounded time
     * to settle so the first user of the device does not race a speed change.
     * A device that only raises its rate itself, once its own firmware runs,
     * stays at the lower rate here and reports it. */
    IOPCILinkSpeed after{};
    auto afterStatus = pci->GetLinkSpeed(&after);
    unsigned waited_ms = 0;
    while (retrained && waited_ms < 200 &&
           !(afterStatus == kIOReturnSuccess && static_cast<unsigned>(after) >= target)) {
        IOSleep(20);
        waited_ms += 20;
        afterStatus = pci->GetLinkSpeed(&after);
    }
    uint16_t vendor = UINT16_MAX;
    pci->ConfigurationRead16(0, &vendor);
    os_log(OS_LOG_DEFAULT,
           "OpenPCI link role=%{public}s provider=%#llx aspm_disable=%#x device_max_gen=%u own_target=%u before_gen=%d before_read=%#x target_gen=%u set_status=%#x retrained=%d waited_ms=%u after_gen=%d after_read=%#x vendor=%#x",
           role, registry, aspm, top, own_target, before, beforeStatus, target, set, retrained, waited_ms,
           after, afterStatus, vendor);
}
