#include "yuki/simulation/FixedStepScheduler.h"

#include <algorithm>
#include <limits>

namespace yuki
{

FixedStepPlan
FixedStepScheduler::consume(std::chrono::nanoseconds elapsed) noexcept
{
    constexpr std::uint64_t kScaledUnitsPerStep = 1'000'000'000ULL;

    if (elapsed.count() <= 0)
    {
        return {0,
                0,
                static_cast<double>(scaledRemainder_) /
                    static_cast<double>(kScaledUnitsPerStep)};
    }

    const std::uint64_t nanoseconds =
        static_cast<std::uint64_t>(elapsed.count());
    const std::uint64_t wholeSeconds = nanoseconds / kScaledUnitsPerStep;
    const std::uint64_t remainderNanoseconds =
        nanoseconds % kScaledUnitsPerStep;

    std::uint64_t dueSteps = wholeSeconds * kStepsPerSecond;
    const std::uint64_t scaled =
        scaledRemainder_ + remainderNanoseconds * kStepsPerSecond;
    dueSteps += scaled / kScaledUnitsPerStep;
    scaledRemainder_ = scaled % kScaledUnitsPerStep;

    const std::uint32_t executableSteps = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(dueSteps, kMaximumCatchUpSteps));
    const std::uint64_t droppedSteps = dueSteps - executableSteps;

    if (std::numeric_limits<std::uint64_t>::max() - totalDroppedSteps_ <
        droppedSteps)
        totalDroppedSteps_ = std::numeric_limits<std::uint64_t>::max();
    else
        totalDroppedSteps_ += droppedSteps;

    return {executableSteps,
            droppedSteps,
            static_cast<double>(scaledRemainder_) /
                static_cast<double>(kScaledUnitsPerStep)};
}

void FixedStepScheduler::reset() noexcept
{
    scaledRemainder_ = 0;
    totalDroppedSteps_ = 0;
}

}  // namespace yuki
