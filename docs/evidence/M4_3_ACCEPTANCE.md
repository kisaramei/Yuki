# M4.3 Acceptance Evidence (PASS; checkpoint)

Date: 2026-08-19

Baseline checkpoint: `635d1df6cb6a88737a53b1e52fb3e423ec43ef2d` (`M4.2: distinguish taskbar exposure and empty window regions`)

Checkpoint status: this commit. M4.3 functional acceptance is PASS. The corrected source completed the three-toolchain clean run, direct suites, real HWND fixture, probe contract, Release scene probe, Release GUI soak, matching Release popup-transition session, and project-owner visual confirmation. The project owner explicitly authorized this checkpoint; M4 is sealed and M5 has not started.

## Scope and corrected root cause

M4.3 keeps the M4.2 Region and fullscreen-popup contract, then corrects three defects exposed by the physical auto-hide-taskbar observation:

1. A genuinely expanded Shell taskbar may have no explicit Window Region. `GetWindowRgn` then returns `ERROR`; the taskbar may use a complete implicit rectangle only after its Shell identity, HWND/PID binding, before/after outer geometry, and native resources are all proven trustworthy.
2. Raw taskbar geometry and a snow-bearing surface are different facts. A hidden auto-hide taskbar can leave a 1–2 px wake strip with `hasCarrier=true`; treating that raw strip as an ordinary System Carrier lets landed snow bind to it and then jump to the expanded taskbar top.
3. Screen ground, a popup taskbar, and a window top are independent physical supports. The rejected intermediate design grouped ground and a bottom taskbar into one continuity identity and added a 60-step absence grace. That moved the existing bottom pile upward when the taskbar appeared and did not match the approved visual behavior. The continuity group and grace design are not part of the corrected implementation.

The corrected result remains flat-particle M4 behavior. It does not implement the M5 height field, mass conservation, a continuous ridge, sliding, or visual controls.

## Trusted Shell implicit Region

`TaskbarRegionKind::implicitRectangle` and the pure `ResolveShellTaskbarRegion` seam make the ambiguous `ERROR` case explicit. Production maps it to the complete local outer rectangle only when all relevant evidence remains trustworthy:

- the HWND has a known Shell taskbar class;
- its PID matches the Shell window PID before and after collection;
- the primary taskbar HWND exactly matches `FindWindowW(L"Shell_TrayWnd", nullptr)` before and after;
- the Shell PID and taskbar outer rectangle are stable across collection;
- HRGN allocation, any required Region query, and resource release succeed.

The implementation does not consult `GetLastError` to guess whether `GetWindowRgn()==ERROR` means unset or failed. A trusted implicit record is logged as `source=shell_implicit_rect kind=implicit_rect`; a native simple record remains `source=window_region kind=simple`. NULL, COMPLEX, an unstable or untrusted HWND, an invalid or inset implicit rectangle, and native resource failures remain rejected.

Both trusted kinds still pass the unique-display, full-span, dock-edge, work-area, exposure-thickness, AppBar owner, fullscreen-foreground, Z-order, atomic epoch, fingerprint, readiness, and DisplayId gates.

## Taskbar snow-surface publication

`TaskbarGeometryRecord` now separates raw clipped geometry from the snow-surface decision through `TaskbarSnowSurfaceState`:

- `unavailable`: no System Carrier is published. This includes 1–2 px wake strips, partial animation geometry, invalid geometry, absent Carrier geometry, and any unknown or mismatched AppBar ownership.
- `fixedVisible`: a fixed taskbar is published only when it has valid, fully exposed geometry.
- `autoHideFullyExposed`: an auto-hide taskbar is published only when `ABM_GETAUTOHIDEBAREX` identifies the exact current taskbar HWND and its valid geometry is fully exposed.

Top/bottom exposure uses physical-pixel height; left/right uses width. Up to 2 physical pixels of DPI/rounding loss are accepted, but a wake strip or meaningful intermediate animation is not. The state participates in the before/after atomic taskbar epoch, fingerprint, readiness, logging, and per-DisplayId isolation.

In `fullscreen-ground`, the System Carrier has the additional six-fact gate: exact auto-hide owner, visible Shell HWND, valid Carrier geometry, fully exposed thickness, a fullscreen foreground covering the same display, and taskbar Z order above that foreground. `normal` accepts a fully verified fixed taskbar or fully exposed registered auto-hide taskbar; `ground-fallback` publishes no System Carrier.

## Independent support lifecycle

