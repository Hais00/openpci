// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Included once by VFIOUserPCIDriver.cpp, after the owner authorization and
// MMIO bounds checks. No transport selector ever accepts an MMIO address or
// value from a subordinate client.

static constexpr uint64_t openpci_render_features = EXTGPU_CAP_RENDER_CLIENT
#if OPENPCI_EXPERIMENTAL_RENDER_NOTIFY32
    | EXTGPU_CAP_RENDER_NOTIFY32
#endif
    ;

struct OpenPCIRenderClient_IVars {
    DriverLock operation;
    VFIOUserPCIDriver *driver;
    IOBufferMemoryDescriptor *statusPage;
    extgpu_driver::RenderClient client;
    uint64_t negotiatedGeneration, negotiatedEpoch;
    bool joined;
};

static kern_return_t render_status(extgpu_driver::RenderResult result)
{
    using R = extgpu_driver::RenderResult;
    switch (result) {
    case R::success:     return kIOReturnSuccess;
    case R::invalid:     return kIOReturnBadArgument;
    case R::denied:      return kIOReturnNotPermitted;
    case R::unavailable: return kIOReturnNotReady;
    case R::unsupported: return kIOReturnUnsupported;
    case R::absent:      return kIOReturnNotFound;
    case R::exhausted:   return kIOReturnNoResources;
    }
    return kIOReturnError;
}

static bool render_scalars(const IOUserClientMethodArguments *args)
{
    return args && args->scalarInput && args->scalarOutput && !args->completion &&
        !args->structureInput && !args->structureInputDescriptor && !args->structureOutput &&
        !args->structureOutputDescriptor && !args->structureOutputMaximumSize;
}

// The render process needs permission to open this user client, never the
// owner's hypervisor entitlement. The owner additionally authenticates the
// peer on its private IPC channel before accepting the JOIN challenge.
static bool render_peer_entitled(OpenPCIRenderClient *peer)
{
    OSDictionary *dict = nullptr;
    if (peer->CopyClientEntitlements(&dict) != kIOReturnSuccess || !dict) {
        OSSafeReleaseNULL(dict);
        return false;
    }
    auto *access = OSDynamicCast(OSArray, dict->getObject("com.apple.developer.driverkit.userclient-access"));
    bool allowed = false;
    if (access) {
        for (unsigned i = 0; i < access->getCount(); ++i) {
            auto *name = OSDynamicCast(OSString, access->getObject(i));
            if (name && name->isEqualTo(EXTGPU_DRIVER_BUNDLE_ID)) {
                allowed = true;
                break;
            }
        }
    }
#ifdef OPENPCI_TRUSTED_CLIENT_TEAM
    auto *team = OSDynamicCast(OSString, dict->getObject("com.apple.developer.team-identifier"));
    allowed = allowed || (team && team->isEqualTo(OPENPCI_STRINGIFY(OPENPCI_TRUSTED_CLIENT_TEAM)));
#endif
    dict->release();
    return allowed;
}

