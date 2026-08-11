#include "yuki/simulation/DeterministicRng.h"

#include <cmath>

namespace yuki
{

DeterministicRng::DeterministicRng(std::uint32_t seed) noexcept : engine_(seed)
{
}

void DeterministicRng::seed(std::uint32_t value) noexcept
{
    engine_.seed(value);
}

std::uint32_t DeterministicRng::nextU32() noexcept
{
    return engine_();
}

float DeterministicRng::uniform01() noexcept
{
    // Mapping the high 24 bits is completely specified and exactly
    // representable in binary32. The result is in [0, 1).
    constexpr float kInverse24BitRange = 1.0f / 16'777'216.0f;
    return static_cast<float>(nextU32() >> 8U) * kInverse24BitRange;
}

float DeterministicRng::uniform(float minimum, float maximum) noexcept
{
    if (!std::isfinite(minimum) || !std::isfinite(maximum) ||
        !(minimum < maximum))
        return minimum;

    const float sample = uniform01();
    const float span   = maximum - minimum;
    if (std::isfinite(span))
    {
        // The volatile store fixes the binary32 rounding point and prevents
        // one compiler from contracting this mapping into an FMA while
        // another emits separate multiply/add operations.
        const volatile float scaled = span * sample;
        return minimum + scaled;
    }

    // A finite pair can still overflow when its span is evaluated in float
    // (for example -FLT_MAX..+FLT_MAX). Widen only that exceptional path.
    const double widened =
        static_cast<double>(minimum) +
        (static_cast<double>(maximum) - static_cast<double>(minimum)) *
            static_cast<double>(sample);
    return static_cast<float>(widened);
}

float DeterministicRng::normal(float mean, float standardDeviation) noexcept
{
    if (!std::isfinite(mean) || !std::isfinite(standardDeviation) ||
        !(standardDeviation > 0.0f))
        return mean;

    float sum = 0.0f;
    for (int sample = 0; sample < 12; ++sample)
        sum += uniform01();
    const volatile float scaled = standardDeviation * (sum - 6.0f);
    return mean + scaled;
}

}  // namespace yuki
