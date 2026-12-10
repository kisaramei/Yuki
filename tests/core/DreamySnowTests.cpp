#include "yuki/dreamy/DreamySnowConfig.h"
#include "yuki/dreamy/DreamySnowEngine.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string_view>

namespace
{
class Checker
{
  public:
    void check(bool condition, std::string_view msg)
    {
        ++total_;
        if (!condition)
        {
            ++failed_;
            std::cerr << "FAIL: " << msg << '\n';
        }
    }

    [[nodiscard]] int finish() const
    {
        if (failed_ == 0)
        {
            std::cout << "PASS: " << total_ << " dreamy snow checks\n";
            return 0;
        }
        std::cerr << "FAILED: " << failed_ << " of " << total_
                  << " dreamy snow checks\n";
        return 1;
    }

  private:
    int total_  = 0;
    int failed_ = 0;
};

[[nodiscard]] yuki::TrackedScene makeSingleDisplayScene(float width  = 800.0f,
                                                        float height = 400.0f)
{
    yuki::TrackedScene scene;
    scene.revision               = 1;
    scene.timestampNanoseconds   = 1'000'000'000;
    scene.windowObservationValid = true;
    scene.displays.push_back(
        {{1}, {width, height}, {width, height}, {1.0f, 1.0f}, false});
    scene.carriers.push_back(
        {{100}, {1}, {0.0f, height - 0.5f, width, height}, true});
    return scene;
}

[[nodiscard]] std::size_t countSandInColumnRange(const yuki::DreamySandBand &band,
                                                 std::uint32_t colBegin,
                                                 std::uint32_t colEnd)
{
    std::size_t count = 0;
    for (std::uint32_t gy = 0; gy < band.gridHeight; ++gy)
    {
        for (std::uint32_t gx = colBegin;
             gx < colEnd && gx < band.gridWidth;
             ++gx)
        {
            if (band.cells[static_cast<std::size_t>(gy) * band.gridWidth + gx] !=
                0U)
            {
                ++count;
            }
        }
    }
    return count;
}

[[nodiscard]] std::uint32_t maxColumnRows(const yuki::DreamySandBand &band)
{
    std::uint32_t maxH = 0;
    for (std::uint32_t gx = 0; gx < band.gridWidth; ++gx)
    {
        for (std::uint32_t gy = 0; gy < band.gridHeight; ++gy)
        {
            if (band.cells[static_cast<std::size_t>(gy) * band.gridWidth + gx] !=
                0U)
            {
                maxH = std::max(maxH, band.gridHeight - gy);
                break;
            }
        }
    }
    return maxH;
}

}  // namespace

