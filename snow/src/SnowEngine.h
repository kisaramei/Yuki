#pragma once

#include "WindowUtils.h"

#include <d2d1.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

struct Snowflake
{
    float x       = 0.0f;
    float y       = 0.0f;
    float speed   = 0.0f;
    float size    = 0.0f;
    float angle   = 0.0f;
    bool  landed  = false;
    float life    = 1.0f;
    float maxSize = 0.0f;
};

struct SnowEngineStats
{
    std::size_t  particleCount        = 0;
    std::size_t  landedCount          = 0;
    std::size_t  invalidParticleCount = 0;
    std::uint64_t bitmapCreateCount   = 0;
    std::uint64_t bitmapReleaseCount  = 0;
    bool          bitmapActive        = false;
};

class SnowEngine
{
  public:
    SnowEngine();
    ~SnowEngine();

    void Initialize(int screenWidth, int screenHeight);

    void Update(int                          screenWidth,
                int                          screenHeight,
                const std::vector<Obstacle> &obstacles,
                POINT                        mousePos,
                bool                         enableMouseInteraction);

    HRESULT Render(ID2D1HwndRenderTarget *renderTarget);
    void    DiscardDeviceResources();

    void SetFlakeCount(int count);
    void SetGravity(float gravity);
    void SetWind(float wind);
    void SetRandomSeed(std::uint32_t seed);

    std::uint32_t GetRandomSeed() const;
    SnowEngineStats GetStats() const;

  private:
    static constexpr int kDefaultFlakeCount = 1000;
    static constexpr int kMaximumFlakeCount = 5000;

    std::vector<Snowflake> m_snowflakes;

    float m_speedFactor = 1.0f;
    float m_windForce   = 0.0f;
    int   m_screenWidth  = 1;
    int   m_screenHeight = 1;

    POINT m_lastMouse          = {};
    bool  m_hasLastMouseSample = false;

    std::uint32_t m_randomSeed;
    std::mt19937  m_randomEngine;

    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_snowBitmap;
    std::uint64_t m_bitmapCreateCount  = 0;
    std::uint64_t m_bitmapReleaseCount = 0;

    float RandomFloat(float min, float max);
    float RandomNormal(float mean, float standardDeviation);
    void  ResetSnowflake(Snowflake &snowflake,
                         int        screenWidth,
                         int        screenHeight);
    HRESULT CreateSnowBitmap(ID2D1HwndRenderTarget *renderTarget);
};
