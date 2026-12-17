// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef OPENPCI_RENDER_CLIENTS_HPP
#define OPENPCI_RENDER_CLIENTS_HPP

#include <extgpu/render_client.h>
#include "MMIOBoundsCache.hpp"

namespace extgpu_driver {

static_assert(sizeof(openpci_render_status) == 64, "render status ABI");

enum class RenderResult : uint8_t { success, invalid, denied, unavailable, unsupported, absent, exhausted };

// Initiating any of these transitions closes subordinate admission before
// the first hardware change. A rejected transition never resurrects a grant.
inline bool render_barrier(uint64_t selector)
{
    switch (selector) {
    case EXTGPU_SELECTOR_QUERY_PROTOCOL:
    case EXTGPU_SELECTOR_RELEASE_OWNER:
    case EXTGPU_SELECTOR_RESET_DEVICE:
    case EXTGPU_SELECTOR_CONFIG_WRITE:
    case EXTGPU_SELECTOR_RESTORE_BARS:
    case EXTGPU_SELECTOR_SET_DMA_BUDGET:
    case EXTGPU_SELECTOR_SET_DMA_MASK:
    case EXTGPU_SELECTOR_RETIRE_INTERRUPTS:
    case EXTGPU_SELECTOR_PREPARE_RECOVERY_ESCROW:
    case EXTGPU_SELECTOR_BIND_RECOVERY_ESCROW:
    case EXTGPU_SELECTOR_COLD_BEGIN:
    case EXTGPU_SELECTOR_ARM_SURPRISE_REMOVAL:
    case EXTGPU_SELECTOR_RELEASE_SURPRISE_REMOVAL:
    case EXTGPU_SELECTOR_WARM_RELEASE_VM_FLR:
    case EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP:
    case EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_35:
    case EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37:
    case EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_QUIESCE:
    case EXTGPU_SELECTOR_PROBE_GROUP_WARM_RESET:
    case 0x7e11: // retire the authenticated owner's BARs
        return true;
    default: return false;
    }
}

// Stop has already retired every renderer. A recovery session keeps its
// claim after Stop and must not look up the stopped provider again.
inline bool render_barrier_due(uint64_t selector, bool claimed, bool stopped)
{
    return claimed && !stopped && render_barrier(selector);
}

// Only scalar calls are accepted. Require exact lengths before reading a
// single word or changing any state, including on an idempotent retry.
inline bool render_shape(uint64_t selector, uint32_t input, uint32_t output)
{
    switch (selector) {
    case EXTGPU_SELECTOR_RENDER_ENABLE:
        return input == EXTGPU_RENDER_OWNER_WORDS && output == EXTGPU_RENDER_ENABLE_REPLY_WORDS;
    case EXTGPU_SELECTOR_RENDER_JOIN:
        return input == EXTGPU_RENDER_OWNER_WORDS && output == EXTGPU_RENDER_JOIN_REPLY_WORDS;
    case EXTGPU_SELECTOR_RENDER_AUTHORIZE:
        return input == EXTGPU_RENDER_AUTHORIZE_WORDS && output == EXTGPU_RENDER_RECEIPT_WORDS;
    case EXTGPU_SELECTOR_RENDER_SIGNAL:
        return input == EXTGPU_RENDER_SIGNAL_WORDS && output == EXTGPU_RENDER_RECEIPT_WORDS;
    case EXTGPU_SELECTOR_RENDER_STATUS:
    case EXTGPU_SELECTOR_RENDER_REVOKE:
        return input == EXTGPU_RENDER_TARGET_WORDS && output == EXTGPU_RENDER_RECEIPT_WORDS;
    case EXTGPU_SELECTOR_RENDER_DRAIN:
        return input == EXTGPU_RENDER_DRAIN_WORDS && output == EXTGPU_RENDER_DRAIN_REPLY_WORDS;
    default: return false;
    }
}

struct RenderSecret {
    uint64_t lo, hi;
    bool valid() const { return (lo | hi) != 0; }
    bool matches(RenderSecret other) const { return ((lo ^ other.lo) | (hi ^ other.hi)) == 0; }
};

struct RenderAction {
    uint64_t kind, index, offset, word;
    bool valid() const
    {
        if (kind == EXTGPU_RENDER_PROGRESS) return !index && !offset && !word;
        return kind == EXTGPU_RENDER_NOTIFY32 && valid_mmio_request(index, offset, 4) && word <= UINT32_MAX;
    }
};

inline bool render_target_matches(const MMIOBoundsCache &cache, uintptr_t provider, uint64_t generation,
                                  const RenderAction &a)
{
    if (!provider || !generation || cache.provider != provider || cache.generation != generation ||
        !a.valid() || a.kind != EXTGPU_RENDER_NOTIFY32) return false;
    const auto *bar = find_mmio_bar(cache, a.index);
    return bar && (bar->type == 0x00 || bar->type == 0x04) &&
           mmio_bounds_result(*bar, a.offset, 4) == MMIOBoundsResult::success;
}

struct RenderClients;

// Embedded in an IOUserClient. There is no global array limit and a signal
// never searches the list. Only admission, management and drain walk entries.
struct RenderClient {
    RenderClients *domain;
    RenderClient *next;
    RenderSecret challenge, proof;
    uint64_t generation, id, phase, sequence;
    RenderAction action;
    openpci_render_status *page;