// The caller holds the owner's operation lock. Only the authenticated,
// live exclusive owner can enroll or change the rights of its subordinates.
static kern_return_t openpci_render_owner(VFIOUserPCIDriverUserClient *owner, VFIOUserPCIDriver *driver,
                                          uint64_t selector, IOUserClientMethodArguments *args)
{
    using namespace extgpu_driver;
    if (!render_scalars(args) || !render_shape(selector, args->scalarInputCount, args->scalarOutputCount))
        return kIOReturnBadArgument;
    if (selector == EXTGPU_SELECTOR_RENDER_JOIN || selector == EXTGPU_SELECTOR_RENDER_SIGNAL)
        return kIOReturnNotPermitted;
    const auto *in = args->scalarInput;
    auto *out = args->scalarOutput;
    auto &session = *owner->ivars;
    if (!session.authFullVM || !session.authProbeUsed || !session.barMappingIssued ||
        session.authBarRetired || session.authProbeChallenge[2] != in[0] || session.ownerReleased ||
        session.surpriseArmed || !openpci_hypervisor_client_entitled(owner))
        return kIOReturnNotPermitted;
    auto &provider = *driver->ivars;
    ProviderLock device(&provider.stateLock);
    const auto check = openpci_owner_status_locked(owner, driver, in[0]);
    if (check != kIOReturnSuccess) return check;
    auto &clients = provider.render;
    if (selector == EXTGPU_SELECTOR_RENDER_DRAIN)
        return render_status(clients.retire(in[0], in[1], out));
    if (selector == EXTGPU_SELECTOR_RENDER_REVOKE || selector == EXTGPU_SELECTOR_RENDER_STATUS)
        return render_status(clients.inspect(in[0], in[1], selector == EXTGPU_SELECTOR_RENDER_REVOKE, out));
    // A render connection never admits another DMA byte, nor can this
    // feature be used in a session with a mapper-only or oversized budget.
    if (!session.dmaByteBudget || session.dmaByteBudget > (UINT64_C(2047) << 20) ||
        session.dmaRetirementFailuresPending || session.irqCancelFailure != kIOReturnSuccess) {
        clients.drain();
        return kIOReturnNotReady;
    }
    if (selector == EXTGPU_SELECTOR_RENDER_ENABLE) {
        const auto result = clients.enable(in[0]);
        if (result == RenderResult::success) { out[0] = in[0]; out[1] = clients.epoch; }
        return render_status(result);
    }
    if (selector != EXTGPU_SELECTOR_RENDER_AUTHORIZE) return kIOReturnUnsupported;
    const RenderAction action{in[4], in[5], in[6], in[7]};
    return render_status(clients.authorize(in[0], in[1], {in[2], in[3]}, action, out,
        [&](const RenderAction &a) {
#if OPENPCI_EXPERIMENTAL_RENDER_NOTIFY32
            auto *pci = vfio_user_get_pci_device(driver);
            if (!pci || openpci_validate_mmio(driver, owner, pci, a.index, a.offset, 4) != kIOReturnSuccess ||
                !render_target_matches(provider.mmioBoundsCache, reinterpret_cast<uintptr_t>(pci), in[0], a))
                return RenderResult::denied;
            // Direct BAR access must already be authorized. Conservatively
            // mark a possible write before making the connection active.
            session.claimPristine = false;
            session.hardwareMutated = true;
            session.startupDMARequest = {};
            return RenderResult::success;
#else
            (void)a;
            return RenderResult::unsupported;
#endif
        }));
}

// stateLock stays held through the last possible write. Revocation therefore
// has a definite ordering against concurrent signals. No pending worker, PCI
// descriptor or address survives a successful revoke. Earlier GPU work can
// still be in flight and is the owning kernel driver's responsibility.
static extgpu_driver::RenderResult openpci_render_issue(VFIOUserPCIDriver *driver,
                                                         const extgpu_driver::RenderAction &action)
{
    using namespace extgpu_driver;
#if OPENPCI_EXPERIMENTAL_RENDER_NOTIFY32
    auto &provider = *driver->ivars;
    auto *pci = vfio_user_get_pci_device(driver);
    if (!pci || !render_target_matches(provider.mmioBoundsCache, reinterpret_cast<uintptr_t>(pci),
                                        provider.generation, action)) return RenderResult::unavailable;
    uint16_t command = UINT16_MAX;
    pci->ConfigurationRead16(4, &command);
    if (command == UINT16_MAX || (command & 6) != 6) return RenderResult::unavailable;
    pci->MemoryWrite32(static_cast<uint8_t>(action.index), action.offset, static_cast<uint32_t>(action.word));
    return RenderResult::success;
#else
    (void)driver;
    (void)action;
    return RenderResult::unsupported;
#endif
}

