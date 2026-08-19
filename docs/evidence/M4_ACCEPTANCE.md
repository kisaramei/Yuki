# M4.2 Acceptance Evidence

Date: 2026-08-19

Baseline checkpoint: `6d31a5ab4061343a80491515f6c20eabf3da6bc7` (`M4.1: fix native window carriers and fullscreen taskbar popup handling`)

Intended checkpoint message: `M4.2: distinguish taskbar exposure and empty window regions`

## Scope

M4.2 closes two native-scene correctness gaps:

1. A 1–2 physical-pixel auto-hide taskbar wake strip or a partially expanded animation can no longer satisfy the fullscreen popup exception.
2. `NULLREGION` is represented as an empty native region and cannot occlude snow, carry snow, participate in window mode, generate a visible top span, or trigger fullscreen-ground.

The same patch makes `SIMPLEREGION` use its tight local Region box rather than the larger DWM frame. It preserves the M4.1 policy for `GetWindowRgn()==ERROR`: because Win32 does not distinguish an unset Region from an API error, that fact alone is treated as an implicit rectangle without consulting `GetLastError`. Genuine metadata failures remain conservative unknown occluders.

This checkpoint does not implement M5, change visual parameters, change taskbar settings, rerun M3 A–F, or claim unexecuted manual auto-hide/virtual-desktop/Explorer/multi-monitor scenarios.

## Final build and CTest

The Visual Studio bundled CMake and CTest executables were used:

```powershell
$CMake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$CTest = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe'

& $CMake --preset windows-msvc-debug
& $CMake --build --preset windows-msvc-debug --clean-first
& $CTest --preset windows-msvc-debug --output-on-failure

& $CMake --preset windows-msvc-release
& $CMake --build --preset windows-msvc-release --clean-first
& $CTest --preset windows-msvc-release --output-on-failure

& $CMake --preset windows-clangcl-debug
& $CMake --build --preset windows-clangcl-debug --clean-first
& $CTest --preset windows-clangcl-debug --output-on-failure
```

Actual result for all three presets:

- configure succeeded;
- clean-first build succeeded with warnings-as-errors and zero compiler warnings;
- CTest passed 8/8: core, SceneTracker lifecycle, platform-neutral headers, display registry, display retry, Windows scene provider, real HWND fixture, and scene adapter.

All three toolchains were also run directly. Exact common results:

```text
PASS: 210 core checks
PASS: 15 scene tracker window checks
PASS: 704 Windows display checks
PASS: 143 display retry checks
PASS: 127 WindowSceneProvider checks
PASS: 33 Windows scene adapter checks
```

The real HWND fixture reported 51 checks in MSVC Debug and ClangCL Debug. Release adds the two hard performance assertions and reported 53 checks.

## Native Region regression fixture

`yuki_windows_scene_fixture_tests` starts an owned child process and creates 100 real cross-process top-level HWNDs:

- 97 never call `SetWindowRgn` and produce the ambiguous `ERROR`/implicit-rectangle case;
- one installs an inset `SIMPLEREGION`;
- one installs a `COMPLEXREGION`;
- one installs an empty `NULLREGION`.

The fixture first verifies the native return states, then proves:

- implicit rectangles remain exact application carriers and window-mode participants;
- SIMPLE uses the tight translated Region box, produces its real visible top Carrier, and cannot use a larger outer frame to trigger fullscreen;
- COMPLEX remains a conservative occluder but is not a Carrier or fullscreen participant;
- NULL is absent from the published scene, does not occlude a controlled rear window top, and a near-screen-sized NULL outer frame does not trigger fullscreen-ground;
- DWM bounds, Z reorder, move, hide/show identity continuity, explicit ignore, destroy/recreate identity separation, and owned-child cleanup remain intact.

Release performance results with the hard gate enabled:

- final clean CTest sample: p95 1756 us, p99/max 2124 us;
- subsequent direct-run sample:

```text
windows=100 samples=30
capture_build_p95_us=1643
capture_build_p99_us=2001
max_us=2001
release_gate=enabled
PASS: 53 real HWND fixture checks
```

The required p95 <= 4000 us and p99 <= 8000 us gates passed; M4.5 is not triggered.

## Taskbar exposure regression seams

The native geometry seam computes nominal thickness from the SIMPLE `localRegionRect` axis and in-monitor visible thickness from `effectiveCarrierRect`. It requires an exact owning `DisplayId`, full orthogonal span, the matching dock edge, and a valid Carrier. The public tolerance is hard-limited to 0–2 physical pixels.

Automated coverage includes top/bottom/left/right, negative desktop coordinates, 1 px and 2 px wake strips, partial expansion, exact expansion, 1 px and 2 px rounding differences, a 3 px shortfall, invalid DisplayId, and an attempted tolerance greater than 2. The atomic observation validator independently recomputes the geometry and rejects a manually asserted popup bit for wake-strip or transitional records.

