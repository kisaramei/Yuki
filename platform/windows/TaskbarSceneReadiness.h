#pragma once

#include <cstddef>
#include <cstdint>

namespace yuki::windows
{

enum class TaskbarSceneState : std::uint8_t
{
    pending,
    ready,
};

struct TaskbarSceneUpdate
{
    TaskbarSceneState previousState = TaskbarSceneState::pending;
    TaskbarSceneState state = TaskbarSceneState::pending;
    std::uint64_t     generation = 0;
    std::uint64_t     previousFingerprint = 0;
    std::uint64_t     fingerprint = 0;
    std::size_t       previousObserved = 0;
    std::size_t       observed = 0;
    bool              replacePreviousCapture = true;
    bool              useCurrentCapture = false;

    [[nodiscard]] constexpr bool recovered() const noexcept
    {
        return state == TaskbarSceneState::ready &&
               (previousState != TaskbarSceneState::ready ||
                previousObserved != observed);
    }

    [[nodiscard]] constexpr bool degraded() const noexcept
    {
        return previousState == TaskbarSceneState::ready &&
               state == TaskbarSceneState::pending;
    }

    [[nodiscard]] constexpr bool captureChanged() const noexcept
    {
        return previousFingerprint != fingerprint;
    }
};

// Tracks only Shell carrier readiness. DisplayRegistry and the per-display
// Overlay transaction remain the authority for whether a display scene can be
// committed. Every update replaces (never inherits) the preceding carrier set,
// which prevents a taskbar from the old topology leaking into the new scene.
class TaskbarSceneReadiness
{
  public:
    [[nodiscard]] constexpr TaskbarSceneUpdate topologyCommitted(
        bool        topologyChanged,
        bool        currentCaptureVerified,
        bool        continuityVerified,
        std::size_t currentObserved,
        std::uint64_t currentFingerprint) noexcept
    {
        if (!initialized_ || topologyChanged)
            ++generation_;
        initialized_ = true;
        return replace(currentCaptureVerified,
                       continuityVerified,
                       currentObserved,
                       currentFingerprint);
    }

    [[nodiscard]] constexpr TaskbarSceneUpdate periodicCapture(
        bool        currentCaptureVerified,
        bool        continuityVerified,
        std::size_t currentObserved,
        std::uint64_t currentFingerprint) noexcept
    {
        return replace(currentCaptureVerified,
                       continuityVerified,
                       currentObserved,
                       currentFingerprint);
    }

    [[nodiscard]] constexpr TaskbarSceneState state() const noexcept
    {
        return state_;
    }

    [[nodiscard]] constexpr std::uint64_t generation() const noexcept
    {
        return generation_;
    }

    [[nodiscard]] constexpr std::size_t observed() const noexcept
    {
        return observed_;
    }

    [[nodiscard]] constexpr std::uint64_t fingerprint() const noexcept
    {
        return fingerprint_;
    }

  private:
    [[nodiscard]] constexpr TaskbarSceneUpdate replace(
        bool        currentCaptureVerified,
        bool        continuityVerified,
        std::size_t currentObserved,
        std::uint64_t currentFingerprint) noexcept
    {
        TaskbarSceneUpdate update;
        update.previousState = state_;
        update.previousObserved = observed_;
        update.previousFingerprint = fingerprint_;
        update.generation = generation_;
        update.useCurrentCapture = currentCaptureVerified;

        state_ = currentCaptureVerified && continuityVerified
                     ? TaskbarSceneState::ready
                     : TaskbarSceneState::pending;
        observed_ = currentCaptureVerified ? currentObserved : 0;
        fingerprint_ = currentCaptureVerified ? currentFingerprint : 0;

        update.state = state_;
        update.observed = observed_;
        update.fingerprint = fingerprint_;
        return update;
    }

    bool              initialized_ = false;
    TaskbarSceneState state_ = TaskbarSceneState::pending;
    std::uint64_t     generation_ = 0;
    std::size_t       observed_ = 0;
    std::uint64_t     fingerprint_ = 0;
};

}  // namespace yuki::windows
