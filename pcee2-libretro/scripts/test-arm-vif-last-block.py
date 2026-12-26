#!/usr/bin/env python3
"""Host regression test of ARM VIF last-key cache and real HashBucket.

Run from a checkout with Python 3 and a GNU-compatible C++20 host compiler:
    python3 pcee2-libretro/scripts/test-arm-vif-last-block.py
    python3 pcee2-libretro/scripts/test-arm-vif-last-block.py --cxx clang++

The test supplies allocator and logging stubs, so no PCSX2 build/dependencies
or game data are required. It verifies selected code pointer/length, not ARM
JIT execution or performance. Allocator deliberately always moves on realloc.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

HARNESS = r"""
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#define pxFailRel(...) std::abort()
struct StubDevCon { template<class... A> void Warning(A&&...) {} };
inline StubDevCon DevCon;
#include "common/AlignedMalloc.h"
#if defined(_WIN32)
#undef pcsx2_aligned_realloc
#else
void* _aligned_malloc(size_t size, size_t align)
{
    void* p = nullptr;
    if (posix_memalign(&p, align, size) != 0) return nullptr;
    return p;
}
void _aligned_free(void* p) { free(p); }
#endif
void* pcsx2_aligned_realloc(void* p, size_t n, size_t a, size_t old)
{
    // Allocate first, guaranteeing the replacement is not the original address.
    void* q = _aligned_malloc(n, a);
    if (q && p) {
        memcpy(q, p, std::min(n, old));
        _aligned_free(p);
    }
    return q;
}
#include "arm64/VifLastBlock.h"
nVifBlock make(u16 h, u32 k0, u32 k1, uintptr_t addr, u16 len)
{
    nVifBlock b{};
    b.hash_key = h;
    b.key0 = k0;
    b.key1 = k1;
    b.startPtr = addr;
    b.length = len;
    return b;
}
int main()
{
    VifLastBlock cache, other_vif;
    HashBucket bucket;
    bucket.reset();

    const auto a = make(0x0c01, 1, 2, 0x1000, 16);
    assert(!cache.Find(a));
    bucket.add(a);
    const auto* original = bucket.find(a);
    const auto original_addr = reinterpret_cast<uintptr_t>(original);
    cache.Remember(*original);
    assert(cache.Find(a)->startPtr == 0x1000 && cache.Find(a)->length == 16);
    assert(!other_vif.Find(a));

    auto k = a; k.hash_key++; assert(!cache.Find(k));
    k = a; k.key0++; assert(!cache.Find(k));
    k = a; k.key1++; assert(!cache.Find(k));

    const auto b = make(a.hash_key, 9, 2, 0x2000, 32);
    bucket.add(b);
    assert(reinterpret_cast<uintptr_t>(bucket.find(a)) != original_addr);
    assert(cache.Find(a)->startPtr == 0x1000 && cache.Find(a)->length == 16);
    assert(!cache.Find(b));
    cache.Remember(*bucket.find(b));
    assert(cache.Find(b)->startPtr == 0x2000);

    // dVifCompile also returns its caller's stack-local block on a miss.
    {
        auto compiled = make(0x1d10, 11, 12, 0x3000, 80);
        cache.Remember(compiled);
        compiled.length = 0;
        compiled.startPtr = 0;
    }
    const auto stack_key = make(0x1d10, 11, 12, 0, 0);
    assert(cache.Find(stack_key)->startPtr == 0x3000 && cache.Find(stack_key)->length == 80);

    // Reset and code-cache rollover: same key/address reused with new length.
    cache.Reset();
    bucket.reset();
    assert(!cache.Find(stack_key));
    auto updated = make(a.hash_key, a.key0, a.key1, a.startPtr, 64);
    bucket.add(updated);
    cache.Remember(*bucket.find(updated));
    assert(cache.Find(a)->startPtr == 0x1000 && cache.Find(a)->length == 64);

    // Release; empty/zero code pointers are never hits.
    cache.Reset();
    bucket.clear();
    assert(!cache.Find(updated));
    cache.Remember(make(a.hash_key, a.key0, a.key1, 0, 16));
    assert(!cache.Find(a));
    bucket.reset();

    std::mt19937 gen(42);
    unsigned hits = 0, misses = 0;
    for (unsigned i = 0; i < 100000; ++i) {
        if (i % 10000 == 0) { cache.Reset(); bucket.reset(); }
        const auto n = gen() % 32;
        const auto q = make(0x1c21, n, n + 1, 0x4000 + n * 64, 16 + n * 16);
        auto* expected = bucket.find(q);
        if (!expected) { bucket.add(q); expected = bucket.find(q); }
        const auto* got = cache.Find(q);
        if (got) { ++hits; }
        else { ++misses; got = expected; cache.Remember(*got); }
        assert(got->startPtr == expected->startPtr && got->length == expected->length);
    }
    printf("100000 lookups exact, hits=%u misses=%u; mismatch/realloc/stack/reset/release/rollover PASS\n", hits, misses);
}
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"),
                        help="GNU-compatible C++ compiler executable (default CXX or c++)")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    with tempfile.TemporaryDirectory(prefix="vif-last-block-test-") as tmp:
        tmp = Path(tmp)
        source = tmp / "test.cpp"
        executable = tmp / ("test.exe" if os.name == "nt" else "test")
        source.write_text(HARNESS, encoding="utf-8")
        subprocess.run([args.cxx, "-std=gnu++20", "-O2", "-I", str(root),
                        "-I", str(root / "pcsx2"), str(source), "-o", str(executable)],
                       check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
