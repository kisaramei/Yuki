#pragma once

#include <cstdint>
#include <random>

namespace yuki
{

class DeterministicRng
{
  public:
    explicit DeterministicRng(std::uint32_t seed = 0) noexcept;

    void seed(std::uint32_t value) noexcept;

    [[nodiscard]] std::uint32_t nextU32() noexcept;
    [[nodiscard]] float uniform01() noexcept;
    [[nodiscard]] float uniform(float minimum, float maximum) noexcept;

    // A fixed-cost Irwin-Hall approximation. It intentionally consumes
    // exactly twelve uniform samples and never uses a standard distribution.
    [[nodiscard]] float normal(float mean, float standardDeviation) noexcept;

  private:
    std::mt19937 engine_;
};

}  // namespace yuki
