// SPDX-License-Identifier: GPL-3.0+
#pragma once

#include "common/Console.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstddef>

namespace GSStageDiag
{
enum Stage : std::size_t
{
    Transfer, FlushPrim, HWDraw, Texture, TextureUpdate, Invalidate,
    VKRender, VKApplyState, VKSubmit, VKFence, VSync, Count
};

struct Accumulator
{
    std::array<double, Count> ms{};
    std::array<std::uint64_t, Count> calls{};
    std::uint64_t pipeline_lookups = 0;
    std::uint64_t pipeline_hits = 0;
    std::uint64_t descriptor_apply_calls = 0;
    std::uint64_t descriptor_builder_uses = 0;
    unsigned frames = 0;
    unsigned samples = 0;
    bool sampling = true;
};

inline thread_local Accumulator accum;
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
            Console.WriteLnFmt("[GS_VK_FASTPATH] sampled={} pipeline_lookups={} pipeline_hits={} descriptor_apply_calls={} descriptor_builder_uses={}",
                accum.samples, accum.pipeline_lookups, accum.pipeline_hits,
                accum.descriptor_apply_calls, accum.descriptor_builder_uses);
            accum = {};
        }
        accum.sampling = (accum.frames % 5) == 0;
    }
};
} // namespace GSStageDiag
