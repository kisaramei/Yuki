#include "SnowEngine.h"

#include <algorithm>
#include <cmath>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace
{
constexpr float kSpawnMargin = 300.0f;
constexpr float kTwoPi       = 6.28318530718f;

bool IsFiniteSnowflake(const Snowflake &snowflake)
{
    constexpr float kStateTolerance = 0.0001f;
    return std::isfinite(snowflake.x) && std::isfinite(snowflake.y) &&
           std::isfinite(snowflake.speed) && std::isfinite(snowflake.size) &&
           std::isfinite(snowflake.angle) && std::isfinite(snowflake.life) &&
           std::isfinite(snowflake.maxSize) && snowflake.speed > 0.0f &&
           snowflake.size > 0.0f &&
           snowflake.size <= snowflake.maxSize + kStateTolerance &&
           snowflake.life > 0.0f &&
           snowflake.life <= 1.0f + kStateTolerance &&
           snowflake.maxSize >= 2.5f - kStateTolerance &&
           snowflake.maxSize <= 12.0f + kStateTolerance;
}
}  // namespace

SnowEngine::SnowEngine()
    : m_randomSeed(std::random_device{}()), m_randomEngine(m_randomSeed)
{
}

SnowEngine::~SnowEngine() { DiscardDeviceResources(); }

void SnowEngine::DiscardDeviceResources()
{
    if (m_snowBitmap)
    {
        m_snowBitmap.Reset();
        ++m_bitmapReleaseCount;
    }
}

float SnowEngine::RandomFloat(float min, float max)
{
    std::uniform_real_distribution<float> distribution(min, max);
    return distribution(m_randomEngine);
}

float SnowEngine::RandomNormal(float mean, float standardDeviation)
{
    std::normal_distribution<float> distribution(mean, standardDeviation);
    return distribution(m_randomEngine);
}

void SnowEngine::ResetSnowflake(Snowflake &snowflake,
                                int        screenWidth,
                                int        screenHeight)
{
    screenWidth  = std::max(screenWidth, 1);
    screenHeight = std::max(screenHeight, 1);

    snowflake = {};
    snowflake.landed = false;
    snowflake.life   = 1.0f;
    snowflake.x = RandomFloat(-kSpawnMargin,
                              static_cast<float>(screenWidth) + kSpawnMargin);
    snowflake.y = RandomFloat(-50.0f, -10.0f);

    float rawSize = RandomNormal(5.0f, 2.0f);
    if (rawSize < 2.5f)
        rawSize = 2.5f;
    if (rawSize > 12.0f)
        rawSize = 12.0f;
    snowflake.maxSize   = rawSize;
    snowflake.size      = rawSize;

    const float baseSpeed = 1.0f + (snowflake.size - 2.5f) * 0.4f;
    snowflake.speed = std::max(baseSpeed + RandomNormal(0.0f, 0.2f), 0.5f);
    snowflake.angle = RandomFloat(0.0f, kTwoPi);
}

void SnowEngine::Initialize(int screenWidth, int screenHeight)
{
    m_screenWidth  = std::max(screenWidth, 1);
    m_screenHeight = std::max(screenHeight, 1);
    m_lastMouse          = {};
    m_hasLastMouseSample = false;

    m_snowflakes.clear();
    m_snowflakes.reserve(kMaximumFlakeCount);
    m_snowflakes.resize(kDefaultFlakeCount);

    const float initialHeight =
        static_cast<float>(std::max(m_screenHeight, 5));
    for (auto &snowflake : m_snowflakes)
    {
        // Preserve the MVP's initial visual distribution while explicitly
        // initializing every field that later update paths read.
        snowflake = {};
        snowflake.x = RandomFloat(0.0f, static_cast<float>(m_screenWidth));
        snowflake.y = RandomFloat(-initialHeight, -5.0f);
        snowflake.speed   = RandomFloat(1.0f, 2.0f);
        snowflake.size    = RandomFloat(3.0f, 6.0f);
        snowflake.angle   = RandomFloat(0.0f, kTwoPi);
        snowflake.landed  = false;
        snowflake.life    = 1.0f;
        snowflake.maxSize = snowflake.size;
    }
}

