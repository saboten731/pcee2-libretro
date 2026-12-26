// SPDX-License-Identifier: GPL-3.0+
#pragma once

#include "common/Console.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <source_location>
#include <string_view>

namespace GSStageDiag
{
enum Stage : std::size_t
{
    Transfer, FlushPrim, HWDraw, Texture, TextureUpdate, Invalidate,
    VKRender, VKApplyState, VKSubmit, VKFence, VSync, Count
};

struct PassEndSite
{
    std::source_location location{};
    std::uint64_t count = 0;
};

struct Accumulator
{
    std::array<double, Count> ms{};
    std::array<std::uint64_t, Count> calls{};
    std::array<PassEndSite, 64> pass_end_sites{};
    std::array<std::uint64_t, 16> target_changes{};
    std::uint64_t pass_end_overflow = 0;
    unsigned frames = 0;
    unsigned samples = 0;
    bool sampling = true;
};

inline thread_local Accumulator accum;
inline void RecordPassEnd(std::source_location loc)
{
    if (!accum.sampling)
        return;
    for (PassEndSite& site : accum.pass_end_sites)
    {
        if (!site.count)
        {
            site.location = loc;
            site.count = 1;
            return;
        }
        if (site.location.line() == loc.line() &&
            std::string_view(site.location.file_name()) == loc.file_name())
        {
            ++site.count;
            return;
        }
    }
    ++accum.pass_end_overflow;
}

inline void RecordTargetChange(unsigned mask)
{
    if (accum.sampling && mask < accum.target_changes.size())
        ++accum.target_changes[mask];
}

struct Scope;
inline thread_local Scope* current = nullptr;

// Timing all calls in every fifth GS VS interval keeps the samples representative
// of both fields while avoiding a clock read on the majority of the hot path.
// Only exclusive elapsed times are counted, so nested draws, cache and driver
// operations cannot be double-counted.
struct Scope
{
    explicit Scope(Stage stage_) : stage(stage_)
    {
        if (!accum.sampling)
            return;
        active = true;
        parent = current;
        current = this;
        start = std::chrono::steady_clock::now();
    }
    ~Scope()
    {
        if (!active)
            return;
        const double elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        accum.ms[stage] += elapsed - children;
        ++accum.calls[stage];
        current = parent;
        if (parent)
            parent->children += elapsed;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

    Stage stage;
    bool active = false;
    Scope* parent = nullptr;
    double children = 0;
    std::chrono::steady_clock::time_point start{};
};

struct FrameEnd
{
    ~FrameEnd()
    {
        if (accum.sampling)
            ++accum.samples;
        ++accum.frames;
        if (accum.frames == 120)
        {
            const double n = static_cast<double>(accum.samples);
            const auto ms = [n](Stage s) { return accum.ms[s] / n; };
            const auto calls = [n](Stage s) { return static_cast<double>(accum.calls[s]) / n; };
            Console.WriteLnFmt("[GS_STAGE_DIAG] vs={} sampled={} exclusive_ms gif={:.3f} flush={:.3f} hw_draw={:.3f} tex_lookup={:.3f} tex_update={:.3f} invalidate={:.3f} vk_render={:.3f} vk_apply={:.3f} vk_submit={:.3f} vk_fence={:.3f} vsync={:.3f} calls gif={:.1f} flush={:.1f} hw_draw={:.1f} tex_lookup={:.1f} tex_update={:.1f} invalidate={:.1f} vk_render={:.1f} vk_apply={:.1f} vk_submit={:.1f} vk_fence={:.1f}",
                accum.frames, accum.samples, ms(Transfer), ms(FlushPrim), ms(HWDraw),
                ms(Texture), ms(TextureUpdate), ms(Invalidate), ms(VKRender), ms(VKApplyState),
                ms(VKSubmit), ms(VKFence), ms(VSync), calls(Transfer), calls(FlushPrim),
                calls(HWDraw), calls(Texture), calls(TextureUpdate), calls(Invalidate),
                calls(VKRender), calls(VKApplyState), calls(VKSubmit), calls(VKFence));
            std::uint64_t pass_total = accum.pass_end_overflow;
            for (const PassEndSite& site : accum.pass_end_sites)
            {
                if (!site.count)
                    break;
                const std::string_view path(site.location.file_name());
                const auto last = path.find_last_of("/\\");
                const std::string_view filename = last == std::string_view::npos ? path : path.substr(last + 1);
                pass_total += site.count;
                Console.WriteLnFmt("[GS_PASS_DIAG] site={}:{} sampled={} count={} per_vs={:.2f}",
                    filename, site.location.line(), accum.samples, site.count, static_cast<double>(site.count) / n);
            }
            Console.WriteLnFmt("[GS_PASS_DIAG] total={} overflow={} sampled={}", pass_total, accum.pass_end_overflow, accum.samples);
            for (unsigned i = 0; i < accum.target_changes.size(); ++i)
            {
                if (accum.target_changes[i])
                    Console.WriteLnFmt("[GS_PASS_TARGET] mask={} sampled={} count={} per_vs={:.2f}",
                        i, accum.samples, accum.target_changes[i], static_cast<double>(accum.target_changes[i]) / n);
            }
            accum = {};
        }
        accum.sampling = (accum.frames % 5) == 0;
    }
};
} // namespace GSStageDiag
