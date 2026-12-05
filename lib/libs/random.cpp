//
// Created by Xomagat on 15.10.2026.
//

#include <atomic>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <utility>
#include "fab_cpp.h"

namespace
{

std::atomic<std::uint64_t> g_seed_seq{1};
std::uint64_t g_state = 0;
bool g_seeded = false;

inline std::uint64_t splitmix64(std::uint64_t& state) noexcept
{
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

inline std::uint64_t next_u64() noexcept
{
    if (!g_seeded)
    {
        const std::uint64_t t = static_cast<std::uint64_t>(std::time(nullptr));
        const std::uint64_t seq = g_seed_seq.fetch_add(1, std::memory_order_relaxed);
        g_state  = t ^ (seq * 0x9E3779B97F4A7C15ULL);
        g_seeded = true;
    }
    return splitmix64(g_state);
}

inline std::uint64_t bounded(std::uint64_t range) noexcept
{
    if (range == 0) return next_u64();
    const std::uint64_t limit = (0ULL - range) % range;
    std::uint64_t r;
    do { r = next_u64(); } while (r < limit);
    return r % range;
}

inline long long rand_range(long long lo, long long hi) noexcept
{
    if (lo > hi) std::swap(lo, hi);
    const std::uint64_t range = static_cast<std::uint64_t>(hi) - static_cast<std::uint64_t>(lo) + 1ULL;
    return static_cast<long long>(static_cast<std::uint64_t>(lo) + bounded(range));
}

inline double rand_unit_d() noexcept { return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0); }
inline float  rand_unit_f() noexcept { return static_cast<float>(next_u64() >> 40) * (1.0f / 16777216.0f); }

} // namespace

extern "C" void fab_set_seed(int s)
{
    g_state  = static_cast<std::uint64_t>(static_cast<unsigned>(s));
    g_seeded = true;
}

extern "C" int       fab_randi(int x, int y)             { return static_cast<int>(rand_range(x, y)); }
extern "C" short     fab_rands(short x, short y)         { return static_cast<short>(rand_range(x, y)); }
extern "C" long long fab_randl(long long x, long long y) { return rand_range(x, y); }

extern "C" float fab_randf(float x, float y)
{
    const float u = rand_unit_f();
    const float diff = y - x;
    if ((diff - diff) == 0.0f) return x + u * diff;
    return x * (1.0f - u) + y * u;
}

extern "C" double fab_randd(double x, double y)
{
    const double u = rand_unit_d();
    const double diff = y - x;
    if ((diff - diff) == 0.0) return x + u * diff;
    return x * (1.0 - u) + y * u;
}