void SnowEngine::Update(int                          screenWidth,
                        int                          screenHeight,
                        const std::vector<Obstacle> &obstacles,
                        POINT                        mousePos,
                        bool                         enableMouseInteraction)
{
    m_screenWidth  = std::max(screenWidth, 1);
    m_screenHeight = std::max(screenHeight, 1);

    constexpr float interactionRadius = 100.0f;
    constexpr float forceStrength     = 20.0f;

    const bool isMouseMoving =
        m_hasLastMouseSample &&
        (mousePos.x != m_lastMouse.x || mousePos.y != m_lastMouse.y);

    for (auto &snowflake : m_snowflakes)
    {
        if (snowflake.landed)
        {
            bool isStillSafe = false;
            for (const auto &obstacle : obstacles)
            {
                if (snowflake.x >= obstacle.rect.left &&
                    snowflake.x <= obstacle.rect.right &&
                    snowflake.y >= obstacle.rect.top &&
                    snowflake.y <= obstacle.rect.bottom)
                {
                    if (std::fabs(snowflake.y -
                                  static_cast<float>(obstacle.rect.top)) < 10.0f)
                    {
                        isStillSafe = obstacle.canAccumulate;
                    }
                    break;
                }
            }

            if (!isStillSafe)
            {
                snowflake.landed = false;
                snowflake.y += 2.0f;
                continue;
            }

            constexpr float meltSpeed = 0.005f;
            snowflake.life -= meltSpeed;
            snowflake.size = snowflake.maxSize * snowflake.life;

            if (snowflake.life <= 0.0f)
                ResetSnowflake(snowflake, m_screenWidth, m_screenHeight);
            continue;
        }

        if (enableMouseInteraction && isMouseMoving)
        {
            const float dx     = snowflake.x - static_cast<float>(mousePos.x);
            const float dy     = snowflake.y - static_cast<float>(mousePos.y);
            const float distSq = dx * dx + dy * dy;
            constexpr float radiusSq = interactionRadius * interactionRadius;

            if (distSq < radiusSq && distSq > 1.0f)
            {
                const float distance = std::sqrt(distSq);
                const float dirX     = dx / distance;
                const float dirY     = dy / distance;
                const float power =
                    (1.0f - distance / interactionRadius) * forceStrength;

                snowflake.x += dirX * power;
                snowflake.y += dirY * power;
                snowflake.x += dirX * power * 0.1f;
            }
        }

        const float frequency = 0.02f + (10.0f - snowflake.size) * 0.005f;
        snowflake.angle += frequency;

        const float swing = std::sin(snowflake.angle) * 0.5f;
        const float effectiveWind = m_windForce * (snowflake.speed * 0.5f);
        snowflake.x += effectiveWind + swing;
        snowflake.y += snowflake.speed * m_speedFactor;

        if (snowflake.y > 0.0f && snowflake.y < m_screenHeight)
        {
            for (std::size_t i = 0; i < obstacles.size(); ++i)
            {
                const auto &obstacle = obstacles[i];
                if (snowflake.x < obstacle.rect.left ||
                    snowflake.x > obstacle.rect.right)
                    continue;

                if (snowflake.y < obstacle.rect.top ||
                    snowflake.y > obstacle.rect.top + snowflake.speed + 5.0f)
                    continue;

                if (!obstacle.canAccumulate)
                    continue;

                bool isOccluded = false;
                for (std::size_t j = 0; j < i; ++j)
                {
                    const auto &higherObstacle = obstacles[j];
                    if (snowflake.x >= higherObstacle.rect.left &&
                        snowflake.x <= higherObstacle.rect.right &&
                        snowflake.y >= higherObstacle.rect.top &&
                        snowflake.y <= higherObstacle.rect.bottom)
                    {
                        isOccluded = true;
                        break;
                    }
                }

                if (!isOccluded)
                {
                    snowflake.y      = static_cast<float>(obstacle.rect.top);
                    snowflake.landed = true;
                    snowflake.life   = 1.0f;
                    break;
                }
            }
        }

        if (snowflake.y > m_screenHeight)
            ResetSnowflake(snowflake, m_screenWidth, m_screenHeight);

        if (snowflake.x > m_screenWidth + kSpawnMargin)
            snowflake.x = -kSpawnMargin;
        if (snowflake.x < -kSpawnMargin)
            snowflake.x = static_cast<float>(m_screenWidth) + kSpawnMargin;
    }

    // The previous sample is advanced even when interaction is disabled or
    // there are no particles, so enabling it cannot replay stale movement.
    m_lastMouse          = mousePos;
    m_hasLastMouseSample = true;
}