    void receipt(uint64_t *out) const
    {
        out[0] = generation;
        out[1] = id;
        out[2] = phase;
        out[3] = action.kind;
        out[4] = sequence;
    }

    void publish() const
    {
        if (!page) return;
        __atomic_store_n(&page->last_sequence, sequence, __ATOMIC_RELEASE);
        __atomic_store_n(&page->phase, phase, __ATOMIC_RELEASE);
    }

    bool attach(openpci_render_status *memory)
    {
        if (!memory || page || !domain || phase != EXTGPU_RENDER_ACTIVE) return false;
        page = memory;
        *page = {EXTGPU_RENDER_STATUS_VERSION, EXTGPU_RENDER_STATUS_BYTES, generation, id,
                 action.kind, sequence, phase, 0};
        publish();
        return true;
    }

    void revoke()
    {
        challenge = {};
        proof = {};
        action = {action.kind, 0, 0, 0};
        phase = EXTGPU_RENDER_REVOKED;
        publish();
    }
};

// All calls below, including the final typed operation, run under a single
// provider's state lock. No lock is acquired from a different IOUserClient.
// The DEXT first checks the current exclusive owner, provider health, and
// generation. Domain points only at the original subordinate connections.
struct RenderClients {
    uint64_t generation, epoch, lastId, notifications, drainedGeneration, lastRevoked;
    RenderClient *head;

    bool live(uint64_t value) const { return generation && generation == value; }

    RenderResult enable(uint64_t value)
    {
        if (!value) return RenderResult::invalid;
        if (generation) return live(value) ? RenderResult::success : RenderResult::denied;
        if (head) return RenderResult::unavailable;
        if (epoch == UINT64_MAX) return RenderResult::exhausted;
        ++epoch;
        generation = value;
        drainedGeneration = lastRevoked = 0;
        notifications = 0;
        return RenderResult::success;
    }

    RenderResult join(RenderClient &client, uint64_t value, RenderSecret challenge, RenderSecret proof)
    {
        if (!live(value) || client.phase != EXTGPU_RENDER_NEW || client.domain || client.page)
            return RenderResult::denied;
        if (!challenge.valid() || !proof.valid() || challenge.matches(proof) || lastId == UINT64_MAX)
            return RenderResult::exhausted;
        client.domain = this;
        client.generation = value;
        client.id = ++lastId; // monotonic across drains, including in the same generation
        client.challenge = challenge;
        client.proof = proof;
        client.phase = EXTGPU_RENDER_PENDING;
        client.next = head;
        head = &client;
        return RenderResult::success;
    }

