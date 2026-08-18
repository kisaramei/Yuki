# M4 Acceptance Evidence

Date: 2026-08-19

Baseline checkpoint: `8ffae21c8ffb99a847e469593e2b328e739d4efa` (`M3.2.1: seal display refresh follow-up deadlines`)

Intended checkpoint message: `M4: implement visible window scene and stable identities`

## Scope

This evidence covers the M4 platform-neutral window-scene contract, Windows provider, stable identities, visible top-edge construction, per-display modes, event/coalescing policy, LegacySceneAdapter integration, SceneTracker lifecycle, controlled HWND fixture, `scene_probe`, and resource validation.

It does not implement M5 pile height/mass/slide behavior, visual tuning, control-panel work, text changes, or macOS. It does not claim a new manual M3 A–F run.

## Final build and CTest

The Visual Studio bundled CMake and CTest executables were used:

```powershell
$CMake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$CTest = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe'

& $CMake --preset windows-msvc-debug
& $CMake --build --preset windows-msvc-debug --clean-first
& $CTest --preset windows-msvc-debug

& $CMake --preset windows-msvc-release
& $CMake --build --preset windows-msvc-release --clean-first
& $CTest --preset windows-msvc-release

& $CMake --preset windows-clangcl-debug
& $CMake --build --preset windows-clangcl-debug --clean-first
& $CTest --preset windows-clangcl-debug
```

Actual result for all three presets:

- configure succeeded;
- clean-first build succeeded with warnings-as-errors and zero warnings;
- CTest passed 8/8: core, SceneTracker lifecycle, platform-neutral public headers, display registry, display refresh retry, Windows scene provider, real HWND fixture, and scene adapter.

Direct MSVC Release results:

```text
PASS: 210 core checks
PASS: 15 scene tracker window checks
PASS: 667 Windows display checks
PASS: 143 display retry checks
PASS: 122 WindowSceneProvider checks
PASS: 34 real HWND fixture checks
PASS: 29 Windows scene adapter checks
```

Debug fixture has 32 checks; the Release build adds two explicit p95/p99 budget assertions.

## Real HWND fixture and performance

`yuki_windows_scene_fixture_tests` starts an owned child process and creates 100 real top-level `WS_OVERLAPPEDWINDOW` windows. It validates DWM bounds, front-to-back Z reorder, move, hide/show identity continuity, explicit ignore, destroy/recreate identity separation, cleanup, and the combined native capture + core scene build.

Release result:

```text
windows=100 samples=30
capture_build_p95_us=631
capture_build_p99_us=635
max_us=635
release_gate=enabled
```

The required p95 <= 4000 us and p99 <= 8000 us assertions passed, so M4.5 is not triggered.

## Compatibility contract and live scene probe

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File tests/windows/M3LiveProbe.ps1 -ContractTest

.\out\build\windows-msvc-release\Release\scene_probe.exe --once
```

Results:

- `PASS: 18 M3 live-probe contract checks`.
- Release `scene_probe`: exit 0, 2 displays, `enumeration=1`, `hook_active=1`, workspace capability `available`, 1 native/projected active window, 0 workspace-hidden IDs.
- The current foreground window was reported as `role=unknown`, `accuracy=approximate`, reason `unknown`, `occludes=1`, `carries=0`. The snapshot was degraded but not failed; this is the intended conservative response to unavailable class/style/region metadata.
- The probe was run outside the filesystem/process sandbox because real desktop EnumWindows/DWM/WinEvent observation is not meaningful inside it.

This is a current dual-screen observation, not a manual window/virtual-desktop/auto-hide matrix.

## Release 60-second soak

Command:

```powershell
.\out\build\windows-msvc-release\Release\yuki_windows.exe `
  --m1-soak-seconds 60 --seed 20260818
```

Actual process: PID 6192, session 26594928477113, exit 0.

Key result:

```text
elapsed_ms=60015 status=PASS
frames=1272 max_gap_ms=141
invalid=0 expected=5000 actual=5000
cycles=6/6 resets=1/1 coverage=1
topology_retry_pending=0 topology_retry_active=0
scene_epoch_valid=1 system_stable=1 resources_balanced=1
taskbar_state=ready taskbar_carriers=2 stale=0 taskbar_coherent=1
window_scene_health=degraded window_scene_coherent=1
window_scene_captures=62 window_scene_failures=0 window_scene_wakes=4
hook_starts=1 hook_stops=1 hook_active=0 hook_balanced=1
```

Resource accounting:

- active GDI 11 -> 11;
- active USER 15 -> 15;
- active process handles 2002 -> 1999;
- D2D factory 2/2, target 4/4, bitmap 4/4;
- Overlay create/destroy 2/2;
- final identity bindings 250, queued hints 0 (bounded capacities are 4096 and 256);
- session `ERROR:`, `WARNING:`, `status=FAIL`, and failed soak lines: 0.

The raw LocalAppData log was inspected, but this tracked file records the acceptance facts so ignored runtime logs are not the sole evidence.

## Release artifact

```text
Path: E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe
Size: 387072 bytes
LastWriteTime: 2026-08-19 01:52:16.229 +08:00
SHA-256: 96D27E4B342AB1B3AC9254FFFFD80F925826A75D948D870434F0E1A0D0D12B09
```

## Evidence limits

- M3 A–F was not rerun and no old manual clone JSON is used as M4 evidence.
- Virtual workspace state transitions, auto-hide taskbar toggling, Explorer restart, 3/4-display and 4K stress were not manually executed. Public API capability, safe fallback, event timing, Region geometry and workspace-hidden behavior are covered by synthetic/pure seams and the current static probe.
- The 60-second run is not a long-duration M8 soak.
- No push or tag is part of this acceptance.

## Pre-checkpoint working tree

Before the M4 checkpoint, `git status --short --untracked-files=all` contained exactly:

```text
 M CMakeLists.txt
 M CMakePresets.json
 M core/include/yuki/scene/SceneTracker.h
 M core/include/yuki/scene/SceneTypes.h
 M core/src/scene/SceneTracker.cpp
 M docs/M3_HANDOFF.md
 M docs/PROJECT_PLAN.md
 M platform/windows/LegacySceneAdapter.cpp
 M platform/windows/LegacySceneAdapter.h
 M snow/src/Main.cpp
 M tests/core/CoreTests.cpp
?? core/include/yuki/scene/WindowScene.h
?? docs/M4_HANDOFF.md
?? docs/adr/0003-window-scene-snapshot.md
?? docs/evidence/M4_ACCEPTANCE.md
?? platform/windows/WindowSceneProvider.cpp
?? platform/windows/WindowSceneProvider.h
?? tests/core/SceneTrackerWindowTests.cpp
?? tests/windows/LegacySceneAdapterTests.cpp
?? tests/windows/WindowSceneFixtureTests.cpp
?? tests/windows/WindowSceneProviderTests.cpp
?? tools/windows/SceneProbe.cpp
```

All are M4 implementation, tests, tools, build wiring, or documentation. `git diff --check` and the staged diff check passed before commit. The exact commit hash is reported after creation rather than self-referenced here.
