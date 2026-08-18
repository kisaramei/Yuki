#pragma once
#include <windows.h>
#include <vector>
#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")

// --- 修改 1：升级结构体，加入标记 ---
struct Obstacle
{
    RECT rect;
    bool canAccumulate;  // true=正常积雪, false=我是墙但不积雪(如最大化窗口)
};

struct TaskbarObstacleGeometry
{
    RECT outerRect;
    RECT carrierRect;
    bool hasCarrier;
};

struct SearchContext
{
    std::vector<Obstacle> *pResult;
    std::vector<RECT>      blockers;
    const std::vector<HWND> *ignoredWindows;
};

class WindowUtils
{
  public:
    static std::vector<Obstacle> GetObstacles(
        const std::vector<HWND>                    &overlayWindows,
        const std::vector<TaskbarObstacleGeometry> &taskbars)
    {
        std::vector<Obstacle> obstacles;
        std::vector<RECT>     blockers;

        // Shell outer rectangles remain blockers, while only their validated
        // visible window-region rectangles are snow carriers.
        for (const TaskbarObstacleGeometry &taskbar : taskbars)
        {
            blockers.push_back(taskbar.outerRect);
            if (taskbar.hasCarrier)
                obstacles.push_back({taskbar.carrierRect, true});
        }

        // 2. 遍历窗口
        SearchContext ctx;
        ctx.pResult       = &obstacles;
        ctx.blockers      = blockers;
        ctx.ignoredWindows = &overlayWindows;

        EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&ctx));

        return obstacles;
    }

  private:
    static bool IsFullyCovered(const RECT &target, const RECT &blocker)
    {
        // 容差修正
        constexpr long TOLERANCE = 20;
        return target.left >= (blocker.left - TOLERANCE) &&
               target.right <= (blocker.right + TOLERANCE) &&
               target.top >= (blocker.top - TOLERANCE) &&
               target.bottom <= (blocker.bottom + TOLERANCE);
    }

    static BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lParam)
    {
        auto *pCtx = reinterpret_cast<SearchContext *>(lParam);

        if (pCtx->ignoredWindows)
        {
            for (HWND ignored : *pCtx->ignoredWindows)
            {
                if (hwnd == ignored)
                    return TRUE;
            }
        }
        if (!IsWindowVisible(hwnd))
            return TRUE;
        if (IsIconic(hwnd))
            return TRUE;

        WCHAR className[256] = {};
        if (GetClassNameW(hwnd, className, ARRAYSIZE(className)) == 0)
            return TRUE;
        if (wcscmp(className, L"SnowWindowClass") == 0)
            return TRUE;
        if (wcscmp(className, L"Progman") == 0)
            return TRUE;
        if (wcscmp(className, L"WorkerW") == 0)
            return TRUE;
        if (wcscmp(className, L"Shell_TrayWnd") == 0 ||
            wcscmp(className, L"Shell_SecondaryTrayWnd") == 0)
        {
            // Taskbars were captured atomically with their Win32 regions.
            // Never re-introduce their raw outer rectangles as carriers.
            return TRUE;
        }

        RECT    rcFrame = {};
        HRESULT hr = DwmGetWindowAttribute(
            hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rcFrame, sizeof(rcFrame));
        if (FAILED(hr) && !GetWindowRect(hwnd, &rcFrame))
            return TRUE;
        if (rcFrame.right <= rcFrame.left || rcFrame.bottom <= rcFrame.top)
            return TRUE;

        // [Step 1] 遮挡检查
        for (const auto &blocker : pCtx->blockers)
        {
            if (IsFullyCovered(rcFrame, blocker))
                return TRUE;  // 被完全挡住，剔除
        }

        // [Step 2] 注册为遮挡物 (我是墙！)
        pCtx->blockers.push_back(rcFrame);

        // [Step 3] 积雪属性判定
        bool isSlippery = (rcFrame.top < 10);  // 贴顶窗口(最大化)是光滑的

        if (isSlippery)
        {
            // 虽然是墙，但不能积雪
            pCtx->pResult->push_back({rcFrame, false});
        }
        else
        {
            // 正常窗口，可以积雪
            pCtx->pResult->push_back({rcFrame, true});
        }

        return TRUE;
    }
};
