# M4.1 Acceptance Evidence

Date: 2026-08-19

Baseline checkpoint: `88ab1cd0b2818c5e8cddb53b8b0641c638e32c1f` (`M4: implement visible window scene and stable identities`)

Intended checkpoint message: `M4.1: fix native window carriers and fullscreen taskbar popup handling`

## Scope

This evidence covers the M4.1 fixes for ordinary native windows without an explicit Region and the explicitly proven auto-hide taskbar popup exception in fullscreen-ground. It also revalidates the complete M4 build, controlled HWND fixture, `scene_probe`, event/coalescing policy and resources.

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

Direct MSVC Release results after the M4.1 changes:

```text
PASS: 210 core checks
PASS: 15 scene tracker window checks
PASS: 675 Windows display checks
PASS: 143 display retry checks
PASS: 122 WindowSceneProvider checks
PASS: 36 real HWND fixture checks
PASS: 32 Windows scene adapter checks
```

Debug fixture has 34 checks; the Release build adds two explicit p95/p99 budget assertions.

## Real HWND fixture and performance

`yuki_windows_scene_fixture_tests` starts an owned child process and creates 100 real top-level `WS_OVERLAPPEDWINDOW` windows. Ninety-nine never call `SetWindowRgn`; they prove that the native `GetWindowRgn()==ERROR` result for an implicit rectangle remains `application`, `canCarrySnow=true`, participates in window mode and produces a visible top Carrier. One window installs a real COMPLEXREGION and remains a non-carrier. The fixture also validates DWM bounds, front-to-back Z reorder, move, hide/show identity continuity, explicit ignore, destroy/recreate identity separation, cleanup, and the combined native capture + core scene build.

Release result:

```text
windows=100 samples=30
capture_build_p95_us=1425
capture_build_p99_us=1683
max_us=1683
release_gate=enabled
```

The required p95 <= 4000 us and p99 <= 8000 us assertions passed, so M4.5 is not triggered.

Taskbar automation separately verifies that every native popup fact is required, popup evidence participates in the before/after epoch, evidence without a visible Carrier is rejected, normal mode keeps verified system surfaces, fullscreen-ground rejects ordinary taskbars but accepts the explicitly proven popup on only its `DisplayId`, popup-to-hidden removes it, and ground-fallback suppresses every system surface. The existing 180 ms gate test proves storms merge without extending the deadline and remains below 250 ms with one 33 ms controller tick. These are pure/synthetic tests, not a claim that taskbar auto-hide was manually toggled.

## Compatibility contract and live scene probe

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File tests/windows/M3LiveProbe.ps1 -ContractTest

.\out\build\windows-msvc-release\Release\scene_probe.exe --once
```

Results:

- `PASS: 18 M3 live-probe contract checks`.
- Release `scene_probe`: exit 0, 2 displays, `enumeration=1`, `hook_active=1`, workspace capability `available`, 1 native/projected active window, 0 workspace-hidden IDs.
- The current ordinary no-custom-Region window was reported as `role=application`, `accuracy=exact`, reason `none`, `occludes=1`, `carries=1`; the per-display summary reports `applications=1 carrier_windows=1` and snapshot health is healthy.
- The probe was run outside the filesystem/process sandbox because real desktop EnumWindows/DWM/WinEvent observation is not meaningful inside it.

This is a current dual-screen observation, not a manual window/virtual-desktop/auto-hide matrix.

## Release 60-second soak

Command:

```powershell
.\out\build\windows-msvc-release\Release\yuki_windows.exe `
  --m1-soak-seconds 60 --seed 20260818
```

Actual process: PID 18808, session 80780263991480, exit 0.

Key result:

```text
elapsed_ms=60016 status=PASS
frames=1270 max_gap_ms=141
invalid=0 expected=5000 actual=5000
cycles=6/6 resets=1/1 coverage=1
topology_retry_pending=0 topology_retry_active=0
scene_epoch_valid=1 system_stable=1 resources_balanced=1
taskbar_state=ready taskbar_carriers=2 stale=0 taskbar_coherent=1
window_scene_health=healthy window_scene_coherent=1
window_scene_captures=60 window_scene_failures=0 window_scene_wakes=3
hook_starts=1 hook_stops=1 hook_active=0 hook_balanced=1
```

Resource accounting:

- active GDI 11 -> 11;
- active USER 15 -> 15;
- active process handles 2002 -> 1999;
- D2D factory 2/2, target 4/4, bitmap 4/4;
- Overlay create/destroy 2/2;
- final identity bindings 260, queued hints 0 (bounded capacities are 4096 and 256);
- session `ERROR:`, `WARNING:`, `status=FAIL`, and failed soak lines: 0.

The raw LocalAppData log was inspected, but this tracked file records the acceptance facts so ignored runtime logs are not the sole evidence.

## Release artifact

```text
Path: E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe
Size: 388608 bytes
LastWriteTime: 2026-08-19 09:41:26.886 +08:00
SHA-256: F9F7B658D4607A5C81A20C97C0D7EA5D259B8681909F54CCFD0E937DCD90589C
```

## Evidence limits

- M3 A–F was not rerun and no old manual clone JSON is used as M4 evidence.
- Virtual workspace state transitions, auto-hide taskbar toggling, Explorer restart, 3/4-display and 4K stress were not manually executed. Public API capability, safe fallback, event timing, Region geometry and workspace-hidden behavior are covered by synthetic/pure seams and the current static probe.
- The 60-second run is not a long-duration M8 soak.
- No push or tag is part of this acceptance.

## Pre-checkpoint working tree

Before the M4.1 checkpoint, `git status --short --untracked-files=all` contained exactly:

```text
 M docs/M4_HANDOFF.md
 M docs/PROJECT_PLAN.md
 M docs/adr/0003-window-scene-snapshot.md
 M docs/evidence/M4_ACCEPTANCE.md
 M platform/windows/DisplayRegistry.cpp
 M platform/windows/DisplayRegistry.h
 M platform/windows/LegacySceneAdapter.cpp
 M platform/windows/LegacySceneAdapter.h
 M platform/windows/WindowSceneProvider.cpp
 M snow/src/Main.cpp
 M tests/windows/DisplayRegistryTests.cpp
 M tests/windows/LegacySceneAdapterTests.cpp
 M tests/windows/WindowSceneFixtureTests.cpp
 M tools/windows/SceneProbe.cpp
```

All are M4.1 implementation, tests, diagnostics, or documentation. `git diff --check` and the staged diff check passed before commit. The exact commit hash is reported after creation rather than self-referenced here.