Every landed flat particle remains bound to its exact `CarrierId`; screen ground, taskbar, and window top never share a transfer group.

- The screen-ground Carrier remains present, rendered, tangent to the display bottom, and subject to ordinary monotonic melt on every popup tick. A taskbar popup does not move, hide, pause, freeze, or reset the existing bottom pile. The native taskbar may visually cover it while it is above the overlay, but the simulation keeps the ground support unchanged.
- A fully verified popup publishes a distinct System Carrier. New snow may land independently on the taskbar top while the original ground particles remain on ground, so both populations can coexist.
- When the taskbar hides, only particles bound to its now-absent Carrier are released at their current coordinates and resume natural airborne motion. Their accumulated life, radius, opacity, and visual identity are preserved; a later collision does not regrow or reset them.
- A window Carrier records its stable `ownerWindowId`. A landed particle becomes dormant and invisible when its owner remains live and either that display intentionally suppresses ordinary Window carriers for fullscreen/ground fallback or the scene has no remaining top Carrier for that owner (complete normal-mode top-edge occlusion). It restores on the same compatible Carrier when the mode or visible span returns. This is not a generic missing-carrier grace: if the same owner still has a Carrier but the particle's old half-open x is no longer owned, it releases. If the same stable Carrier moves but still owns that x, the particle follows its new top; a DisplayId change, incompatible geometry, a missing/retired owner, or destruction also releases it. Explicit suppression is a per-display fact, so a spanning window cannot leak the state between displays.

## Corrected-source build and automated evidence

All three presets completed configure, clean-first build with warnings-as-errors and zero compiler warnings, and CTest 8/8:

- `windows-msvc-debug`;
- `windows-msvc-release`;
- `windows-clangcl-debug`.

Direct results in every toolchain were 229 core simulation, 15 SceneTracker lifecycle, 727 Windows display/taskbar registry, 143 display retry, 127 WindowSceneProvider, and 40 LegacySceneAdapter checks.

The real cross-process HWND fixture also passed in every toolchain:

- MSVC Debug: 51 checks; p95/p99/max 3259/3429/3429 us;
- MSVC Release: 53 checks; p95/p99/max 1455/1851/1851 us, hard gate enabled;
- ClangCL Debug: 51 checks; p95/p99/max 3138/3252/3252 us.

PowerShell `M3LiveProbe.ps1 -ContractTest` passed 26 checks.

The assertions cover raw wake geometry versus published snow surfaces, fixed/auto-hide/unknown AppBar classification, full exposure on all four dock edges, 1/2 px wake strips and partial animation rejection, atomic state/fingerprint propagation, normal/fullscreen-ground/ground-fallback publication, DisplayId isolation, permanent ground plus independent popup support, popup-only release and natural relanding without life/radius regrowth, window fullscreen dormancy/restore, stable-carrier move following, old-x incompatibility/display-change/retirement release, and cross-display suppression isolation.

The corrected Release `scene_probe.exe --once` exited 0 with healthy scene status: 2 displays, 3 native and 4 projected windows, two exact application Carriers on the primary display, active WinEvent capture, and workspace capability available. This one-shot probe is native classification evidence, not a taskbar popup transition or particle-visual assertion.

## Corrected-source Release GUI soak

The tracked Release GUI process, PID 4264 / session 18314294493034, ran from 19:24:38.359 through 19:25:38.448. Its authoritative 60.000-second result was:

```text
configuration=Release status=PASS result=0 M1_SOAK_RESULT=PASS
frames=1275 max_gap_ms=141 invalid=0 cycles=6 resets=1
topology_retry_pending=0 topology_retry_active=0 system_stable=1
window_scene_captures=70 window_scene_failures=0 window_scene_wakes=22
window_scene_health=healthy window_scene_coherent=1
windows=3 fragments=4 spans=4 queued=0
taskbar_observed=2 taskbar_mismatch=0 taskbar_state=ready
taskbar_carriers=0 taskbar_stale=0 taskbar_error=0 taskbar_coherent=1
resources_balanced=1 scene_epoch_valid=1
hook_starts=1 hook_stops=1 hook_balanced=1
GDI=11->11 USER=15->15 handles=2002->1999
```

Both taskbars were hidden auto-hide surfaces represented by 2 px wake strips and classified `snow_surface=unavailable`, so zero taskbar Carriers was the expected conservative state. The exact session interval contained zero WARNING, ERROR, or uppercase FAIL records. Window scene, taskbar, topology, scene epoch, resources, and hooks all finished healthy/coherent/stable and balanced.