    RenderClient *lookup(uint64_t value, uint64_t id)
    {
        if (!id || !live(value)) return nullptr;
        for (auto *client = head; client; client = client->next)
            if (client->id == id && client->generation == value && client->domain == this) return client;
        return nullptr;
    }

    template<class Check>
    RenderResult authorize(uint64_t value, uint64_t id, RenderSecret challenge, RenderAction action,
                           uint64_t *out, Check check)
    {
        if (!action.valid()) return RenderResult::invalid;
        auto *client = lookup(value, id);
        if (!client || client->phase != EXTGPU_RENDER_PENDING || !challenge.valid() ||
            !client->challenge.matches(challenge)) return RenderResult::denied;
        if (action.kind == EXTGPU_RENDER_NOTIFY32) {
            const auto checked = check(action);
            if (checked != RenderResult::success) return checked;
        }
        client->challenge = {};
        client->action = action;
        client->phase = EXTGPU_RENDER_ACTIVE;
        client->receipt(out);
        return RenderResult::success;
    }

    template<class Issue>
    RenderResult signal(RenderClient &client, uint64_t value, uint64_t id, RenderSecret proof,
                        uint64_t sequence, uint64_t *out, Issue issue)
    {
        if (!live(value) || client.domain != this || client.generation != value || client.id != id ||
            client.phase != EXTGPU_RENDER_ACTIVE || !proof.valid() || !client.proof.matches(proof))
            return RenderResult::denied;
        if (!sequence) return RenderResult::invalid;
        if (sequence == client.sequence) { // lost reply, never issue the write twice
            client.receipt(out);
            return RenderResult::success;
        }
        if (client.sequence == UINT64_MAX || sequence != client.sequence + 1) return RenderResult::denied;
        if (!client.action.valid()) return RenderResult::invalid;
        if (client.action.kind == EXTGPU_RENDER_NOTIFY32) {
            if (notifications == UINT64_MAX) return RenderResult::exhausted;
            // A non-success from issue means no device operation was issued.
            // Invalidate the grant if the target cannot be proven safe.
            const auto status = issue(client.action);
            if (status != RenderResult::success) {
                client.revoke();
                return status;
            }
            ++notifications;
        }
        client.sequence = sequence;
        client.publish();
        client.receipt(out);
        return RenderResult::success;
    }

    RenderResult inspect(uint64_t value, uint64_t id, bool revoke, uint64_t *out)
    {
        if (!live(value)) return RenderResult::denied;
        auto *client = lookup(value, id);
        if (!client) return RenderResult::absent;
        if (revoke) client->revoke();
        client->receipt(out);
        return RenderResult::success;
    }

    void detach(RenderClient &client)
    {
        if (client.domain != this) return;
        auto **p = &head;
        while (*p && *p != &client) p = &(*p)->next;
        if (*p) *p = client.next;
        client.revoke();
        client.next = nullptr;
        client.domain = nullptr;
        client.page = nullptr;
    }

    uint64_t drain()
    {
        if (!generation) return lastRevoked;
        drainedGeneration = generation;
        generation = 0; // admission stops before visiting the first entry
        uint64_t revoked = 0;
        while (head) {
            auto *client = head;
            head = client->next;
            if (client->phase != EXTGPU_RENDER_REVOKED) ++revoked;
            client->revoke();
            client->next = nullptr;
            client->domain = nullptr;
            client->page = nullptr;
        }
        lastRevoked = revoked;
        return lastRevoked;
    }

    RenderResult retire(uint64_t value, uint64_t expectedEpoch, uint64_t *out)
    {
        if (!value || !expectedEpoch || epoch != expectedEpoch ||
            (!live(value) && drainedGeneration != value)) return RenderResult::denied;
        out[0] = value;
        out[1] = epoch;
        out[2] = drain();
        out[3] = notifications;
        return RenderResult::success;
    }
};
} // namespace extgpu_driver
#endif
