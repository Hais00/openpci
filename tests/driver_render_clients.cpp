// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "RenderClients.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

using namespace extgpu_driver;
using R = RenderResult;
using Receipt = std::array<uint64_t, EXTGPU_RENDER_RECEIPT_WORDS>;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); std::abort(); } } while (0)

namespace {
constexpr RenderSecret a{10, 11}, b{12, 13}, c{14, 15}, d{16, 17};
constexpr RenderAction progress{EXTGPU_RENDER_PROGRESS, 0, 0, 0};
constexpr RenderAction bell{EXTGPU_RENDER_NOTIFY32, 7, 64, 31};
constexpr uint64_t gen = 17;
R blocked(const RenderAction &) { std::abort(); }
R accept(const RenderAction &) { return R::success; }

void shapes()
{
    const unsigned counts[][2] = {{1,2}, {1,6}, {8,5}, {5,5}, {2,5}, {2,5}, {2,4}};
    for (unsigned i = 0; i < 7; ++i) {
        const auto selector = EXTGPU_SELECTOR_RENDER_ENABLE + i;
        for (unsigned in = 0; in <= 16; ++in)
            for (unsigned out = 0; out <= 16; ++out)
                CHECK(render_shape(selector, in, out) == (counts[i][0] == in && counts[i][1] == out));
    }
    CHECK(!render_shape(EXTGPU_SELECTOR_CLAIM, 1, 2));
    CHECK(!render_shape(UINT64_MAX, 5, 5));
    for (auto op : {EXTGPU_SELECTOR_RESET_DEVICE, EXTGPU_SELECTOR_RELEASE_OWNER,
                    EXTGPU_SELECTOR_WARM_RELEASE_VM_FLR, EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP,
                    EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_35, EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_ALIAS_37,
                    EXTGPU_SELECTOR_WARM_RELEASE_VM_GROUP_QUIESCE, EXTGPU_SELECTOR_CONFIG_WRITE,
                    EXTGPU_SELECTOR_ARM_SURPRISE_REMOVAL, EXTGPU_SELECTOR_PREPARE_RECOVERY_ESCROW,
                    EXTGPU_SELECTOR_RESTORE_BARS, EXTGPU_SELECTOR_SET_DMA_BUDGET})
        CHECK(render_barrier(op));
    CHECK(render_barrier(0x7e11));
    CHECK(!render_barrier(EXTGPU_SELECTOR_RENDER_SIGNAL) && !render_barrier(EXTGPU_SELECTOR_MMIO_READ));
    CHECK(render_barrier_due(EXTGPU_SELECTOR_COLD_BEGIN, true, false));
    CHECK(!render_barrier_due(EXTGPU_SELECTOR_COLD_BEGIN, true, true));
    CHECK(!render_barrier_due(EXTGPU_SELECTOR_COLD_BEGIN, false, false));
    CHECK(!render_barrier_due(EXTGPU_SELECTOR_MMIO_WRITE, true, false));
}

void bounds()
{
    MMIOBoundsCache cache{};
    cache.generation = gen;
    cache.provider = 1;
    auto &bar = cache.bars[2];
    bar = {4096, 7, 0, true};
    CHECK(render_target_matches(cache, 1, gen, bell));
    CHECK(!render_target_matches(cache, 2, gen, bell));
    CHECK(!render_target_matches(cache, 1, gen + 1, bell));
    for (auto value : {RenderAction{2, 2, 0, 2}, {2, 7, 1, 0}, {2, 7, 4096, 0}, {2, 7, UINT64_MAX - 3, 0},
                       {2, 256, 0, 0}, {2, 7, 0, UINT64_C(1) << 32}, {1, 0, 0, 1}, {0, 0, 0, 0}})
        CHECK(!render_target_matches(cache, 1, gen, value));
    bar.type = 4;
    CHECK(render_target_matches(cache, 1, gen, {2, 7, 4092, 1}));
    for (uint8_t type : {1, 8, 12, 255}) {
        bar.type = type;
        CHECK(!render_target_matches(cache, 1, gen, bell));
    }
    cache.clear();
    CHECK(!render_target_matches(cache, 1, gen, bell));
}

void lifecycle()
{
    RenderClients clients{}, other{};
    RenderClient first{}, second{}, third{}, unbound{}, fresh{};
    openpci_render_status page{}, pageB{}, unused{};
    Receipt receipt{};
    auto *out = receipt.data();
    unsigned writes = 0;
    auto issue = [&](RenderAction action) {
        CHECK(action.kind == bell.kind && action.word == bell.word &&
              action.offset == bell.offset && action.index == bell.index);
        ++writes;
        return R::success;
    };
    CHECK(clients.join(first, gen, a, b) == R::denied);
    CHECK(clients.enable(0) == R::invalid);
    CHECK(clients.enable(gen) == R::success);
    CHECK(clients.enable(gen) == R::success && clients.epoch == 1);
    CHECK(clients.enable(gen + 1) == R::denied);
    CHECK(clients.join(first, gen, a, a) == R::exhausted);
    CHECK(clients.join(first, gen, {}, b) == R::exhausted);
    CHECK(clients.join(first, gen, a, b) == R::success);
    CHECK(clients.join(first, gen, a, b) == R::denied);
    CHECK(!first.attach(&page));
    CHECK(clients.join(second, gen, c, d) == R::success && first.id != second.id);
    CHECK(clients.join(unbound, gen, a, d) == R::success);
    CHECK(clients.signal(first, gen, first.id, b, 1, out, blocked) == R::denied);
    CHECK(clients.authorize(gen, first.id, c, bell, out, blocked) == R::denied);
    CHECK(clients.authorize(gen + 1, first.id, a, bell, out, blocked) == R::denied);
    CHECK(clients.authorize(gen, first.id, a, {2, 7, 1, 0}, out, blocked) == R::invalid);
    CHECK(clients.authorize(gen, first.id, a, bell, out, [](auto) { return R::unsupported; }) == R::unsupported);
    CHECK(clients.authorize(gen, first.id, a, bell, out, accept) == R::success);
    CHECK(!first.challenge.valid());
    CHECK(clients.authorize(gen, first.id, a, progress, out, blocked) == R::denied);
    CHECK(clients.authorize(gen, second.id, c, progress, out, blocked) == R::success);
    CHECK(first.attach(&page) && !first.attach(&unused) && second.attach(&pageB));
    CHECK(page.version == 1 && page.bytes == 16384 && page.phase == EXTGPU_RENDER_ACTIVE);
    CHECK(page.id == first.id && page.generation == gen && !page.last_sequence && !page.reserved);
    CHECK(pageB.id != page.id && pageB.action == EXTGPU_RENDER_PROGRESS);
    CHECK(other.enable(gen) == R::success);
    CHECK(other.signal(first, gen, first.id, b, 1, out, blocked) == R::denied);
    CHECK(clients.signal(first, gen, second.id, b, 1, out, blocked) == R::denied);
    CHECK(clients.signal(first, gen, first.id, d, 1, out, blocked) == R::denied);
    CHECK(clients.signal(first, gen, first.id, a, 1, out, blocked) == R::denied);
    CHECK(clients.signal(first, gen + 1, first.id, b, 1, out, blocked) == R::denied);
    CHECK(clients.signal(first, gen, first.id, b, 0, out, blocked) == R::invalid);
    CHECK(clients.signal(first, gen, first.id, b, 2, out, blocked) == R::denied);
    CHECK(clients.signal(first, gen, first.id, b, 1, out, issue) == R::success);
    const auto original = receipt;
    CHECK(writes == 1 && page.last_sequence == 1 && !pageB.last_sequence);
    CHECK(clients.signal(first, gen, first.id, b, 1, out, blocked) == R::success && receipt == original);
    CHECK(clients.signal(first, gen, first.id, b, 2, out, issue) == R::success);
    CHECK(clients.signal(first, gen, first.id, b, 1, out, blocked) == R::denied);
    CHECK(clients.inspect(gen, first.id, true, out) == R::success && receipt[2] == EXTGPU_RENDER_REVOKED);
    CHECK(clients.inspect(gen, first.id, true, out) == R::success && receipt[4] == 2);
    CHECK(!first.proof.valid() && !first.action.word && !first.action.index && !first.action.offset);
    CHECK(page.phase == EXTGPU_RENDER_REVOKED && page.last_sequence == 2);
    CHECK(clients.signal(first, gen, first.id, b, 3, out, blocked) == R::denied);
    CHECK(clients.signal(second, gen, second.id, d, 1, out, blocked) == R::success);
    CHECK(pageB.last_sequence == 1 && pageB.phase == EXTGPU_RENDER_ACTIVE);
    CHECK(clients.notifications == 2 && writes == 2);
    clients.detach(first);
    CHECK(!first.domain && !first.page && !clients.lookup(gen, first.id));
    CHECK(clients.join(first, gen, a, b) == R::denied);
    CHECK(clients.join(third, gen, c, b) == R::success);
    CHECK(clients.authorize(gen, third.id, c, bell, out, accept) == R::success);
    CHECK(clients.signal(third, gen, third.id, b, 1, out,
                         [](auto) { return R::unavailable; }) == R::unavailable);
    CHECK(third.phase == EXTGPU_RENDER_REVOKED && !third.sequence && clients.notifications == 2);
    CHECK(clients.retire(gen, 2, out) == R::denied && clients.live(gen));
    CHECK(clients.retire(gen, 1, out) == R::success && receipt[2] == 2 && receipt[3] == 2);
    CHECK(clients.retire(gen, 1, out) == R::success && receipt[2] == 2);
    CHECK(!clients.head && !clients.live(gen) && pageB.phase == EXTGPU_RENDER_REVOKED);
    CHECK(unbound.phase == EXTGPU_RENDER_REVOKED && !unbound.challenge.valid());
    CHECK(clients.enable(gen) == R::success && clients.epoch == 2);
    CHECK(clients.retire(gen, 1, out) == R::denied && clients.live(gen));
    CHECK(clients.join(fresh, gen, a, b) == R::success && fresh.id > third.id);
    CHECK(clients.signal(second, gen, second.id, d, 2, out, blocked) == R::denied);
    CHECK(clients.drain() == 1 && pageB.phase == EXTGPU_RENDER_REVOKED);
    CHECK(clients.enable(gen + 1) == R::success && clients.epoch == 3);
    CHECK(clients.signal(first, gen, first.id, b, 3, out, blocked) == R::denied);
    clients.drain();
}

void parallelRevoke()
{
    RenderClients clients{};
    RenderClient peer{};
    openpci_render_status page{};
    Receipt reply{};
    CHECK(clients.enable(gen) == R::success);
    CHECK(clients.join(peer, gen, a, b) == R::success);
    CHECK(clients.authorize(gen, peer.id, a, bell, reply.data(), accept) == R::success);
    CHECK(peer.attach(&page));
    std::mutex provider, gate;
    std::condition_variable changed;
    bool issued = false, proceed = false;
    std::atomic<bool> revoking{false}, revoked{false};
    unsigned writes = 0;
    std::thread signal([&] {
        std::lock_guard owner(provider);
        Receipt r;
        CHECK(clients.signal(peer, gen, peer.id, b, 1, r.data(), [&](auto) {
            std::unique_lock lock(gate);
            issued = true;
            changed.notify_all();
            changed.wait(lock, [&] { return proceed; });
            ++writes;
            return R::success;
        }) == R::success);
    });
    {
        std::unique_lock lock(gate);
        changed.wait(lock, [&] { return issued; });
    }
    std::thread revoke([&] {
        {
            std::lock_guard lock(gate); // no wakeup lost before the main thread waits
            revoking = true;
        }
        changed.notify_all();
        std::lock_guard owner(provider);
        CHECK(clients.inspect(gen, peer.id, true, reply.data()) == R::success);
        revoked = true;
    });
    {
        std::unique_lock lock(gate);
        changed.wait(lock, [&] { return revoking.load(); });
        CHECK(!revoked && !writes);
        proceed = true;
        changed.notify_all();
    }
    signal.join();
    revoke.join();
    CHECK(issued && revoked && writes == 1 && page.last_sequence == 1 && page.phase == EXTGPU_RENDER_REVOKED);
    for (unsigned i = 0; i < 1000; ++i)
        CHECK(clients.signal(peer, gen, peer.id, b, 2, reply.data(), blocked) == R::denied);
    clients.detach(peer);
}

void scaleAndWrap()
{
    RenderClients clients{};
    std::vector<RenderClient> peers(5000);
    Receipt r{};
    CHECK(clients.enable(gen) == R::success);
    for (auto &p : peers) CHECK(clients.join(p, gen, a, b) == R::success);
    for (size_t i = 0; i < peers.size(); i += 2) clients.detach(peers[i]);
    CHECK(clients.retire(gen, 1, r.data()) == R::success && !clients.head);
    CHECK(r[0] == gen && r[1] == 1 && r[2] == peers.size() / 2 && r[3] == 0);
    CHECK(clients.drain() == peers.size() / 2); // repeated drain keeps the first result
    for (auto &p : peers) CHECK(!p.domain && p.phase == EXTGPU_RENDER_REVOKED);
    clients.lastId = UINT64_MAX;
    CHECK(clients.enable(gen) == R::success);
    RenderClient peer{};
    CHECK(clients.join(peer, gen, a, b) == R::exhausted);
    clients.drain();
    clients.epoch = UINT64_MAX;
    CHECK(clients.enable(gen) == R::exhausted);
}
} // namespace

int main()
{
    shapes();
    bounds();
    lifecycle();
    parallelRevoke();
    scaleAndWrap();
    std::puts("render-client policy passed: isolation, receipts, failed issuance, 1000 late signals, 5000 peers");
}
