#include "yuki/dreamy/DreamySnowConfig.h"
#include "yuki/dreamy/DreamySnowEngine.h"

#include <algorithm>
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

        for (int i = 0; i < 260; ++i)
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
        for (int i = 0; i < 450; ++i)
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

    // 5. True calm zero-wind (no net rightward bias) + Pure 3-layer Sakura petal rain
    {
        yuki::DreamySnowEngine engine(20261218U);
        const auto             scene = makeSingleDisplayScene(1920.0f, 1080.0f);

        // Zero-wind balance check over first 12s (mean horizontal displacement per 0.5s window stays near zero)
        yuki::DreamySnowConfig calmCfg{};
        calmCfg.windStrength = 0.0f;
        engine.setConfig(calmCfg);
        engine.reset(scene);
        bool balancedCalmDrift = true;
        for (int sample = 0; sample < 24; ++sample)
        {
            yuki::DreamyRenderFrame fA;
            engine.buildRenderFrame({1}, fA);
            for (int k = 0; k < 30; ++k)
                engine.step(scene);
            yuki::DreamyRenderFrame fB;
            engine.buildRenderFrame({1}, fB);

            double            sumDx  = 0.0;
            int               paired = 0;
            const std::size_t n = std::min(fA.fluffs.size(), fB.fluffs.size());
            for (std::size_t idx = 0U; idx < n; ++idx)
            {
                const float dx = fB.fluffs[idx].center.x - fA.fluffs[idx].center.x;
                const float dy = fB.fluffs[idx].center.y - fA.fluffs[idx].center.y;
                if (dy > 1.0f && std::fabs(dx) < 200.0f)
                {
                    sumDx += dx;
                    ++paired;
                }
            }
            if (paired > 20)
            {
                const double meanDx = sumDx / static_cast<double>(paired);
                if (std::fabs(meanDx) >= 0.75)
                    balancedCalmDrift = false;
            }
        }
        t.check(balancedCalmDrift,
                "zero-wind mode produces balanced calm air with zero net rightward bias");

        // All 2 themes obey crystalCount == 0 and crystalCount > 0
        for (const yuki::DreamyPalette pal :
             {yuki::DreamyPalette::twilightSnowscape,
              yuki::DreamyPalette::sakuraBlossom})
        {
            yuki::DreamySnowConfig cfg{};
            cfg.palette      = pal;
            cfg.crystalCount = 0U;
            engine.setConfig(cfg);
            engine.reset(scene);
            yuki::DreamyRenderFrame zeroCrystalFrame;
            engine.buildRenderFrame({1}, zeroCrystalFrame);
            t.check(zeroCrystalFrame.crystals.empty(),
                    "both flagship themes obey crystalCount == 0");

            cfg.crystalCount = 8U;
            engine.setConfig(cfg);
            engine.reset(scene);
            engine.step(scene);
            yuki::DreamyRenderFrame activeFrame;
            engine.buildRenderFrame({1}, activeFrame);
            t.check(!activeFrame.crystals.empty(),
                    "both flagship themes spawn foreground hero sprites when crystalCount > 0");
        }

        // Sakura 3 full petal layers (zero tiny dots!) & dual-axis zero-wind glide-tumble
        yuki::DreamySnowConfig sakuraCfg{};
        sakuraCfg.palette      = yuki::DreamyPalette::sakuraBlossom;
        sakuraCfg.windStrength = 0.0f;
        engine.setConfig(sakuraCfg);
        engine.reset(scene);
        for (int i = 0; i < 15; ++i)
            engine.step(scene);
        yuki::DreamyRenderFrame sakuraFrame;
        engine.buildRenderFrame({1}, sakuraFrame);

        bool allFluffsAreFullPetals = !sakuraFrame.fluffs.empty();
        for (const auto &f : sakuraFrame.fluffs)
        {
            if (f.radius < 6.0f)
                allFluffsAreFullPetals = false;
        }
        bool allHeroPetalsLarge = !sakuraFrame.crystals.empty();
        bool hasDualAxisTilt    = false;
        for (const auto &c : sakuraFrame.crystals)
        {
            if (c.radius < 14.5f)
                allHeroPetalsLarge = false;
            if (c.tiltScaleY < 0.99f)
                hasDualAxisTilt = true;
        }
        t.check(allFluffsAreFullPetals && allHeroPetalsLarge &&
                    !sakuraFrame.bokeh.empty(),
                "sakuraBlossom renders 3 full petal layers with zero tiny snow dots");
        t.check(hasDualAxisTilt,
                "sakura petals exhibit dual-axis 3D glide-tumble scaling even at zero wind");
    }

    // 6. Top-down launch & theme-switch startup (100% above y=0 at t=0, gradual top-to-bottom accumulation)
    {
        yuki::DreamySnowEngine engine(20261219U);
        const auto             scene = makeSingleDisplayScene(1920.0f, 1080.0f);

        for (const yuki::DreamyPalette pal :
             {yuki::DreamyPalette::twilightSnowscape,
              yuki::DreamyPalette::sakuraBlossom})
        {
            yuki::DreamySnowConfig cfg{};
            cfg.palette = pal;
            engine.setConfig(cfg);
            engine.reset(scene);

            yuki::DreamyRenderFrame startupFrame;
            engine.buildRenderFrame({1}, startupFrame);
            bool allAboveTopEdge = !startupFrame.bokeh.empty() &&
                                   !startupFrame.fluffs.empty() &&
                                   !startupFrame.crystals.empty();
            for (const auto &b : startupFrame.bokeh)
            {
                if (b.center.y + b.radius > 0.0f)
                    allAboveTopEdge = false;
            }
            for (const auto &f : startupFrame.fluffs)
            {
                if (f.center.y + f.radius > 0.0f)
                    allAboveTopEdge = false;
            }
            for (const auto &c : startupFrame.crystals)
            {
                if (c.center.y + c.radius > 0.0f)
                    allAboveTopEdge = false;
            }
            const auto startupStats = engine.stats();
            t.check(allAboveTopEdge && startupStats.sandGrainCount == 0U &&
                        startupStats.roofGrainCount == 0U,
                    "startup spawns 100% of particles strictly above top edge with empty snowbank");
        }

        // Progressive 1080p cascade: 1.5s top entry -> 7.5s mid descent -> 22.5s bottom accumulation
        yuki::DreamySnowConfig snowCfg{};
        snowCfg.palette           = yuki::DreamyPalette::twilightSnowscape;
        snowCfg.bottomMeltEnabled = false;
        engine.setConfig(snowCfg);
        engine.reset(scene);

        for (int i = 0; i < 90; ++i)
            engine.step(scene);
        yuki::DreamyRenderFrame earlyFrame;
        engine.buildRenderFrame({1}, earlyFrame);
        std::size_t upperCount15 = 0U;
        std::size_t lowerCount15 = 0U;
        for (const auto &f : earlyFrame.fluffs)
        {
            if (f.center.y >= 0.0f && f.center.y < 360.0f)
                ++upperCount15;
            else if (f.center.y >= 360.0f)
                ++lowerCount15;
        }
        t.check(upperCount15 > 0U && lowerCount15 == 0U &&
                    engine.stats().sandGrainCount == 0U,
                "at 1.5s snowflakes enter from the top while lower screen and bottom remain clear");

        for (int i = 0; i < 360; ++i)
            engine.step(scene);
        yuki::DreamyRenderFrame midFrame;
        engine.buildRenderFrame({1}, midFrame);
        std::size_t midCount75 = 0U;
        for (const auto &f : midFrame.fluffs)
        {
            if (f.center.y >= 300.0f && f.center.y < 850.0f)
                ++midCount75;
        }
        t.check(midCount75 > 0U,
                "by 7.5s snowflakes descend into the middle band of the display");

        for (int i = 0; i < 900; ++i)
            engine.step(scene);
        const std::size_t grainsBeforeSwitch = engine.stats().sandGrainCount;
        t.check(grainsBeforeSwitch > 0U,
                "by 22.5s descending snowflakes accumulate onto the bottom snowbank");

        // Early-launch theme switch (at 1.5s): inherits upper-screen descent wavefront without popping full-screen,
        // fades in softly over ~0.45s, and preserves zero lower-screen particles across both switch directions.
        {
            yuki::DreamySnowEngine earlySwitchEngine(20261220U);
            yuki::DreamySnowConfig earlyCfg{};
            earlyCfg.palette = yuki::DreamyPalette::twilightSnowscape;
            earlySwitchEngine.setConfig(earlyCfg);
            earlySwitchEngine.reset(scene);

            for (int i = 0; i < 90; ++i)
                earlySwitchEngine.step(scene);

            earlyCfg.palette = yuki::DreamyPalette::sakuraBlossom;
            earlySwitchEngine.setConfig(earlyCfg);
            yuki::DreamyRenderFrame switchedEarlyFrame;
            earlySwitchEngine.buildRenderFrame({1}, switchedEarlyFrame);

            std::size_t upperSakura     = 0U;
            std::size_t lowerSakuraAny  = 0U;
            float       maxEarlyOpacity = 0.0f;
            for (const auto &f : switchedEarlyFrame.fluffs)
            {
                if (f.center.y >= 0.0f && f.center.y < 360.0f)
                {
                    ++upperSakura;
                    maxEarlyOpacity = std::max(maxEarlyOpacity, f.opacity);
                }
                else if (f.center.y >= 360.0f)
                {
                    ++lowerSakuraAny;
                }
            }
            for (const auto &c : switchedEarlyFrame.crystals)
            {
                if (c.center.y >= 360.0f)
                    ++lowerSakuraAny;
            }
            for (const auto &b : switchedEarlyFrame.bokeh)
            {
                if (b.center.y >= 360.0f)
                    ++lowerSakuraAny;
            }
            t.check(upperSakura > 0U && lowerSakuraAny == 0U &&
                        maxEarlyOpacity > 0.0f && maxEarlyOpacity < 0.25f,
                    "early theme switch at 1.5s inherits upper-screen descent with soft fade-in and zero lower pop-in");

            for (int i = 0; i < 30; ++i)
                earlySwitchEngine.step(scene);
            yuki::DreamyRenderFrame fadedInEarlyFrame;
            earlySwitchEngine.buildRenderFrame({1}, fadedInEarlyFrame);
            float       maxFadedInEarly = 0.0f;
            std::size_t bottomHalfEarly = 0U;
            for (const auto &f : fadedInEarlyFrame.fluffs)
            {
                maxFadedInEarly = std::max(maxFadedInEarly, f.opacity);
                if (f.center.y >= 540.0f)
                    ++bottomHalfEarly;
            }
            for (const auto &c : fadedInEarlyFrame.crystals)
            {
                maxFadedInEarly = std::max(maxFadedInEarly, c.opacity);
                if (c.center.y >= 540.0f)
                    ++bottomHalfEarly;
            }
            for (const auto &b : fadedInEarlyFrame.bokeh)
            {
                if (b.center.y >= 540.0f)
                    ++bottomHalfEarly;
            }
            t.check(maxFadedInEarly > 0.80f && bottomHalfEarly == 0U,
                    "early theme switch fades in to full opacity within ~0.5s while keeping bottom half clear");

            earlyCfg.palette = yuki::DreamyPalette::twilightSnowscape;
            earlySwitchEngine.setConfig(earlyCfg);
            yuki::DreamyRenderFrame switchedBackFrame;
            earlySwitchEngine.buildRenderFrame({1}, switchedBackFrame);
            std::size_t bottomHalfBack = 0U;
            for (const auto &f : switchedBackFrame.fluffs)
            {
                if (f.center.y >= 540.0f)
                    ++bottomHalfBack;
            }
            for (const auto &c : switchedBackFrame.crystals)
            {
                if (c.center.y >= 540.0f)
                    ++bottomHalfBack;
            }
            for (const auto &b : switchedBackFrame.bokeh)
            {
                if (b.center.y >= 540.0f)
                    ++bottomHalfBack;
            }
            t.check(bottomHalfBack == 0U && !switchedBackFrame.fluffs.empty(),
                    "switching back from sakura to twilight also preserves the falling wavefront");
        }

        // Steady-state theme switch (at 22.5s): preserves accumulated snowbank, spans full screen, and fades in smoothly
        snowCfg.palette = yuki::DreamyPalette::sakuraBlossom;
        engine.setConfig(snowCfg);
        yuki::DreamyRenderFrame switchFrame;
        engine.buildRenderFrame({1}, switchFrame);
        std::size_t topBand     = 0U;
        std::size_t midBand     = 0U;
        std::size_t lowerBand   = 0U;
        float       maxOpacity0 = 0.0f;
        for (const auto &f : switchFrame.fluffs)
        {
            maxOpacity0 = std::max(maxOpacity0, f.opacity);
            if (f.center.y >= 0.0f && f.center.y < 360.0f)
                ++topBand;
            else if (f.center.y >= 360.0f && f.center.y < 720.0f)
                ++midBand;
            else if (f.center.y >= 720.0f && f.center.y <= 1080.0f)
                ++lowerBand;
        }
        t.check(topBand > 0U && midBand > 0U && lowerBand > 0U &&
                    maxOpacity0 > 0.0f && maxOpacity0 < 0.25f &&
                    engine.stats().sandGrainCount == grainsBeforeSwitch,
                "steady-state palette switch keeps snowbank, spans full screen, and starts with soft fade-in");

        for (int i = 0; i < 30; ++i)
            engine.step(scene);
        yuki::DreamyRenderFrame switchSettledFrame;
        engine.buildRenderFrame({1}, switchSettledFrame);
        float maxOpacity30 = 0.0f;
        for (const auto &c : switchSettledFrame.crystals)
            maxOpacity30 = std::max(maxOpacity30, c.opacity);
        t.check(maxOpacity30 > 0.85f,
                "steady-state palette switch reaches full petal opacity within ~0.5s");
    }

    return t.finish();
}
