#pragma once

#include <algorithm>
#include <cmath>

namespace yuki
{

using SceneUnit = float;

struct Vec2
{
    SceneUnit x = 0.0f;
    SceneUnit y = 0.0f;

    friend constexpr bool operator==(const Vec2 &, const Vec2 &) = default;
};

[[nodiscard]] constexpr Vec2 operator+(Vec2 lhs, Vec2 rhs) noexcept
{
    return {lhs.x + rhs.x, lhs.y + rhs.y};
}

[[nodiscard]] constexpr Vec2 operator-(Vec2 lhs, Vec2 rhs) noexcept
{
    return {lhs.x - rhs.x, lhs.y - rhs.y};
}

[[nodiscard]] constexpr Vec2 operator*(Vec2 value, SceneUnit scalar) noexcept
{
    return {value.x * scalar, value.y * scalar};
}

[[nodiscard]] constexpr Vec2 operator*(SceneUnit scalar, Vec2 value) noexcept
{
    return value * scalar;
}

[[nodiscard]] constexpr Vec2 operator/(Vec2 value, SceneUnit scalar) noexcept
{
    return {value.x / scalar, value.y / scalar};
}

constexpr Vec2 &operator+=(Vec2 &lhs, Vec2 rhs) noexcept
{
    lhs.x += rhs.x;
    lhs.y += rhs.y;
    return lhs;
}

[[nodiscard]] constexpr Vec2 componentMultiply(Vec2 lhs, Vec2 rhs) noexcept
{
    return {lhs.x * rhs.x, lhs.y * rhs.y};
}

struct Size
{
    SceneUnit width  = 0.0f;
    SceneUnit height = 0.0f;

    friend constexpr bool operator==(const Size &, const Size &) = default;
};

// A one-dimensional half-open interval: [begin, end).
struct Range
{
    SceneUnit begin = 0.0f;
    SceneUnit end   = 0.0f;

    [[nodiscard]] constexpr SceneUnit length() const noexcept
    {
        return std::max(end - begin, 0.0f);
    }

    [[nodiscard]] constexpr bool empty() const noexcept
    {
        return !(begin < end);
    }

    [[nodiscard]] constexpr bool contains(SceneUnit value) const noexcept
    {
        return value >= begin && value < end;
    }

    friend constexpr bool operator==(const Range &, const Range &) = default;
};

[[nodiscard]] constexpr Range intersection(Range lhs, Range rhs) noexcept
{
    const SceneUnit first = std::max(lhs.begin, rhs.begin);
    const SceneUnit last  = std::min(lhs.end, rhs.end);
    return last > first ? Range{first, last} : Range{first, first};
}

struct Rect
{
    SceneUnit left   = 0.0f;
    SceneUnit top    = 0.0f;
    SceneUnit right  = 0.0f;
    SceneUnit bottom = 0.0f;

    [[nodiscard]] constexpr SceneUnit width() const noexcept
    {
        return std::max(right - left, 0.0f);
    }

    [[nodiscard]] constexpr SceneUnit height() const noexcept
    {
        return std::max(bottom - top, 0.0f);
    }

    [[nodiscard]] constexpr Size size() const noexcept
    {
        return {width(), height()};
    }

    [[nodiscard]] constexpr bool empty() const noexcept
    {
        return !(left < right && top < bottom);
    }

    // Both axes use half-open containment.
    [[nodiscard]] constexpr bool contains(Vec2 point) const noexcept
    {
        return point.x >= left && point.x < right && point.y >= top &&
               point.y < bottom;
    }

    friend constexpr bool operator==(const Rect &, const Rect &) = default;
};

[[nodiscard]] constexpr Rect intersection(Rect lhs, Rect rhs) noexcept
{
    const SceneUnit left   = std::max(lhs.left, rhs.left);
    const SceneUnit top    = std::max(lhs.top, rhs.top);
    const SceneUnit right  = std::min(lhs.right, rhs.right);
    const SceneUnit bottom = std::min(lhs.bottom, rhs.bottom);
    return right > left && bottom > top ? Rect{left, top, right, bottom}
                                        : Rect{left, top, left, top};
}

[[nodiscard]] inline bool isFinite(Vec2 value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

[[nodiscard]] inline bool isFinite(Size value) noexcept
{
    return std::isfinite(value.width) && std::isfinite(value.height);
}

[[nodiscard]] inline bool isFinite(Range value) noexcept
{
    return std::isfinite(value.begin) && std::isfinite(value.end);
}

[[nodiscard]] inline bool isFinite(Rect value) noexcept
{
    return std::isfinite(value.left) && std::isfinite(value.top) &&
           std::isfinite(value.right) && std::isfinite(value.bottom);
}

}  // namespace yuki