kern_return_t IMPL(OpenPCIRenderClient, Start)
{
    auto *driver = OSDynamicCast(VFIOUserPCIDriver, provider);
    if (!driver || !driver->ivars || driver->ivars->resetCompanion) return kIOReturnUnsupported;
    auto status = Start(provider, SUPERDISPATCH);
    if (status != kIOReturnSuccess) return status;
    ivars = IONewZero(OpenPCIRenderClient_IVars, 1);
    if (!ivars) return kIOReturnNoMemory;
    ivars->operation.value = IOLockAlloc();
    if (!ivars->operation.value) {
        IOSafeDeleteNULL(ivars, OpenPCIRenderClient_IVars, 1);
        return kIOReturnNoMemory;
    }
    driver->retain();
    ivars->driver = driver;
    return kIOReturnSuccess;
}

static void openpci_render_disconnect(OpenPCIRenderClient_IVars *state)
{
    if (!state) return;
    ProviderLock operation(&state->operation);
    auto *driver = state->driver;
    if (!driver) return;
    {
        ProviderLock device(&driver->ivars->stateLock);
        driver->ivars->render.detach(state->client);
    }
    // A task can outlive its connection and retain an inert, revoked page.
    OSSafeReleaseNULL(state->statusPage);
    state->driver = nullptr;
    driver->release();
}

kern_return_t IMPL(OpenPCIRenderClient, Stop)
{
    openpci_render_disconnect(ivars);
    return Stop(provider, SUPERDISPATCH);
}

void OpenPCIRenderClient::free()
{
    if (ivars) {
        openpci_render_disconnect(ivars);
        IOLockFreeZero(ivars->operation.value);
        IOSafeDeleteNULL(ivars, OpenPCIRenderClient_IVars, 1);
    }
    IOUserClient::free();
}

static bool openpci_render_live(const VFIOUserPCIDriver_IVars &provider, uint64_t generation)
{
    return !provider.stopping && !provider.quarantined && provider.providerClaimed &&
           provider.openerClient && provider.providerClaimRefs == 1 && generation &&
           generation == provider.generation && provider.render.live(generation);
}

kern_return_t OpenPCIRenderClient::ExternalMethod(uint64_t selector, IOUserClientMethodArguments *args,
                                                  const IOUserClientMethodDispatch *, OSObject *, void *)
{
    using namespace extgpu_driver;
    if (!render_scalars(args)) return kIOReturnBadArgument;
    if (!ivars) return kIOReturnNotAttached;
    ProviderLock operation(&ivars->operation);
    auto *driver = ivars->driver;
    if (!driver) return kIOReturnNotAttached;
    const auto *in = args->scalarInput;
    auto *out = args->scalarOutput;
    auto &provider = *driver->ivars;
    auto &client = ivars->client;
    if (selector == EXTGPU_SELECTOR_QUERY_PROTOCOL) {
        if (args->scalarInputCount != EXTGPU_QUERY_INPUT_COUNT || args->scalarOutputCount != EXTGPU_QUERY_OUTPUT_COUNT)
            return kIOReturnBadArgument;
        if (ivars->joined) return kIOReturnNotPermitted;
        ivars->negotiatedGeneration = ivars->negotiatedEpoch = 0;
        if (in[0] != EXTGPU_PROTOCOL_MAJOR || in[1] > EXTGPU_PROTOCOL_MINOR || in[2] != EXTGPU_PROTOCOL_FINGERPRINT)
            return kIOReturnUnsupported;
        if (!render_peer_entitled(this)) return kIOReturnNotPermitted;
        ProviderLock device(&provider.stateLock);
        if (!openpci_render_live(provider, provider.generation)) return kIOReturnNotReady;
        ivars->negotiatedGeneration = provider.generation;
        ivars->negotiatedEpoch = provider.render.epoch;
        const uint64_t reply[EXTGPU_QUERY_OUTPUT_COUNT] = {EXTGPU_PROTOCOL_MAJOR, EXTGPU_PROTOCOL_MINOR,
            provider.generation, openpci_render_features, 0, 0, 0, EXTGPU_PROTOCOL_FINGERPRINT};
        memcpy(out, reply, sizeof(reply));
        return kIOReturnSuccess;
    }
    if (selector != EXTGPU_SELECTOR_RENDER_JOIN && selector != EXTGPU_SELECTOR_RENDER_SIGNAL)
        return kIOReturnNotPermitted;
    if (!render_shape(selector, args->scalarInputCount, args->scalarOutputCount)) return kIOReturnBadArgument;
    if (!ivars->negotiatedGeneration || in[0] != ivars->negotiatedGeneration) return kIOReturnNotPermitted;
    if (selector == EXTGPU_SELECTOR_RENDER_JOIN) {
        if (ivars->joined) return kIOReturnNotPermitted;
        RenderSecret challenge{}, proof{};
        arc4random_buf(&challenge, sizeof(challenge));
        arc4random_buf(&proof, sizeof(proof));
        ProviderLock device(&provider.stateLock);
        if (!openpci_render_live(provider, in[0]) || ivars->negotiatedEpoch != provider.render.epoch)
            return kIOReturnNotReady;
        const auto result = provider.render.join(client, in[0], challenge, proof);
        if (result != RenderResult::success) return render_status(result);
        ivars->joined = true;
        out[0] = client.generation;
        out[1] = client.id;
        out[2] = challenge.lo;
        out[3] = challenge.hi;
        out[4] = proof.lo;
        out[5] = proof.hi;
        return kIOReturnSuccess;
    }
    ProviderLock device(&provider.stateLock);
    if (!ivars->joined || !openpci_render_live(provider, in[0]) || ivars->negotiatedEpoch != provider.render.epoch)
        return kIOReturnNotReady;
    return render_status(provider.render.signal(client, in[0], in[1], {in[2], in[3]}, in[4], out,
        [&](const RenderAction &action) { return openpci_render_issue(driver, action); }));
}

