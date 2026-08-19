# M4.4 Acceptance Evidence (PASS; checkpoint created)

Date: 2026-08-19

Baseline checkpoint: `6171d1e2e6a6b9465627f5dbde2a0b40ba3c84c3` (`M4.3: stabilize taskbar and window snow lifecycle`)

M4.4 checkpoint: `7fad8a0449165338bcf4d1e0d5033596ff4446a9` (`M4.4: track per-display window snow support`)

Checkpoint status: created. M4.3 remains a real historical checkpoint, but a newly identified P1 reopened M4 before M5 began. M4.4 implementation, regression tests and final functional/automated acceptance passed, and the verified tree was recorded in the checkpoint above. No technical blocker remains; M4 is formally sealed and M5 may begin.

## Scope and P1 root cause

M4.3 correctly added reversible window-snow dormancy, but the simulation still inferred why a Window carrier was absent from two broad facts:

- whether that `WindowId` had any Carrier anywhere in the scene; and
- whether the display broadly suppressed ordinary Window carriers.

That inference was not authoritative for one display slice. A spanning window could be fully occluded on display A while remaining visible on display B; the Carrier on B then made A look like a real geometry loss and released A's snow. Conversely, a live but newly ineligible window could have no Carrier anywhere and be mistaken for a reversible occlusion. Capture failure, workspace hiding, off-display movement, malformed geometry, and true eligibility loss also could not be distinguished reliably from Carrier absence alone.

M4.4 removes that inference. The producer now publishes one explicit snow-support disposition for each authoritative `(WindowId, DisplayId)` pair, atomically with the window identity observation. `CarrierSurface` remains current publishable geometry; it no longer doubles as the explanation for missing geometry.

This patch remains within M4. It does not implement an M5 height field, pile mass, ridge rendering, sliding, or new visual settings.

## Exact pair four-state contract

`WindowSnowSupportState` has four states:

- `eligibleVisible`: this exact owner/display pair has a snow-eligible physical top and at least one structurally valid span with positive `visibleHeightLimit`. A Window carrier may be published and airborne snow may collide with it.
- `eligibleOccluded`: this exact pair remains eligible in normal mode, but its physical top is completely unavailable because its span list is empty or every structurally valid span has exactly zero visible height. No Window carrier is published; already-landed snow becomes dormant, invisible, and unmelted until the same pair is visible again.
- `eligibleSuppressed`: this exact pair remains eligible, but scene policy intentionally withholds it, including fullscreen-ground, workspace-hidden carry-forward, or a failed atomic capture using eligible last-known-good support. No Window carrier is published; already-landed snow uses the same identity-preserving dormancy behavior.
- `ineligible`: this exact pair cannot carry snow, including a missing physical owner top/body-only display fragment, non-carrying classification, invalid geometry, or another definitive eligibility loss. No Window carrier is published and any old landed snow releases immediately, even if the whole display is broadly suppressed.

States are keyed by both stable `WindowId` and stable `DisplayId`. Another display's visible Carrier cannot wake, retain, or release this pair. An active owner with no exact pair is not treated as occluded; old snow releases as off-display or otherwise unsupported.

## Adapter and geometry rules

The Windows adapter derives eligibility before applying broad display-mode suppression, so layered/tool/complex/non-carrying or body-only fragments cannot acquire dormancy merely because the display is fullscreen.

For a snow-eligible physical top in normal mode:

- at least one valid span with `visibleHeightLimit > 0` produces `eligibleVisible`;
- an empty span list is complete occlusion;
- a non-empty list whose valid spans all have `visibleHeightLimit == 0` is also complete occlusion. This preserves the half-open adjacent-edge case where a higher window's bottom exactly touches the lower window's top;
- negative or NaN heights, reversed/empty horizontal ranges after clipping, and mixed malformed spans fail closed as `ineligible`. They cannot manufacture an occlusion sleep state.

Duplicate fragments for the same pair normalize conservatively and independently of input order; definitive ineligibility wins. After normalization, every native Window carrier must have one matching `eligibleVisible` pair. Any carrier without that fact is removed before publication.

## Atomic tracking, failure, and last-known-good

`SceneTracker` treats `windowStates` and `windowSnowSupports` as one atomic observation. A support record must have nonzero identities, a valid state, an active owner, and a DisplayId in the current topology. The pair list is bounded and must be unique by `(WindowId, DisplayId)`; malformed, duplicate, over-capacity, unknown-owner, or unknown-display input rejects the complete window observation rather than selecting a dormancy-capable record by vector order.

On a valid observation:

- current exact pairs replace the previous pair set;
- an active owner with no exact pair clears old off-display support;
- a workspace-hidden owner carries forward only its prior exact pairs for displays still in the topology, converting prior eligible states to `eligibleSuppressed` while preserving `ineligible`;
- a removed display's pair is discarded;
- reset clears both identity history and support LKG.

On a failed atomic observation:

- the platform publishes no stale Window carriers;
- SceneTracker retains the previous window identity and exact support LKG;
- prior eligible pairs become `eligibleSuppressed`, so their already-landed snow sleeps through the untrusted batch;
- prior `ineligible` pairs remain `ineligible`, so failure cannot manufacture dormancy for a window that was already known not to carry snow;
- the next valid observation replaces the LKG normally.

## Simulation behavior

Airborne snow may land on a Window carrier only when the exact pair is `eligibleVisible` and the owner remains live.

For already-landed Window snow:

