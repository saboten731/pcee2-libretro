// Experimental, default-off ARM VU optimizations for isolated A/B testing.
#pragma once
#include <atomic>
namespace ArmVUTrial
{
inline std::atomic_bool xgkick_compact{false};
inline std::atomic_bool vif_last_cache{false};
}