The adapter tests derive the popup bit from real `TaskbarGeometryRecord` inputs and verify hidden -> expanded -> hidden produces 0 -> 1 -> 0 fullscreen System Carriers, normal mode still accepts verified taskbars, fullscreen-ground suppresses window Carriers, ground-fallback suppresses all System Carriers, and primary/secondary `DisplayId` state does not cross-contaminate.

The taskbar event gate test proves that a pending 180 ms settle window blocks an otherwise-due 500 ms periodic scan, fires once at the anchored deadline, and only later resumes periodic capture. With the 33 ms controller tick this stays within the existing approximately 213 ms automated budget. These are pure/synthetic tests, not evidence of a manual taskbar setting or popup transition.

## Compatibility contract and static scene probe

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File tests/windows/M3LiveProbe.ps1 -ContractTest

.\out\build\windows-msvc-release\Release\scene_probe.exe --once
```

Results:

- `PASS: 18 M3 live-probe contract checks`.
- Release `scene_probe`: exit 0, revision 1, health healthy, enumeration 1, hook active, workspace capability available, 2 displays, 2 native/projected active windows, 0 workspace-hidden IDs.
- Primary display: 2 exact application windows, 2 carrier windows, 0 unknown non-carriers. Secondary display: 0 projected windows. Both display scenes were healthy/normal.
- The standalone probe reported `taskbar_health=pending`; it does not execute or prove the integrated auto-hide popup exception. The popup evidence is the pure/native geometry seam plus adapter and observation tests above.

This is a current static dual-screen observation, not a manual window, virtual-desktop, or auto-hide matrix. `unknown_noncarriers` also does not report the NULL window because NULL is deliberately excluded before scene publication; NULL evidence comes from the real HWND fixture.

## Release 60-second soak

Command:

```powershell
.\out\build\windows-msvc-release\Release\yuki_windows.exe `
  --m1-soak-seconds 60 --seed 20260818
```

Actual process: PID 20160, session 86587071998016, exit 0.

```text
elapsed_ms=60031 status=PASS
frames=1270 max_gap_ms=141
invalid=0 expected=5000 actual=5000
cycles=6/6 resets=1/1 coverage=1
topology_retry_pending=0 topology_retry_active=0
scene_epoch_valid=1 system_stable=1 resources_balanced=1
taskbar_state=ready taskbar_carriers=2 stale=0 taskbar_coherent=1
window_scene_health=healthy window_scene_coherent=1
window_scene_captures=61 window_scene_failures=0 window_scene_wakes=4
windows=2 fragments=2 spans=1 identity_bindings=264 queued_hints=0
hook_starts=1 hook_stops=1 hook_active=0 hook_balanced=1
```

Resource accounting:

- active GDI 11 -> 11;
- active USER 15 -> 15;
- active process handles 2002 -> 1999;
- D2D factory 2/2, target 4/4, bitmap 4/4;
- Overlay create/destroy 2/2;
- the 323-line session contained zero case-sensitive uppercase `ERROR`, `WARNING`, or `FAIL` records.

The raw LocalAppData log was inspected read-only. This tracked evidence records the acceptance facts so ignored runtime output is not the sole record.

## Release artifact

```text
Path: E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe
Size: 390144 bytes
LastWriteTime: 2026-08-19 13:03:34.756 +08:00
SHA-256: 383557F1B1BEA96BDDEA09876C135F3B6FB09100E2F543B208326D06D1C12CED
```

## Evidence limits

- M3 A–F was not rerun and no old manual clone JSON is used as M4 evidence.
- Auto-hide taskbar settings/transitions, virtual workspace transitions, Explorer restart, 3/4-display, and 4K stress were not manually executed.
- The 60-second run is not a long-duration M8 soak.
- No push or tag is part of this checkpoint.

## Pre-checkpoint working tree

Immediately before the M4.2 checkpoint, the intended status is the following controlled set:

```text
 M docs/M4_HANDOFF.md
 M docs/PROJECT_PLAN.md
 M docs/adr/0003-window-scene-snapshot.md
 M docs/evidence/M4_ACCEPTANCE.md
 M platform/windows/DisplayRegistry.cpp
 M platform/windows/DisplayRegistry.h
 M platform/windows/WindowSceneProvider.cpp
 M platform/windows/WindowSceneProvider.h
 M snow/src/Main.cpp
 M tests/windows/DisplayRegistryTests.cpp
 M tests/windows/LegacySceneAdapterTests.cpp
 M tests/windows/WindowSceneFixtureTests.cpp
 M tests/windows/WindowSceneProviderTests.cpp
 M tools/windows/SceneProbe.cpp
```

All paths are M4.2 implementation, tests, diagnostics, or evidence. `git diff --check` and the staged diff check must pass before commit. The resulting checkpoint hash is reported after creation rather than self-referenced here.
