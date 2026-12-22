#include "yuki/ui/ConsolePresenter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace yuki
{

ConsoleThemeTokens ConsolePresenter::themeTokens(bool lightTheme) noexcept
{
    if (lightTheme)
    {
        return {
            0xF6F1EBU,
            0xD2C3B3U,
            0xE3D7C9U,
            0x362B22U,
            0x615041U,
            0x8A7867U,
            0x49A38CU,
            0xEAE1D6U,
            0xD1C4B4U,
        };
    }
    return {
        0x131820U,
        0x2A3646U,
        0x202A37U,
        0xEEF3F7U,
        0xB5C2D1U,
        0x7B8C9EU,
        0x9CDCC6U,
        0x1A222EU,
        0x2D3847U,
    };
}

float ConsolePresenter::sliderToNormalized(const DreamySnowConfig &config,
                                           ConsoleSliderKind       slider) noexcept
{
    switch (slider)
    {
    case ConsoleSliderKind::density:
        return std::clamp(config.densityScale / 2.5f, 0.0f, 1.0f);
    case ConsoleSliderKind::fallSpeed:
        return std::clamp((config.fallSpeedScale - 0.25f) / 2.25f, 0.0f, 1.0f);
    case ConsoleSliderKind::windStrength:
        return std::clamp((config.windStrength + 2.0f) / 4.0f, 0.0f, 1.0f);
    case ConsoleSliderKind::pileHeight:
        return std::clamp((config.maxPileHeightDip - 8.0f) / 48.0f, 0.0f, 1.0f);
    case ConsoleSliderKind::crystalCount:
    default:
        return std::clamp(
            static_cast<float>(config.crystalCount) / 36.0f, 0.0f, 1.0f);
    }
}

CharacterReaction ConsolePresenter::applyNormalizedSlider(
    DreamySnowConfig &config,
    ConsoleSliderKind slider,
    float             normalized01)
{
    const float       t = std::clamp(normalized01, 0.0f, 1.0f);
    CharacterReaction reaction{};

    switch (slider)
    {
    case ConsoleSliderKind::density: {
        const int   step5   = static_cast<int>(std::lround(t * 50.0f));
        const float prevVal = config.densityScale;
        config.densityScale = static_cast<float>(step5) * 0.05f;
        if (config.densityScale <= 0.001f && prevVal > 0.001f)
        {
            reaction.hasMessage = true;
            reaction.expression = CharacterExpression::focused;
            reaction.durationMs = 3000ULL;
            reaction.bounce     = false;
            reaction.textUtf8   = "密度 0%？开着飘雪软件不下雪，你是在验收我的零功耗待机吗？";
        }
        else if (config.densityScale >= 2.0f && prevVal < 2.0f)
        {
            reaction.hasMessage = true;
            reaction.expression = CharacterExpression::smug;
            reaction.durationMs = 3000ULL;
            reaction.bounce     = false;
            reaction.textUtf8   = "200%+ 暴风雪拉满！行吧，风扇要是转起来可别怪本女仆没提醒你。";
        }
        break;
    }
    case ConsoleSliderKind::fallSpeed: {
        const int step5       = static_cast<int>(std::lround(5.0f + t * 45.0f));
        config.fallSpeedScale = static_cast<float>(step5) * 0.05f;
        break;
    }
    case ConsoleSliderKind::windStrength: {
        const int   step1 = (std::fabs(t - 0.5f) < 0.020f)
                                ? 0
                                : static_cast<int>(std::lround(-20.0f + t * 40.0f));
        const float prevW = std::fabs(config.windStrength);
        config.windStrength =
            (step1 == 0) ? 0.0f : (static_cast<float>(step1) * 0.1f);
        if (std::fabs(config.windStrength) >= 1.5f && prevW < 1.5f)
        {
            reaction.hasMessage = true;
            reaction.expression = CharacterExpression::surprised;
            reaction.durationMs = 3000ULL;
            reaction.bounce     = false;
            reaction.textUtf8   = "喂，风速拉这么猛，我的冰薄荷侧马尾都要被吹成螺旋桨了！";
        }
        break;
    }
    case ConsoleSliderKind::pileHeight: {
        const float previousHeight = config.maxPileHeightDip;
        const int dp = static_cast<int>(std::lround(8.0f + t * 48.0f));
        config.maxPileHeightDip = static_cast<float>(std::clamp(dp, 8, 56));
        if (config.maxPileHeightDip >= 48.0f && previousHeight < 48.0f)
        {
            reaction = {true, CharacterExpression::smug, 3000ULL, false,
                        "积雪厚度拉这么高，你是想把任务栏埋进雪窝里冬眠吗？"};
        }
        break;
    }
    case ConsoleSliderKind::crystalCount:
    default: {
        const auto previousCount = config.crystalCount;
        const int cnt = static_cast<int>(std::lround(t * 36.0f));
        config.crystalCount = static_cast<std::uint32_t>(std::clamp(cnt, 0, 36));
        if (config.crystalCount == 0U && previousCount > 0U)
        {
            reaction = {true, CharacterExpression::focused, 3000ULL, false,
                        "大号六角羽晶全关了，现在只留细碎漫雪陪你专注干活。"};
        }
        break;
    }
    }
    if (reaction.hasMessage)
        expression_ = reaction.expression;
    return reaction;
}

std::string ConsolePresenter::formatSliderValueUtf8(
    const DreamySnowConfig &config,
    ConsoleSliderKind       slider)
{
    char buf[32]{};
    switch (slider)
    {
    case ConsoleSliderKind::density:
        std::snprintf(buf,
                      sizeof(buf),
                      "%d %%",
                      static_cast<int>(std::lround(config.densityScale * 100.0f)));
        break;
    case ConsoleSliderKind::fallSpeed:
        std::snprintf(
            buf, sizeof(buf), "%.2f x", static_cast<double>(config.fallSpeedScale));
        break;
    case ConsoleSliderKind::windStrength:
        if (std::fabs(config.windStrength) < 0.05f)
        {
            std::snprintf(buf, sizeof(buf), "无风");
        }
        else if (config.windStrength > 0.0f)
        {
            std::snprintf(buf,
                          sizeof(buf),
                          "右 %.1f",
                          static_cast<double>(config.windStrength));
        }
        else
        {
            std::snprintf(buf,
                          sizeof(buf),
                          "左 %.1f",
                          static_cast<double>(std::fabs(config.windStrength)));
        }
        break;
    case ConsoleSliderKind::pileHeight:
        std::snprintf(buf,
                      sizeof(buf),
                      "%d dp",
                      static_cast<int>(std::lround(config.maxPileHeightDip)));
        break;
    case ConsoleSliderKind::crystalCount:
    default:
        std::snprintf(buf,
                      sizeof(buf),
                      config.palette == DreamyPalette::sakuraBlossom ? "%u 瓣"
                                                                     : "%u 颗",
                      config.crystalCount);
        break;
    }
    return std::string(buf);
}

CharacterReaction ConsolePresenter::reactToEvent(
    CharacterTriggerEvent event,
    const AppSettings    &settings,
    bool                  autoStartEnabled,
    const std::string    &extraTagUtf8)
{
    CharacterReaction r{};
    r.hasMessage = true;
    r.durationMs = 3400ULL;
    r.bounce     = true;

    switch (event)
    {
    case CharacterTriggerEvent::consoleOpened:
        r.expression = CharacterExpression::happy;
        r.textUtf8   = "本女仆执勤中。参数随便调，反正弄乱了也有我给你兜底。";
        break;

    case CharacterTriggerEvent::openedLateNight:
        r.expression = CharacterExpression::sleepy;
        r.textUtf8   = "都几点了还在折腾桌面？看两眼雪赶紧去睡，别熬出黑眼圈让我看着心烦。";
        break;

    case CharacterTriggerEvent::themeSwitched:
        r.expression = settings.lightTheme
                           ? CharacterExpression::happy
                           : CharacterExpression::calm;
        r.textUtf8 = settings.lightTheme
                         ? "换上「奶咖」暖调咯，跟本女仆这身摩卡裙配燕麦开衫很搭吧？"
                         : "切回「冬夜」执勤模式，深色底看冰晶最通透。";
        break;

    case CharacterTriggerEvent::pauseToggled:
        r.expression = settings.paused
                           ? CharacterExpression::sleepy
                           : CharacterExpression::happy;
        r.textUtf8 = settings.paused
                         ? "飘雪暂停待机，正好让显卡歇口气，本女仆去泡杯红茶。"
                         : "恢复漫雪执勤！桌面交给我看着就行。";
        break;

    case CharacterTriggerEvent::paletteChanged:
        switch (settings.snow.palette)
        {
        case DreamyPalette::sakuraBlossom:
            r.expression = CharacterExpression::happy;
            r.textUtf8   = "切到「春樱吹雪」啦！整片屏幕都是染井吉野樱，是不是比小雪点好看多了？";
            break;
        case DreamyPalette::twilightSnowscape:
        default:
            r.expression = CharacterExpression::happy;
            r.textUtf8   = "「暮色漫雪」——本女仆特调的写实冬夜羽晶，耐看度第一。";
            break;
        }
        break;

    case CharacterTriggerEvent::backdropModeChanged:
        switch (settings.snow.backdropMode)
        {
        case DreamyBackdropMode::lightBackdrop:
            r.expression = CharacterExpression::happy;
            r.textUtf8   = "开启「晴冬冰晶」浅底高对比模式！纯白壁纸上每颗雪晶都清清楚楚。";
            break;
        case DreamyBackdropMode::darkBackdrop:
            r.expression = CharacterExpression::calm;
            r.textUtf8   = "锁定「深底珠光」档咯，保留一点轻柔冷影，滑过白窗口也看得见。";
            break;
        case DreamyBackdropMode::autoDetect:
        default:
            r.expression = CharacterExpression::happy;
            r.textUtf8   = "底色适配切回自动识别啦，壁纸一换我就会自己调整雪花对比度。";
            break;
        }
        break;

    case CharacterTriggerEvent::frontSnowToggled:
        r.expression = settings.snow.snowInFrontOfWindows
                           ? CharacterExpression::happy
                           : CharacterExpression::focused;
        r.textUtf8 = settings.snow.snowInFrontOfWindows
                         ? "已开启「窗口前飘雪」，就算网页最大化铺满屏幕也能看雪啦。"
                         : "已切回「仅壁纸背景雪」，窗口区域严密遮挡，绝不挡字。";
        break;

    case CharacterTriggerEvent::pointerInteractionToggled:
        r.expression = settings.snow.pointerInteractionEnabled
                           ? CharacterExpression::happy
                           : CharacterExpression::calm;
        r.textUtf8 = settings.snow.pointerInteractionEnabled
                         ? "鼠标推雪开好啦，划过桌面和雪堆都能掀起气流哦。"
                         : "鼠标推雪关掉咯，现在光标安安静静穿过雪幕，不惊动一片雪花。";
        break;

    case CharacterTriggerEvent::accumulationToggled:
        r.expression = settings.snow.accumulationEnabled
                           ? CharacterExpression::happy
                           : CharacterExpression::smug;
        r.textUtf8 = settings.snow.accumulationEnabled
                         ? "丝绒雪丘堆积就位！窗口顶边和任务栏马上就能攒出软乎乎的雪檐了。"
                         : "关掉积雪改看纯漫雪？也行，反正省得本女仆替你拿扫帚清雪了。";
        break;

    case CharacterTriggerEvent::bottomMeltToggled:
        r.expression = settings.snow.bottomMeltEnabled
                           ? CharacterExpression::calm
                           : CharacterExpression::focused;
        r.textUtf8 = settings.snow.bottomMeltEnabled
                         ? "底部自然消融已开启，雪堤涨到舒服的高度就会慢慢化掉。"
                         : "关掉底部消融咯——雪堤要是堆满整条任务栏，可记得自己点下面的清雪按钮啊。";
        break;

    case CharacterTriggerEvent::fullscreenAvoidanceToggled:
        r.expression = settings.pauseOnFullscreen
                           ? CharacterExpression::focused
                           : CharacterExpression::smug;
        r.textUtf8 = settings.pauseOnFullscreen
                         ? "全屏避让执勤中：主屏打游戏自动停雪，副屏照常陪你。"
                         : "全屏避让关咯，连全屏看剧都要本女仆陪着下雪是吧？";
        break;

    case CharacterTriggerEvent::autoStartToggled:
        r.expression = autoStartEnabled
                           ? CharacterExpression::happy
                           : CharacterExpression::calm;
        r.textUtf8 = autoStartEnabled
                         ? "点保存后创建零注册表静默自启，开机我就在托盘候着。"
                         : "点保存后移除开机自启快捷方式，干干净净不留痕迹。";
        break;

    case CharacterTriggerEvent::defaultsRestored:
        r.expression = CharacterExpression::focused;
        r.textUtf8   = "参数给你重置回出厂标准了，记得点右下角保存生效。";
        break;

    case CharacterTriggerEvent::snowCleared:
        r.expression = CharacterExpression::smug;
        r.textUtf8   = "哗啦——桌面积雪一扫而空！本女仆干活够利索吧？";
        break;

    case CharacterTriggerEvent::peekTapped: {
        struct PokeReaction
        {
            CharacterExpression expression;
            const char         *text;
        };
        static constexpr std::array<PokeReaction, 4> kPokes = {{
            {CharacterExpression::smug, "干嘛一直戳我？参数不会调就直说，本女仆又不会笑话你。"},
            {CharacterExpression::surprised, "喂！别碰侧马尾上的六角冰晶发饰，弄歪了你负责啊！"},
            {CharacterExpression::focused, "盯—— 桌面帧率稳得很，本女仆写的代码你还有什么不放心的？"},
            {CharacterExpression::happy, "哼，看在你这么喜欢找我搭话的份上，今晚的雪给你下得漂亮点。"},
        }};
        const PokeReaction &poke = kPokes[pokeCount_++ % kPokes.size()];
        r.expression = poke.expression;
        r.durationMs = 3600ULL;
        r.textUtf8   = poke.text;
        break;
    }

    case CharacterTriggerEvent::updateChecking:
        r.expression = CharacterExpression::focused;
        r.textUtf8   = "正在巡检 Gitee 与 GitHub 发布源，稍等本女仆两秒……";
        r.durationMs = 6500ULL;
        r.bounce     = false;
        break;

    case CharacterTriggerEvent::updateFound:
        r.expression = CharacterExpression::surprised;
        r.textUtf8   = "抓到新版本 " + extraTagUtf8 + " 了！快看看要不要升级。";
        r.durationMs = 5200ULL;
        r.bounce     = true;
        break;

    case CharacterTriggerEvent::updateUpToDate:
        r.expression = CharacterExpression::smug;
        r.textUtf8   = "巡检完毕，当前已经是最新版，不用瞎折腾啦。";
        r.durationMs = 5200ULL;
        r.bounce     = false;
        break;

    case CharacterTriggerEvent::updateNetworkError:
        r.expression = CharacterExpression::focused;
        r.textUtf8   = "Gitee 和 GitHub 都没连上，先检查下你的网络再喊我。";
        r.durationMs = 5200ULL;
        r.bounce     = false;
        break;
    }

    expression_ = r.expression;
    return r;
}

}  // namespace yuki
