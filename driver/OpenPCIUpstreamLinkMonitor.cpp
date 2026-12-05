#include <DriverKit/IOLib.h>
#include <DriverKit/OSMetaClass.h>
#include <PCIDriverKit/IOPCIDevice.h>
#include <PCIDriverKit/IOPCIFamilyDefinitions.h>
#include "OpenPCIUpstreamLinkMonitor.h"
#include "OpenPCIUpstreamLinkMonitorClient.h"

struct OpenPCIUpstreamLinkMonitorClient_IVars {
    IOPCIDevice *port;
};

kern_return_t IMPL(OpenPCIUpstreamLinkMonitorClient, Start)
{
    auto *monitor = OSDynamicCast(OpenPCIUpstreamLinkMonitor, provider);
    auto *port = monitor ? OSDynamicCast(IOPCIDevice, monitor->GetProvider()) : nullptr;
    if (!port) return kIOReturnNotAttached;
    auto status = Start(provider, SUPERDISPATCH);
    if (status != kIOReturnSuccess) return status;
    ivars = IONewZero(OpenPCIUpstreamLinkMonitorClient_IVars, 1);
    if (!ivars) return kIOReturnNoMemory;
    status = port->Open(this);
    if (status != kIOReturnSuccess) {
        IOSafeDeleteNULL(ivars, OpenPCIUpstreamLinkMonitorClient_IVars, 1);
        return status;
    }
    port->retain();
    ivars->port = port;
    return kIOReturnSuccess;
}

kern_return_t IMPL(OpenPCIUpstreamLinkMonitorClient, Stop)
{
    if (ivars) ivars->port->Close(this);
    return Stop(provider, SUPERDISPATCH);
}

void OpenPCIUpstreamLinkMonitorClient::free()
{
    if (ivars) {
        ivars->port->release();
        IOSafeDeleteNULL(ivars, OpenPCIUpstreamLinkMonitorClient_IVars, 1);
    }
    IOUserClient::free();
}

kern_return_t IMPL(OpenPCIUpstreamLinkMonitor, Start)
{
    auto *port = OSDynamicCast(IOPCIDevice, provider);
    if (!port) return kIOReturnUnsupported;
    // Diagnostic builds watch every tunneled switch downstream port.
    uint64_t cap = 0;
    uint16_t flags = UINT16_MAX;
    if (port->FindPCICapability(kIOPCICapabilityIDPCIExpress, 0, &cap) != kIOReturnSuccess ||
        cap < 0x40 || cap > 0xd0 || cap % 4)
        return kIOReturnUnsupported;
    port->ConfigurationRead16(static_cast<uint32_t>(cap + 2), &flags);
    if (flags == UINT16_MAX || ((flags >> 4) & 15u) != 6) return kIOReturnUnsupported;
    const auto status = Start(provider, SUPERDISPATCH);
    return status == kIOReturnSuccess ? RegisterService() : status;
}

kern_return_t IMPL(OpenPCIUpstreamLinkMonitor, NewUserClient)
{
    if (!connection) return kIOReturnBadArgument;
    *connection = nullptr;
    if (type) return kIOReturnUnsupported;
    IOService *service = nullptr;
    const auto status = Create(this, "OpenPCILinkMonitorClientProperties", &service);
    if (status != kIOReturnSuccess) return status;
    auto *client = OSDynamicCast(OpenPCIUpstreamLinkMonitorClient, service);
    if (!client) {
        if (service) service->release();
        return kIOReturnUnsupported;
    }
    *connection = client;
    return kIOReturnSuccess;
}

kern_return_t OpenPCIUpstreamLinkMonitorClient::ExternalMethod(uint64_t selector,
    IOUserClientMethodArguments *arguments, const IOUserClientMethodDispatch *, OSObject *, void *)
{
    if (selector || !arguments || arguments->scalarInputCount || !arguments->scalarOutput ||
        arguments->scalarOutputCount != 2)
        return kIOReturnBadArgument;
    if (!ivars) return kIOReturnNotAttached;
    auto *port = ivars->port;

    uint64_t capability = 0;
    const auto status = port->FindPCICapability(kIOPCICapabilityIDPCIExpress, 0, &capability);
    if (status != kIOReturnSuccess) return status;
    constexpr uint64_t linkControl = 0x10;
    constexpr uint64_t linkControl2 = 0x30;
    uint32_t link = UINT32_MAX;
    uint32_t link2 = UINT32_MAX;
    // Each dword contains Link Control followed by Link Status.
    port->ConfigurationRead32(capability + linkControl, &link);
    port->ConfigurationRead32(capability + linkControl2, &link2);
    if (link == UINT32_MAX || link2 == UINT32_MAX) return kIOReturnNotReady;
    arguments->scalarOutput[0] = link;
    arguments->scalarOutput[1] = link2;
    return kIOReturnSuccess;
}
