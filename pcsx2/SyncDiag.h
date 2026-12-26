// Diagnostic-only synchronization and VU work accounting. Not intended for upstream.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include "common/Console.h"

namespace SyncDiag
{
enum Stage : unsigned
{
    VUExec, VUFinish, VUUnpack, VUOther, EEWaitVU, EEReservePressure,
    GSWaitXGKick, GSXGPacket, VUWaitGSWeak, VUWaitGS, EEWaitGS,
    ArmXGKick, ArmXGTransfer, Count
};
inline constexpr const char* names[Count] = {
    "vu_exec", "vu_finish", "vu_unpack", "vu_other", "ee_wait_vu", "ee_reserve_pressure",
    "gs_wait_xgkick", "gs_xgpacket", "vu_wait_gs_weak", "vu_wait_gs", "ee_wait_gs",
    "arm_xgkick", "arm_xgtransfer"
};
struct alignas(64) Counter
{
    std::atomic<std::uint64_t> calls{0}, samples{0}, ns{0}, amount{0};
};
inline std::array<Counter, Count> counters{};
// Only event scopes on the calling thread. Deterministic pseudo-random 1/16
// sample avoids alignment with periodic VU program sequences. Slow wait branches
// are measured every occurrence. Inclusive wall time, not CPU runtime.
class Scope
{
public:
    explicit Scope(Stage s, bool active = true, bool exact = false) : stage(s), enabled(active)
    {
        if (!enabled) return;
        static thread_local std::uint32_t rng = 0x3a921e7d;
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        sampled = exact || ((rng & 15u) == 0);
        if (sampled) start = Clock::now();
    }
    ~Scope()
    {
        if (!enabled) return;
        Counter& c = counters[stage];
        // Publish completion, never reset a writer's local state. An in-flight
        // event may land in an adjacent report; report intervals are approximate.
        if (sampled)
        {
            const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
            c.ns.fetch_add(static_cast<std::uint64_t>(elapsed), std::memory_order_relaxed);
            c.samples.fetch_add(1, std::memory_order_relaxed);
        }
        if (amount) c.amount.fetch_add(amount, std::memory_order_relaxed);
        c.calls.fetch_add(1, std::memory_order_relaxed);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    std::uint64_t amount = 0;
private:
    using Clock = std::chrono::steady_clock;
    Stage stage;
    bool enabled, sampled = false;
    Clock::time_point start{};
};

// Called only on the existing performance metrics update/reset path. Use
// exchanges rather than clearing live thread-owned counters. Boundary skew is
// at most concurrent completions, so discard first/transition windows.
inline void Drain(unsigned frames = 0)
{
    for (unsigned i = 0; i < Count; ++i)
    {
        auto& c = counters[i];
        const auto calls = c.calls.exchange(0, std::memory_order_relaxed);
        const auto samples = c.samples.exchange(0, std::memory_order_relaxed);
        const auto ns = c.ns.exchange(0, std::memory_order_relaxed);
        const auto amount = c.amount.exchange(0, std::memory_order_relaxed);
        if (!frames) continue;
        const double avg_ms = samples ? static_cast<double>(ns) / samples / 1000000.0 : 0.0;
        Console.WriteLnFmt("[SYNC_DIAG] stage={} frames={} calls={} samples={} sampled_wall_ms={:.3f} est_wall_ms_per_vs={:.3f} amount={}",
            names[i], frames, calls, samples, static_cast<double>(ns) / 1000000.0, avg_ms * calls / frames, amount);
    }
}
}
