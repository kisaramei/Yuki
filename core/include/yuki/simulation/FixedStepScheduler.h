#pragma once

#include <chrono>
#include <cstdint>

namespace yuki
{

struct FixedStepPlan
{
    std::uint32_t steps              = 0;
    std::uint64_t droppedSteps       = 0;
    double        interpolationAlpha = 0.0;
};

class FixedStepScheduler
{
  public:
    static constexpr std::uint32_t kStepsPerSecond    = 60;
    static constexpr std::uint32_t kMaximumCatchUpSteps = 4;

    [[nodiscard]] FixedStepPlan
    consume(std::chrono::nanoseconds elapsed) noexcept;

    void reset() noexcept;

    [[nodiscard]] std::uint64_t totalDroppedSteps() const noexcept
    {
        return totalDroppedSteps_;
    }

  private:
    // One step is exactly 1,000,000,000 scaled units. This represents 1/60 s
    // without rounding the step to an integer nanosecond duration.
    std::uint64_t scaledRemainder_ = 0;
    std::uint64_t totalDroppedSteps_ = 0;
};

}  // namespace yuki