HRESULT SnowEngine::CreateSnowBitmap(ID2D1HwndRenderTarget *renderTarget)
{
    if (!renderTarget)
        return E_INVALIDARG;

    ComPtr<ID2D1BitmapRenderTarget> compatibleRenderTarget;
    const D2D1_SIZE_F size = D2D1::SizeF(32.0f, 32.0f);
    HRESULT hr = renderTarget->CreateCompatibleRenderTarget(
        size, compatibleRenderTarget.GetAddressOf());
    if (FAILED(hr))
        return hr;

    D2D1_GRADIENT_STOP gradientStops[] = {
        {0.0f, D2D1::ColorF(D2D1::ColorF::White, 1.0f)},
        {1.0f, D2D1::ColorF(D2D1::ColorF::White, 0.0f)}};

    ComPtr<ID2D1GradientStopCollection> stopCollection;
    hr = compatibleRenderTarget->CreateGradientStopCollection(
        gradientStops,
        ARRAYSIZE(gradientStops),
        D2D1_GAMMA_2_2,
        D2D1_EXTEND_MODE_CLAMP,
        stopCollection.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1RadialGradientBrush> brush;
    hr = compatibleRenderTarget->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(16.0f, 16.0f),
            D2D1::Point2F(0.0f, 0.0f),
            16.0f,
            16.0f),
        stopCollection.Get(),
        brush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    compatibleRenderTarget->BeginDraw();
    compatibleRenderTarget->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    compatibleRenderTarget->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 16.0f, 16.0f),
        brush.Get());

    hr = compatibleRenderTarget->EndDraw();
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1Bitmap> bitmap;
    hr = compatibleRenderTarget->GetBitmap(bitmap.GetAddressOf());
    if (FAILED(hr))
        return hr;

    m_snowBitmap = std::move(bitmap);
    ++m_bitmapCreateCount;
    return S_OK;
}

HRESULT SnowEngine::Render(ID2D1HwndRenderTarget *renderTarget)
{
    if (!renderTarget)
        return E_INVALIDARG;

    if (!m_snowBitmap)
    {
        const HRESULT hr = CreateSnowBitmap(renderTarget);
        if (FAILED(hr))
            return hr;
    }

    renderTarget->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (const auto &snowflake : m_snowflakes)
    {
        if (snowflake.size <= 0.1f || !IsFiniteSnowflake(snowflake))
            continue;

        float opacity = 0.8f;
        if (snowflake.landed)
            opacity *= snowflake.life;

        const D2D1_RECT_F destination = D2D1::RectF(
            snowflake.x - snowflake.size,
            snowflake.y - snowflake.size,
            snowflake.x + snowflake.size,
            snowflake.y + snowflake.size);
        renderTarget->DrawBitmap(m_snowBitmap.Get(),
                                 destination,
                                 opacity,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    return S_OK;
}

void SnowEngine::SetFlakeCount(int count)
{
    if (count < 0)
        count = 0;
    if (count > kMaximumFlakeCount)
        count = kMaximumFlakeCount;
    const std::size_t requestedCount = static_cast<std::size_t>(count);
    const std::size_t previousCount  = m_snowflakes.size();

    if (requestedCount > previousCount)
    {
        m_snowflakes.resize(requestedCount);
        for (std::size_t i = previousCount; i < requestedCount; ++i)
            ResetSnowflake(m_snowflakes[i], m_screenWidth, m_screenHeight);
    }
    else if (requestedCount < previousCount)
    {
        m_snowflakes.resize(requestedCount);
    }
}

void SnowEngine::SetGravity(float gravity) { m_speedFactor = gravity; }

void SnowEngine::SetWind(float wind) { m_windForce = wind; }

void SnowEngine::SetRandomSeed(std::uint32_t seed)
{
    m_randomSeed = seed;
    m_randomEngine.seed(m_randomSeed);
}

std::uint32_t SnowEngine::GetRandomSeed() const { return m_randomSeed; }

SnowEngineStats SnowEngine::GetStats() const
{
    SnowEngineStats stats;
    stats.particleCount        = m_snowflakes.size();
    stats.bitmapCreateCount    = m_bitmapCreateCount;
    stats.bitmapReleaseCount   = m_bitmapReleaseCount;
    stats.bitmapActive         = static_cast<bool>(m_snowBitmap);

    for (const auto &snowflake : m_snowflakes)
    {
        if (snowflake.landed)
            ++stats.landedCount;
        if (!IsFiniteSnowflake(snowflake))
            ++stats.invalidParticleCount;
    }
    return stats;
}