This was a static soak with hidden taskbars. It did not exercise or visually prove the corrected hidden -> expanded -> hidden popup lifecycle, separate ground/taskbar piles, or window-snow restoration.

## Historical native observations (diagnostic only)

No test changed the user's taskbar auto-hide setting.

The earlier physical runs observed primary `2 px -> 60 px -> 2 px` and secondary `2 px -> 72 px -> 2 px`. After the trusted implicit-Region patch, the expanded rectangles were accepted with coherent taskbar state. Debug PID 17220 / session 73959887505620 ran for 60.000 seconds with `invalid=0`, zero scene-capture failures, balanced hooks/resources, and no uppercase ERROR/WARNING. It logged 32 `shell_implicit_rect` records and exercised a primary-display fullscreen-popup composition path.

That helper created a fullscreen window, and the session logged both normal and fullscreen-ground displays (`normal=1 fullscreen_ground=1`). Ordinary Window carriers being absent on the fullscreen display was therefore the intended M4 mode policy, not a regression in HWND classification; the old simulation defect was releasing already-landed snow for a still-live window instead of restoring it after the mode returned. The session predates the corrected independent-support simulation. It proves that native Shell geometry and the fullscreen popup path executed; it does **not** prove that ground snow stayed at ground, popup snow fell naturally after hide, or window-top snow restored after fullscreen suppression. It also does not prove a secondary-display fullscreen popup. The previously observed disappearance and upward jump are defect-reproduction evidence, not acceptance.

The M4.2 cross-process HWND fixture, Release soak, scene-probe results, and Explorer-restart run remain historical evidence for checkpoint `635d1df...`; none is copied forward as if it exercised the corrected M4.3 source.

## Final Release transition and visual acceptance

The matching corrected Release visual session was PID 19332 / session 83030861989803. It ended with `result=0`, `failure_seen=0`, `resources_balanced=1`, `system_stable=1`, `scene_epoch_valid=1`, taskbar ready/coherent with mismatch 0, window scene healthy/coherent with 8001 captures and 0 failures, and hook start/stop 1/1 balanced.

The current rotated log retains 1771 lines tagged to that exact session. Within them:

- 23 records use `source=shell_implicit_rect`;
- 23 records classify `snow_surface=autohide_exposed`;
- 1361 records classify `snow_surface=unavailable`;
- one record proves the primary-display `fullscreen_popup=1` path;
- tagged WARNING and ERROR records are both 0.

The retained tail shows repeated published taskbar-Carrier transitions `1 -> 0 -> 1 -> 0 -> 1` around window-scene captures 15629, 15634, 15636, 15642, 15664, 15670, and 15672. This is state/log evidence that the hidden/expanded publication chain cycled and converged; it is not pixel or video capture of individual particles.

During that same Release session, the project owner performed the visual check and concluded: “好的，我看视觉效果好像没什么问题了”. The accepted observation covers the corrected product behavior: the bottom pile remained independent instead of jumping to taskbar top, the expanded taskbar formed its own pile and released it naturally on hide, and no obvious window-top regression remained. The statement is a human in-session observation correlated with the tagged state/log evidence, not a claim of automated pixel comparison.

Only the primary explicit fullscreen popup is proven in this session. The secondary fullscreen popup was not executed and is retained as nonblocking manual coverage, not silently promoted to acceptance evidence.

Current Release artifact used for the passing Release console tests, probe, and GUI soak:

```text
Path: E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe
Size: 392704 bytes
LastWriteTime: 2026-08-19 19:15:17.062 +08:00
SHA-256: 1590C75088762EF2D92D405EF37B655C31F66077DC6187DA38556951F218C703
```

The secondary fullscreen popup, virtual-desktop switching, Explorer restart on corrected source, 3/4-display testing, and 4K stress testing have not been completed. They remain nonblocking manual coverage and must not be inferred from synthetic or primary-display evidence.

## Acceptance decision

- M4.2 remains the previous sealed historical checkpoint.
- M4.3 functional acceptance is **PASS**: corrected semantics, three-toolchain clean validation, direct tests, HWND fixture, probe, Release GUI soak, matching transition logs, and the owner visual observation all passed.
- This commit is the owner-authorized M4.3 checkpoint. The unexecuted manual scenarios above remain nonblocking coverage limits.
- M4 is sealed; the checkpoint has not been pushed or tagged.
- M5 has not started.
