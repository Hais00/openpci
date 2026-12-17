// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef OPENPCI_RENDER_CLIENT_H
#define OPENPCI_RENDER_CLIENT_H

#include <extgpu/extgpu_driver_abi.h>

/* Protocol 1.31. All request/reply fields are native uint64_t scalar words.
 * Use IOServiceOpen(type=EXTGPU_RENDER_CONNECT_TYPE) on a fresh connection per renderer.
 * The ordinary connection cannot act as a renderer, or vice versa. QueryProtocol on each
 * connection first. Every operation belongs to the original owner generation.
 *
 * ENABLE   owner  [generation] -> [generation, epoch]. Requires the signed BAR
 *                 owner. Does not grant another process any hardware access.
 * JOIN     child  [generation] -> [generation, id, challenge[2], proof[2]].
 *                 Pass only the first four words to the owner, over its
 *                 authenticated per-process channel. Keep proof private.
 * AUTHORIZE owner [generation, id, challenge[2], action, index, offset, word]
 *                 -> receipt. Only after matching the challenge to a live,
 *                 verified renderer and its corresponding kernel objects.
 * SIGNAL   child  [generation, id, proof[2], sequence] -> receipt.
 *                 First sequence is 1. Retry only the last identical sequence
 *                 to recover its receipt. No caller-supplied MMIO on SIGNAL.
 * STATUS   owner  [generation, id] -> receipt.
 * REVOKE   owner  [generation, id] -> receipt. Terminal for this connection.
 * DRAIN    owner  [generation, epoch] -> [generation, epoch, revoked, issued_notifications].
 *                 Disables admissions and retires all pending/live clients.
 *                 It does not drain the hardware, retire DMA or end the claim.
 *
 * ENABLE and AUTHORIZE need a DMA budget between 1 byte and 2047 MiB. A
 * mapper-only or larger budget retires every client and is refused.
 * The driver also drains on its own before an owner request that can change
 * the device or the ownership: QueryProtocol, ConfigWrite, SetDMAMask,
 * SetDMABudget, RestoreBARs, Reset, RetireInterrupts, BAR retirement, every
 * release selector and the recovery and surprise removal setup. This holds
 * even when that request is then refused. ENABLE again starts a new epoch.
 *
 * Receipt [generation, id, phase, action, last_sequence]. No challenge,
 * proof, driver pointer, PCI address, channel token or producer payload.
 * A hardware receipt records issuance only. Wait for device completion in
 * the owning driver before releasing or reusing the underlying resource.
 */
#define EXTGPU_RENDER_CONNECT_TYPE UINT32_C(0x52434c31)
#define EXTGPU_RENDER_OWNER_WORDS 1u
#define EXTGPU_RENDER_ENABLE_REPLY_WORDS 2u
#define EXTGPU_RENDER_JOIN_REPLY_WORDS 6u
#define EXTGPU_RENDER_AUTHORIZE_WORDS 8u
#define EXTGPU_RENDER_SIGNAL_WORDS 5u
#define EXTGPU_RENDER_TARGET_WORDS 2u
#define EXTGPU_RENDER_RECEIPT_WORDS 5u
#define EXTGPU_RENDER_DRAIN_WORDS 2u
#define EXTGPU_RENDER_DRAIN_REPLY_WORDS 4u

/* A progress signal publishes only the child sequence to the owner; index,
 * offset and word must all be zero. NOTIFY32 is separately build-gated and
 * binds exactly one immutable, owner-authorized notification to a channel.
 * The assignment is never returned to the subordinate connection. */
#define EXTGPU_RENDER_PROGRESS UINT64_C(1)
#define EXTGPU_RENDER_NOTIFY32 UINT64_C(2)

#define EXTGPU_RENDER_NEW UINT64_C(0)
#define EXTGPU_RENDER_PENDING UINT64_C(1)
#define EXTGPU_RENDER_ACTIVE UINT64_C(2)
#define EXTGPU_RENDER_REVOKED UINT64_C(3)

#define EXTGPU_RENDER_STATUS_VERSION UINT64_C(1)
#define EXTGPU_RENDER_STATUS_BYTES UINT64_C(16384)

/* EXTGPU_MEMORY_RENDER_STATUS is a read-only private CPU page. The prefix
 * below is fixed size. Remaining bytes are zero. Acquire-load phase and
 * last_sequence. This page is never used for authorization or device I/O.
 * Its last state remains revoked even if a mapping outlives IOServiceClose.
 */
typedef struct openpci_render_status {
    uint64_t version;
    uint64_t bytes;
    uint64_t generation;
    uint64_t id;
    uint64_t action;
    uint64_t last_sequence;
    uint64_t phase;
    uint64_t reserved;
} openpci_render_status;

#endif
