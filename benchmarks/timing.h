#pragma once

// Timing of single operations with the CPU's time-stamp counter.

#include <x86intrin.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

// Time-stamp counter. The fences stop the CPU from moving measured work across the reads.
inline std::uint64_t ReadTsc()
{
    _mm_lfence();
    const std::uint64_t tsc = __rdtsc();
    _mm_lfence();
    return tsc;
}

inline double NsPerTick()
{
    static const double value = []
    {
        const auto start = std::chrono::steady_clock::now();
        const std::uint64_t startTsc = ReadTsc();
        while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(200))
        {
        }
        const std::uint64_t stopTsc = ReadTsc();
        const std::chrono::duration<double, std::nano> elapsed = std::chrono::steady_clock::now() - start;
        return elapsed.count() / static_cast<double>(stopTsc - startTsc);
    }();
    return value;
}

// In nanoseconds. Reorders the samples.
inline double Percentile(std::vector<std::uint32_t> &samples, double fraction)
{
    if (samples.empty())
        return 0;
    const auto index = static_cast<std::size_t>(fraction * static_cast<double>(samples.size() - 1));
    std::nth_element(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(index), samples.end());
    return samples[index] * NsPerTick();
}