int main()
{
    Checker t;

    // 1. Default Twilight Snowscape 4-layer depth & 5..10 pearlescent blossom crystal check
    {
        yuki::DreamySnowEngine engine(20261129U);
        const auto             scene = makeSingleDisplayScene(1920.0f, 1080.0f);
        engine.reset(scene);
        engine.step(scene);

        yuki::DreamyRenderFrame frame;
        engine.buildRenderFrame({1}, frame);

        t.check(frame.palette == yuki::DreamyPalette::twilightSnowscape,
                "default palette is twilightSnowscape");
        t.check(!frame.bokeh.empty(), "near-lens milky snow puffs exist");
        t.check(!frame.fluffs.empty(), "starry dust and irregular snow flocks exist");
        t.check(frame.crystals.size() >= 5U && frame.crystals.size() <= 10U,
                "default crystal count stays in 5..10 sweet spot on 1080p");

        bool hasStarDust   = false;
        bool hasSnowFlocks = false;
        for (const auto &f : frame.fluffs)
        {
            if (f.isStarDust)
                hasStarDust = true;
            else if (f.stretchX > 1.0f)
                hasSnowFlocks = true;
        }
        t.check(hasStarDust && hasSnowFlocks,
                "twilight snowscape spawns both 3D starry dust and organic irregular flocks");

        bool allNearLensPuffs = true;
        for (const auto &b : frame.bokeh)
            allNearLensPuffs = allNearLensPuffs && b.isNearLensPuff;
        t.check(allNearLensPuffs,
                "twilight foreground puffs use near-lens milky motion mode");

        bool crystalDistinct = true;
        for (const auto &c : frame.crystals)
        {
            crystalDistinct = crystalDistinct &&
                              (c.radius >= 8.5f && c.radius <= 14.5f) &&
                              (c.tiltScale >= 0.56f && c.tiltScale <= 1.01f);
        }
        t.check(crystalDistinct,
                "blossom crystals have crisp medium-large size and 3D flutter tilt");
    }

    // 2. Rounded-corner inset + thickness cap + overhang slope sliding + roof avalanche + non-vanishing flakes
    {
        yuki::DreamySnowEngine engine(777U);
        yuki::DreamySnowConfig cfg;
        cfg.densityScale      = 2.2f;
        cfg.maxPileHeightDip  = 24.0f; // 12 rows cap on bottom
        cfg.bottomMeltEnabled = false;
        cfg.snowInFrontOfWindows = false;
        engine.setConfig(cfg);

        yuki::TrackedScene scene = makeSingleDisplayScene(480.0f, 320.0f);
        // Floating window at x=[150, 330], y=[130, 250]
        scene.windowStates.push_back({{42}, yuki::WindowPresence::active});
        scene.windowSnowSupports.push_back(
            {{42},
             {1},
             yuki::WindowSnowSupportState::eligibleVisible,
             false,
             {150.0f, 330.0f},
             130.0f});
        scene.carriers.insert(
            scene.carriers.begin(),
            {{420},
             {1},
             {150.0f, 130.0f, 330.0f, 130.5f},
             true,
             {42},
             {150.0f, 330.0f},
             130.0f});
        scene.windowOverhangs.push_back(
            {{42}, {1}, {150.0f, 130.0f, 330.0f, 250.0f}});

        engine.reset(scene);

        for (int i = 0; i < 120; ++i)
            engine.step(scene);

        yuki::DreamyRenderFrame earlyFrame;
        engine.buildRenderFrame({1}, earlyFrame);
        t.check(!earlyFrame.roofPiles.empty(),
                "window roof accumulates snow grains");
        if (!earlyFrame.roofPiles.empty())
        {
            t.check(earlyFrame.roofPiles[0].leftDip >= 158.0f,
                    "window roof is inset away from Win11 rounded corners");
        }

        // Verify windowMasks is published for renderer occlusion, and behind-window 3D snow flows continuously without sticking on left border!
        t.check(earlyFrame.windowMasks.size() == 1U,
                "floating window occlusion mask is published to renderer");

        std::size_t stuckOnLeftBorder = 0;
        std::size_t behindWindowCount = 0;
        for (const auto &f : earlyFrame.fluffs)
        {
            if (std::fabs(f.center.x - 149.0f) < 1.2f &&
                f.center.y > 135.0f && f.center.y < 245.0f)
            {
                ++stuckOnLeftBorder;
            }
            if (f.center.x > 155.0f && f.center.x < 325.0f &&
                f.center.y > 140.0f && f.center.y < 245.0f)
            {
                ++behindWindowCount;
            }
        }
        t.check(stuckOnLeftBorder < 8U,
                "snowflakes do not pile up stuck along window vertical side border");
        t.check(behindWindowCount > 0U,
                "snowflakes flow continuously behind window mask without being erased");

        const std::size_t earlyCenterUnderWindow =
            countSandInColumnRange(earlyFrame.bottomSand, 112U, 128U);
        t.check(earlyCenterUnderWindow == 0U,
                "window overhang shields center ground beneath window from direct snowfall");

        // Run longer: verify undulating dune cap holds AND side dunes slide under window overhang!
        for (int i = 0; i < 1600; ++i)
            engine.step(scene);

        yuki::DreamyRenderFrame slidFrame;
        engine.buildRenderFrame({1}, slidFrame);
        t.check(maxColumnRows(slidFrame.bottomSand) <= 12U,
                "bottom snowbank strictly respects maxPileHeightDip ceiling");

        // Verify Mode A undulating snowdrift profile (peaks and valleys, not a flat constant bar!)
        std::uint32_t minLeftDuneH = 999U;
        std::uint32_t maxLeftDuneH = 0U;
        for (std::uint32_t gx = 8U; gx < 68U; ++gx)
        {
            std::uint32_t colH = 0U;
            for (std::uint32_t gy = 0U; gy < slidFrame.bottomSand.gridHeight; ++gy)
            {
                if (slidFrame.bottomSand.cells[
                        static_cast<std::size_t>(gy) * slidFrame.bottomSand.gridWidth +
                        gx] != 0U)
                {
                    colH = slidFrame.bottomSand.gridHeight - gy;
                    break;
                }
            }
            minLeftDuneH = std::min(minLeftDuneH, colH);
            maxLeftDuneH = std::max(maxLeftDuneH, colH);
        }
        t.check(maxLeftDuneH >= minLeftDuneH + 2U,
                "steady-state snowbank forms undulating natural dunes instead of a flat bar");

        const std::size_t slidUnderWindowEdge =
            countSandInColumnRange(slidFrame.bottomSand, 80U, 160U);
        t.check(slidUnderWindowEdge > 20U,
                "bottom snowdrifts slide down natural sand slopes into window overhang shadow");

        const auto beforeMoveStats = engine.stats();
        t.check(beforeMoveStats.roofGrainCount > 18U,
                "undulating snowdrift accumulated on window roof before drag");

        // Simulate custom-titlebar SetWindowPos drag (motionActive stays false, overhang moves with window!)
        scene.windowSnowSupports[0].physicalHorizontal = {168.0f, 348.0f};
        scene.windowSnowSupports[0].physicalTop        = 142.0f;
        scene.carriers[0].bounds = {168.0f, 142.0f, 348.0f, 142.5f};
        scene.carriers[0].physicalHorizontal = {168.0f, 348.0f};
        scene.windowOverhangs[0].bounds      = {168.0f, 142.0f, 348.0f, 262.0f};

        engine.step(scene);
        const auto detachStats = engine.stats();
        t.check(detachStats.roofGrainCount == 0U,
                "custom-titlebar window drag detaches all roof snow immediately");
        t.check(detachStats.avalancheCount >= beforeMoveStats.roofGrainCount,
                "detached roof snow survives in foreground avalanche without vanishing");
        t.check(detachStats.airborneFlakeCount == beforeMoveStats.airborneFlakeCount,
                "dragging window across screen never erases airborne snowflakes");

        for (int i = 0; i < 35; ++i)
            engine.step(scene);
        const auto afterCascadeStats = engine.stats();
        t.check(afterCascadeStats.sandGrainCount > beforeMoveStats.sandGrainCount,
                "roof snow cascades rapidly onto bottom sandpile within ~0.5s");
    }

    // 3. Mouse pointer repulsion & surface sand brushing
    {
        yuki::DreamySnowEngine engine(999U);
        yuki::DreamySnowConfig cfg;
        cfg.densityScale      = 2.0f;
        cfg.bottomMeltEnabled = false;
        engine.setConfig(cfg);

        yuki::TrackedScene scene = makeSingleDisplayScene(360.0f, 260.0f);
        engine.reset(scene);
        for (int i = 0; i < 300; ++i)
            engine.step(scene);

        const auto beforeBrush = engine.stats();
        t.check(beforeBrush.sandGrainCount > 40U, "sandpile ready for mouse brush");

        scene.pointer.valid             = true;
        scene.pointer.moving            = true;
        scene.pointer.displayId         = {1};
        scene.pointer.position          = {180.0f, 254.0f};
        scene.pointer.velocityPerSecond = {420.0f, -60.0f};
        engine.step(scene);

        const auto afterBrush = engine.stats();
        t.check(afterBrush.avalancheCount > 0U,
                "sweeping mouse briskly across snowpile kicks up surface sand grains");
    }

    // 4. Gradual Scheme-B top trickle on density increase, smooth fade-out on decrease,
    //    rich 250% Twilight medium snow flocks, and steady non-reversing wind direction
    {
        yuki::DreamySnowEngine engine(20261130U);
        yuki::DreamySnowConfig cfg;
        cfg.densityScale = 0.6f;
        cfg.windStrength = 0.15f;
        engine.setConfig(cfg);

        const auto scene = makeSingleDisplayScene(1920.0f, 1080.0f);
        engine.reset(scene);
        engine.step(scene);
        const std::size_t lowCount = engine.stats().airborneFlakeCount;

        // Increase density sharply (60% -> 250% max): must trickle in gradually, NOT dump a wall on frame 1!
        cfg.densityScale = 2.5f;
        engine.setConfig(cfg);
        engine.step(scene);
        const std::size_t afterOneStepUp = engine.stats().airborneFlakeCount;
        t.check(afterOneStepUp > lowCount && afterOneStepUp <= lowCount + 16U,
                "increasing density trickles new snowflakes gently from top instead of dumping a curtain wall");

        for (int i = 0; i < 450; ++i)
            engine.step(scene);
        const std::size_t fullMaxCount = engine.stats().airborneFlakeCount;
        t.check(fullMaxCount > 1500U,
                "gradual top trickle reaches full heavy-snow quota over ~7s");

        yuki::DreamyRenderFrame maxFrame;
        engine.buildRenderFrame({1}, maxFrame);
        std::size_t mediumFlockCount = 0U;
        for (const auto &f : maxFrame.fluffs)
        {
            if (!f.isStarDust)
                ++mediumFlockCount;
        }
        t.check(mediumFlockCount >= 650U && maxFrame.bokeh.size() >= 30U,
                "twilight snowscape at 250% max density has >=650 medium flocks and >=30 foreground puffs");

        // Verify wind stays steadily rightward over 12s without flipping left-right
        bool steadyRightwardDrift = true;
        for (int sample = 0; sample < 24; ++sample)
        {
            yuki::DreamyRenderFrame fA;
            engine.buildRenderFrame({1}, fA);
            for (int k = 0; k < 30; ++k)
                engine.step(scene);
            yuki::DreamyRenderFrame fB;
            engine.buildRenderFrame({1}, fB);

            double sumDx  = 0.0;
            int    paired = 0;
            const std::size_t n = std::min(fA.fluffs.size(), fB.fluffs.size());
            for (std::size_t idx = 0; idx < n; ++idx)
            {
                const float dx = fB.fluffs[idx].center.x - fA.fluffs[idx].center.x;
                const float dy = fB.fluffs[idx].center.y - fA.fluffs[idx].center.y;
                if (dy > 2.0f && std::fabs(dx) < 200.0f)
                {
                    sumDx += dx;
                    ++paired;
                }
            }
            if (paired > 20 && sumDx <= 0.0)
                steadyRightwardDrift = false;
        }
        t.check(steadyRightwardDrift,
                "long-breathing wind field maintains steady rightward drift without left-right reversals");

        // Decrease density sharply (250% -> 40%): must fade out smoothly, NOT pop-delete on frame 1!
        const std::size_t beforeDrop = engine.stats().airborneFlakeCount;
        cfg.densityScale             = 0.4f;
        engine.setConfig(cfg);
        engine.step(scene);
        const std::size_t afterOneStepDown = engine.stats().airborneFlakeCount;
        t.check(afterOneStepDown + 20U >= beforeDrop,
                "decreasing density does not pop-erase airborne snowflakes on frame 1");

        for (int i = 0; i < 120; ++i)
            engine.step(scene);
        const std::size_t afterSmoothRetire = engine.stats().airborneFlakeCount;
        t.check(afterSmoothRetire < beforeDrop / 2U,
                "excess snowflakes smoothly fade out and retire within ~2s");
    }

    return t.finish();
}