kern_return_t IMPL(OpenPCIRenderClient, CopyClientMemoryForType)
{
    if (!memory || !options) return kIOReturnBadArgument;
    *memory = nullptr;
    *options = 0;
    if (type != EXTGPU_MEMORY_RENDER_STATUS) return kIOReturnNotPermitted;
    if (!ivars) return kIOReturnNotAttached;
    ProviderLock operation(&ivars->operation);
    auto *driver = ivars->driver;
    if (!driver) return kIOReturnNotAttached;
    *options = kIOUserClientMemoryReadOnly;
    // Unmap asks for the very same object, even after revocation.
    if (ivars->statusPage) {
        ivars->statusPage->retain();
        *memory = ivars->statusPage;
        return kIOReturnSuccess;
    }
    auto &provider = *driver->ivars;
    auto &client = ivars->client;
    {
        ProviderLock device(&provider.stateLock);
        if (!openpci_render_live(provider, client.generation) || client.phase != EXTGPU_RENDER_ACTIVE)
            return kIOReturnNotPermitted;
    }
    constexpr auto bytes = EXTGPU_RENDER_STATUS_BYTES;
    IOBufferMemoryDescriptor *page = nullptr;
    auto result = IOBufferMemoryDescriptor::Create(kIOMemoryDirectionOutIn, bytes, bytes, &page);
    IOAddressSegment range{};
    if (result == kIOReturnSuccess) result = page ? page->GetAddressRange(&range) : kIOReturnNoMemory;
    if (result != kIOReturnSuccess || !range.address || range.length != bytes || range.address % bytes) {
        OSSafeReleaseNULL(page);
        return result == kIOReturnSuccess ? kIOReturnNoMemory : result;
    }
    memset(reinterpret_cast<void *>(range.address), 0, bytes);
    bool attached = false;
    {
        ProviderLock device(&provider.stateLock);
        attached = openpci_render_live(provider, client.generation) &&
            client.attach(reinterpret_cast<openpci_render_status *>(range.address));
    }
    if (!attached) { page->release(); return kIOReturnNotPermitted; }
    ivars->statusPage = page;
    page->retain();
    *memory = page;
    return kIOReturnSuccess;
}
