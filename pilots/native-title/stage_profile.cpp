#include "stage_profile.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
using Clock = std::chrono::steady_clock;
std::uint64_t now() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now().time_since_epoch()).count());
}
std::uint64_t bound(const char* name, std::uint64_t fallback) noexcept {
    const char* text = std::getenv(name);
    if (!text || !*text) return fallback;
    char* end = nullptr;
    const auto value = std::strtoull(text, &end, 10);
    return end && !*end ? value : fallback;
}
struct Profile {
    const bool enabled = [] { const char* p = std::getenv("XLLE_PILOT_STAGE_PROFILE");
                             return p && p[0] == '1' && !p[1]; }();
    const std::uint64_t from = bound("XLLE_PILOT_STAGE_FROM", 0);
    const std::uint64_t to = bound("XLLE_PILOT_STAGE_TO", std::numeric_limits<std::uint64_t>::max());
    std::atomic<bool> active{false};
    std::atomic<std::uint64_t> dsp_ns{0}, dsp_blocks{0};
    std::atomic<std::uint64_t> start{0}, end{0}, first_swap{0}, last_swap{0};
};
Profile& profile() { static Profile value; return value; }
}

extern "C" void pilot_stage_source_swap(std::uint64_t swap) {
    auto& p = profile();
    if (!p.enabled) return;
    if (swap >= p.from && swap < p.to) {
        if (!p.start.load(std::memory_order_relaxed)) {
            p.start.store(now(), std::memory_order_relaxed);
            p.first_swap.store(swap, std::memory_order_relaxed);
        }
        p.last_swap.store(swap, std::memory_order_relaxed);
        p.end.store(now(), std::memory_order_relaxed);
        p.active.store(true, std::memory_order_release);
    } else {
        if (p.active.exchange(false, std::memory_order_acq_rel)) p.end.store(now(), std::memory_order_relaxed);
    }
}
extern "C" std::uint64_t pilot_stage_dsp_begin() {
    return profile().active.load(std::memory_order_acquire) ? now() : 0;
}
extern "C" void pilot_stage_dsp_end(std::uint64_t begin) {
    auto& p = profile();
    if (!begin || !p.active.load(std::memory_order_acquire)) return;
    p.dsp_ns.fetch_add(now() - begin, std::memory_order_relaxed);
    p.dsp_blocks.fetch_add(1, std::memory_order_relaxed);
}
extern "C" void pilot_stage_report(FILE* output) {
    auto& p = profile();
    if (!p.enabled) return;
    p.active.store(false, std::memory_order_release);
    const auto start = p.start.load(std::memory_order_relaxed);
    const auto end = p.end.load(std::memory_order_relaxed);
    const auto wall = end >= start ? end - start : 0;
    const auto dsp = p.dsp_ns.load(std::memory_order_relaxed);
    std::fprintf(output, "[STAGES] {\"unit\":\"elapsed-ns\",\"first_source_swap\":%llu,"
        "\"last_source_swap\":%llu,\"source_window_ns\":%llu,\"dsp_graph_ns\":%llu,"
        "\"dsp_graph_blocks\":%llu,\"dsp_elapsed_percent_of_source_window\":%.6f,"
        "\"parallel_worker_not_exclusive_partition\":true,\"other_components\":\"unattributed\"}\n",
        static_cast<unsigned long long>(p.first_swap.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(p.last_swap.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(wall), static_cast<unsigned long long>(dsp),
        static_cast<unsigned long long>(p.dsp_blocks.load(std::memory_order_relaxed)),
        wall ? static_cast<double>(static_cast<long double>(dsp) * 100.0L / wall) : 0.0);
}