- `eligibleOccluded` and `eligibleSuppressed` retain the particle dormant, invisible, and unmelted;
- `eligibleVisible` requires the exact bound Carrier and the particle's half-open x position still to be owned. A stable carrier move may follow its new top; a contraction or move that loses the x position releases;
- `ineligible`, a missing exact pair, a missing/retired owner, or a DisplayId change releases immediately and resumes natural falling;
- duplicate or invalid direct-core pair facts fail closed rather than choosing a vector-order winner.

System/taskbar and screen-ground support behavior from M4.3 is unchanged.

## Regression coverage implemented

The working tree includes deterministic coverage for:

- one spanning WindowId being occluded on one display and visible on another;
- independent per-display suppression and restoration;
- valid empty and exact-zero-height occlusion, including visible -> zero-height -> visible;
- negative, NaN, reversed, mixed malformed, body-only, layered/tool/complex, and non-carrying ineligibility;
- ineligible release even under fullscreen suppression;
- missing exact pair, old-x contraction, DisplayId move, retirement, and destruction release;
- failed atomic capture retaining eligible LKG as suppressed without rendering or melting;
- failed capture preserving prior ineligibility;
- workspace-hidden exact-pair carry-forward and removed-display pruning;
- duplicate/conflicting pair fail-closed behavior and reset;
- the invariant that a Window carrier exists only with a matching `eligibleVisible` fact.

## Final validation

All three configured presets completed configure and a clean-first build from the final M4.4 source with warnings-as-errors enabled and zero compiler warnings:

| Preset | Configure | Clean-first build | CTest | Direct checks |
|---|---:|---:|---:|---|
| `windows-msvc-debug` | PASS | PASS, 0 warnings | 8/8 PASS | core 234; tracker 26; display 727; retry 143; provider 127; adapter 50 |
| `windows-msvc-release` | PASS | PASS, 0 warnings | final 8/8 PASS | core 234; tracker 26; display 727; retry 143; provider 127; adapter 50 |
| `windows-clangcl-debug` | PASS | PASS, 0 warnings | 8/8 PASS | core 234; tracker 26; display 727; retry 143; provider 127; adapter 50 |

The first Release CTest attempt had only `yuki_windows_tests` refused at process start by an enterprise Code Integrity policy. This was not a test assertion or product failure. A clean rebuild of that target produced a direct display result of 727 PASS, after which the complete Release CTest finished 8/8 PASS. The final acceptance result is the successful clean-source run; the transient launch denial is retained here rather than hidden.

Real HWND fixture results:

- MSVC Debug: 51 checks PASS; p95/p99 = 3520/3706 us.
- MSVC Release direct: 53 checks PASS; p95/p99/max = 1597/1675/1675 us with the performance gate enabled.
- ClangCL Debug: 51 checks PASS; p95/p99 = 3804/3959 us.

`M3LiveProbe.ps1 -ContractTest` passed 26 checks.

Release `scene_probe --once` exited 0 with `health=healthy`, `enumeration=1`, `hook_active=1`, workspace capability available, 2 displays, 4 native windows, 5 projected fragments, 4 active windows and 0 workspace-hidden windows. Display 1 was `normal`; display 2 was `fullscreen_ground`. This is diagnostic state evidence, not a newly claimed physical display-mode matrix.

## Release 60-second soak

The final Release executable ran as PID 2120 / session 9105896490926 and exited 0 after 60031 ms:

- `frames=1276`, `invalid=0`, expected/actual particles `5000/5000`, `max_gap_ms=141`, cycles/resets `6/1`, `status=PASS`;
- `scene_epoch_valid=1`;
- taskbar `ready/coherent=1`, carriers/stale/mismatch `0/0/0`;
- window scene `healthy/coherent=1`, captures/failures `67/0`, queued `0`;
- `resources_balanced=1`, `system_stable=1`, GDI `11 -> 11`, USER `15 -> 15`, handles `2002 -> 1999`;
- hook start/stop `1/1`;
- exact-session WARNING/ERROR/uppercase FAIL counts were `0/0/0`.

The soak proves stability and atomic scene convergence for the observed two-display state. It does not relabel any unexecuted secondary popup, virtual-desktop, Explorer restart, 3/4-display or 4K scenario as complete.

## Release artifact

- Path: `E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`
- Size: 402944 bytes
- Last write time: `2026-08-19 22:40:29.049 +08:00`
- SHA-256: `F5BFCA2CEB9D567DFA59F9F4C9A553685B9A71E0CB63FBE4C79ED1B889100FE4`

## Historical evidence boundary

`docs/evidence/M4_3_ACCEPTANCE.md` remains the acceptance record for checkpoint `6171d1e`. Its three-toolchain, Release soak, taskbar transition, and user visual observations are not altered or relabeled as M4.4 evidence. They establish the M4.3 historical baseline but do not exercise the new exact-pair state contract.

M4.4 does not require repeating the full M3 A-F matrix. The secondary fullscreen popup, virtual-desktop switching, Explorer restart on corrected source, 3/4-display testing, and 4K stress testing remain previously unexecuted manual coverage unless separately performed and recorded.

## Acceptance decision

- M4.4 functional and automated acceptance is **PASS**.
- The exact-pair P1 is fixed and no technical blocker remains.
- M4.4 checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` has been created; no push or tag is claimed by this document.
- M4 is formally sealed and M5 may begin.
- Secondary-display fullscreen popup, virtual-desktop switching, Explorer restart, 3/4-display testing, and 4K stress testing remain non-blocking, unexecuted manual coverage.
