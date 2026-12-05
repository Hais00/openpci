#include <DriverKit/OSMetaClass.h>
#include <DriverKit/OSCollections.h>
#include <PCIDriverKit/IOPCIDevice.h>
#include <PCIDriverKit/IOPCIFamilyDefinitions.h>
#include <os/log.h>
#include "OpenPCIUpstreamLink.h"
#include "LinkPolicy.hpp"

/* PCIe port type from an IOPCIExpressCapabilities value, or -1. */
static int port_type(OSObject *value)
{
    auto *number = OSDynamicCast(OSNumber, value);
    return number != nullptr ? static_cast<int>((number->unsigned32BitValue() >> 4) & 15u) : -1;
}

/* Some GPUs carry their own PCIe switch, so the external link belongs to the
 * switch upstream port rather than to the display function. Recognize it from
 * topology: a tunnelled switch upstream port whose nearest PCI ancestor is a
 * tunnelled switch downstream port, i.e. a switch nested below the enclosure's
 * Thunderbolt controller. The controller's own ports are left alone. Missing
 * provider properties leave the link as it is. */
static bool nested_switch_upstream_port(OpenPCIUpstreamLink *service)
{
    OSArray *chain = nullptr;
    if (service->CopyProviderProperties(nullptr, &chain) != kIOReturnSuccess || !chain) return false;
    bool self_seen = false, nested = false;
    for (uint32_t i = 0; i < chain->getCount(); ++i) {
        auto *entry = OSDynamicCast(OSDictionary, chain->getObject(i));
        if (!entry) continue;
        const int type = port_type(entry->getObject("IOPCIExpressCapabilities"));
        if (type < 0) continue;
        const bool tunneled = entry->getObject("IOPCITunnelled") == kOSBooleanTrue;
        if (!self_seen) {
            self_seen = type == 5 && tunneled;
            if (!self_seen) break;
            continue;
        }
        nested = type == 6 && tunneled;
        break;
    }
    chain->release();
    return nested;
}

kern_return_t IMPL(OpenPCIUpstreamLink, Start)
{
    auto *switchPort = OSDynamicCast(IOPCIDevice, provider);
    if (!switchPort) return kIOReturnUnsupported;
    const auto status = Start(provider, SUPERDISPATCH);
    if (status != kIOReturnSuccess) return status;
    uint64_t registryID = 0;
    switchPort->GetRegistryEntryID(&registryID);
    if (!nested_switch_upstream_port(this)) {
        os_log(OS_LOG_DEFAULT, "OpenPCI upstream link provider=%#llx not_a_nested_switch=1", registryID);
        return kIOReturnUnsupported;
    }
    // Configuration access needs the open provider. The port stays open until
    // Stop: closing it would switch off its memory and bus-master forwarding
    // while the GPU behind it is in use.
    const auto opened = switchPort->Open(this, 0);
    if (opened != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, "OpenPCI upstream link provider=%#llx open_status=%#x", registryID, opened);
        return kIOReturnUnsupported;
    }
    // PCIDriverKit targets the port's parent for link training.
    openpci_maximize_link(switchPort, "switch_upstream");
    return RegisterService();
}

kern_return_t IMPL(OpenPCIUpstreamLink, Stop)
{
    if (auto *switchPort = OSDynamicCast(IOPCIDevice, provider)) switchPort->Close(this, 0);
    return Stop(provider, SUPERDISPATCH);
}
