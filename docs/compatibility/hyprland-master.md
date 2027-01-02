# Hyprland compatibility baseline

## Official `main` `87679d0f` (2027-01-02)

- Target: official `hyprwm/Hyprland`
  `87679d0f2626d85a2eb361585aeaa43e21bc3e8f`; previous lock:
  `5e2143268398081cdd8f58f135f171b109afad65`.
- `5e214326..87679d0f` removes `projSizeUnscaled` from
  `Render::IElementRenderer::calculateUVForSurface`, which now calls
  `Monitor::calculateSurfaceUV`. Overview and Stage use the new hook signature
  and retain their existing projected-size adjustments. Both thunks have
  `HYMISSION_NATIVE_HOOK_ABI` checks against the upstream declaration.

Results against the exact Release build of that revision:

- `build-codex` (CMake/Ninja): Release build passed. CTest passed 20 tests and
  skipped `hymission-hook-aarch64-test` on x86_64. The software rendering tests
  ran with `LP_NUM_THREADS=2` and a temporary Mesa shader cache.
- `tools/verify_dev_hooks.py --hyprland` with `build-codex/hook-abi-flags.rsp`:
  52 signature checks, 53 lookups resolving to 47 unique targets, 41 exact Tiles
  symbols and 1 fixture symbol pass. Both UV lookups resolve the new signature.
  The other audited exports match `5e214326`.
- Validation scope: offline build, tests and symbol audit.

## Official `main` `5e214326` (2026-12-30)

- Target: official `hyprwm/Hyprland`
  `5e2143268398081cdd8f58f135f171b109afad65`; previous lock:
  `264cd9e680cbdf243ba23946e6e56c5574e21d93`.
- No source, configuration, default or version changes. Lock bump only.
- `264cd9e6..5e214326` adds `input:touchpad:tap_and_drag_max_fingers`, a
  SIGHUP handler (`CCompositor::m_hupSigSource`), `CMonitor::m_activeCMType`
  for hyprctl, viewport-offset damage in `WLSurface`, and raises the libinput
  minimum to 1.33; flake inputs bump hyprgraphics, hyprtoolkit,
  hyprtoolkit-lua and nixpkgs (aquamarine stays `2148de7e`); no hooked
  function or looked-up symbol moved.

Results against the exact Release build of that revision:

- `plugin-build.sh --trusted`: build and CTest passed; 20 of 21 tests ran,
  `hymission-hook-aarch64-test` is skipped on x86_64 (also skipped at `264cd9e6`).
- `tools/verify_dev_hooks.py --hyprland`: 52 signature checks, 53 lookups,
  41 tiles symbols and 1 fixture symbol pass.
- `plugin-smoke.sh`: `hymission:toggle` twice, unload: PASS.

## Official `main` `264cd9e6` (2026-12-27)

- Target: official `hyprwm/Hyprland`
  `264cd9e680cbdf243ba23946e6e56c5574e21d93`; previous lock:
  `27833b41fc76b837337a961d79a34126ba19267d`.
- No source, configuration, default or version changes. Lock bump only.
- `27833b41..264cd9e6` adds a `std::optional` check for the `gaps_out`
  workspace rule in `src/input/Touch.cpp` plus a hyprtester case; flake
  inputs are unchanged (aquamarine `2148de7e`); no hooked function or
  looked-up symbol moved.

Results against the exact Release build of that revision:

- `plugin-build.sh --trusted`: build and CTest passed; 20 of 21 tests ran,
  `hymission-hook-aarch64-test` is skipped on x86_64 (also skipped at `27833b41`).
- `tools/verify_dev_hooks.py --hyprland`: 52 signature checks, 53 lookups,
  41 tiles symbols and 1 fixture symbol pass.
- `plugin-smoke.sh`: `hymission:toggle` twice, unload: PASS.

## Official `main` `27833b41` (2026-12-26)

- Target: official `hyprwm/Hyprland`
  `27833b41fc76b837337a961d79a34126ba19267d`; previous lock:
  `eb2e20647629e210ea5e8add5a05ebc103a3fdd8`.
- No source, configuration, default or version changes. Lock bump only.
- `eb2e2064..27833b41` moves `helpers/SystemInfo` to `ipc/s1/SystemInfo`,
  adds `ipc/s1/SystemFingerprint.cpp` and updates the flake inputs
  (aquamarine `2148de7e`); no hooked function or looked-up symbol moved.

Results against the exact Release build of that revision:

- `plugin-build.sh --trusted`: build and CTest passed; 20 of 21 tests ran,
  `hymission-hook-aarch64-test` is skipped on x86_64 (also skipped at `eb2e2064`).
- `tools/verify_dev_hooks.py --hyprland`: 52 signature checks, 53 lookups,
  41 tiles symbols and 1 fixture symbol pass.
- `plugin-smoke.sh`: `hymission:toggle` twice, unload: PASS.

## Official `main` `eb2e2064` (2026-12-25)

- Target: official `hyprwm/Hyprland`
  `eb2e20647629e210ea5e8add5a05ebc103a3fdd8`; previous lock:
  `350939a4466d684e1f437ecd3e18691e34b5bfb5`.
- No source, configuration, default or version changes. Lock bump only.
- `350939a4..eb2e2064` changes `layout/supplementary/DragController.cpp`,
  `protocols/Viewporter.cpp`, `protocols/core/Compositor.cpp` and
  `protocols/types/SurfaceState.cpp` only; no hooked function or looked-up
  symbol moved.

Results against the exact Release build of that revision:

- `plugin-build.sh --trusted`: build and CTest passed; 20 of 21 tests ran,
  `hymission-hook-aarch64-test` is skipped on x86_64 (also skipped at `350939a4`).
- `tools/verify_dev_hooks.py --hyprland`: 52 signature checks, 53 lookups,
  41 tiles symbols and 1 fixture symbol pass.
- `plugin-smoke.sh`: `hymission:toggle` twice, unload: PASS.

## Official `main` `350939a4` (2026-12-24)

- Target: official `hyprwm/Hyprland`
  `350939a4466d684e1f437ecd3e18691e34b5bfb5`; previous lock:
  `34a022239b08a9b62b02cf1edba0ade660db2e10`.
- No source, configuration, default or version changes. Lock bump only.
- `34a02223..350939a4` changes `protocols/core/Compositor.cpp` and
  `xwayland/XWayland.hpp` only; no hooked function or looked-up symbol moved.

Results against the exact Release build of that revision:

- `plugin-build.sh --trusted`: build and CTest passed; 20 of 21 tests ran,
  `hymission-hook-aarch64-test` is skipped on x86_64 (also skipped at `34a02223`).
- `tools/verify_dev_hooks.py --hyprland`: 52 signature checks, 53 lookups,
  41 tiles symbols and 1 fixture symbol pass.
- `plugin-smoke.sh`: `hymission:toggle` twice, unload: PASS.

## Official `main` `34a02223` (2026-12-23)

- Target: official `hyprwm/Hyprland`
  `34a022239b08a9b62b02cf1edba0ade660db2e10`; previous lock:
  `f8f9425637746880df0a23662c4d892e9ed86c6e`.
- No configuration, default or version changes.

| Upstream change | Adaptation |
| --- | --- |
| `60e36a94`: `Config::Actions` moves to `Actions` | Include `actions/Actions.hpp`; rename the C++ uses, the four overview action signatures and the six tiles action signatures. |
| `d6d05b52`: `visibleOnMonitor` becomes `intersectsMonitor` | Rename the three geometry-only queries. The upstream body is unchanged. `visibleOn` is a different, broader predicate. |
| `2ffd5cc0`, `af947313`, `937d869c`: `IHyprRenderer::shouldRenderWindow` moves to `CWindowPresentation` and is removed | Hook `CWindowPresentation::visibleOn(PHLMONITOR) const`. The thunk takes the presentation and recovers the window from `m_window.m_self`. The upstream body is the old one moved, and the overview filtering is unchanged. `HYMISSION_NATIVE_HOOK_ABI` covers the new signature. |
| `e93f3d33`, `faf51818`, `36b4aa1d`: damage API leaves the renderer | Use `Monitor::Damage::monitor` / `box` from `output/Damage.hpp`. The bodies are equivalent. |

Hook review of `f8f94256..34a02223`:

- The disassembly has 10 direct external calls to `visibleOn`, so its callers
  reach the hooked entry instead of an inlined copy.
- The hooked action, unified workspace swipe, `changeWorkspace` and focus paths
  change only in namespaces, includes, damage calls and where the keybind
  invocation and submap state is stored.
- `tools/verify_dev_hooks.py` now also audits the direct Stage and native
  fixture lookups and the mangled fixture symbol.

Results against the exact Release build of that revision:

- `plugin-build.sh --trusted`: build and CTest passed; 20 of 21 tests ran,
  `hymission-hook-aarch64-test` is skipped on x86_64.
- `tools/verify_dev_hooks.py`: 50 signature checks, 51 lookups with 45 unique
  targets, 41 exact tiles symbols and one mangled fixture symbol passed.
- No compiled source depends on `/usr/include/hyprland`.
- `plugin-smoke.sh` with two `hymission:toggle` calls: load, both dispatches and
  unload passed (`SMOKE PASS`).
- `nix build .#hymission` with the updated lock passed. Its sandbox also skips the two
  GL render tests, which ran and passed in the build above.

Not verified: a live session, including the visual result of overview
filtering, closing windows, drag and drop, and screen sharing during overview.

## Official `main` `eccffbcc` (2026-12-14, PR #61)

- Target: official `hyprwm/Hyprland` `eccffbcc7508c351340039a99eb9350608ef154b` (aquamarine `409a2438`).
- Source port by @miguelgargs (PR #61): globals moved to getters
  (`Core::compositor()`, `Render::renderer()`, `Render::GL::gl()`,
  `Layout::mgr()`), headers moved out of `managers/`, input, seat, event loop
  and XWayland types namespaced, workspace state shim headers removed. Exact
  hook symbol strings and test fixtures follow the new mangling.
- Release build in the sandbox passed 21 CTests. The AArch64 hook test skipped
  on x86_64, as on `6cea1c90`. The private compositor loaded the plugin, ran
  the overview toggle twice and unloaded it. No live session.

The flake follows official `hyprwm/Hyprland` `main` and currently locks
`df40c0bd2c7c1dfa2cfd77e91c0f561500fdcc01` (aquamarine `a0228bb8`).
The Release build against this revision passed 20 CTests. The AArch64 hook
test skipped on x86_64. The binary audit resolved all 47 development lookups
and all 41 exact tiles symbols. The private compositor loaded the plugin,
ran the overview toggle twice, and unloaded the plugin successfully.

## Historical baseline (2026-11-07)

- `hyprland-master`: official `hyprwm/Hyprland` `main` =
  `ab6141897d57e609e24c571a762c30c963e0885a` (`version.h` 0.57.0). The flake
  pinned this revision for that run.
- `master`: official release `v0.57.2` = `11cbc6c5` (aquamarine `52ea11f`); see
  that branch's copy of this record.
- Fork: the project's `gfhdhytghd/Hyprland` v0.57.0 (`f6725e43`, aquamarine
  `4abfcab`) is a different commit with a different ABI. The same plugin source
  builds for it, so there is no `my-hyprland-master` branch; open one only when
  the fork needs plugin source changes the official tree does not.
- Date: 2026-11-07.
- Status: **PASS (Release build, 20/20 CTest, hook audit against the binary,
  headless smoke, Nix evaluation) on official `main` `ab614189`. No live
  session.**

## API and ABI changes handled

| Change in the baseline | Plugin adaptation |
| --- | --- |
| `Config::Actions::changeWorkspace(PHLWORKSPACE, bool noFocus)` and `changeWorkspace(const std::string&, bool noFocus)` (`f9f9157a6`, PR #16331) | Overview and tiles thunks forward `noFocus=true` directly to the original, bypassing their focus-change interception. Existing routing passes `false`. `changeWorkspaceOnCurrentMonitor` keeps its separate, unchanged type. Exact symbol strings and free-function ABI assertions use the new signatures. |
| `Event::bus()->m_events.workspace.created` split into `createdEarly` (old emit point, end of `init()`) and `createdLate` (new `ready()`) | Stage and tiles listen to `createdEarly`, keeping the previous timing; tiles still claim a new workspace for the tile focused at creation. |
| New workspaces must be marked `ready()` by their creator after setup; `CState::create()` does not | Every plugin creation goes through `createWorkspace()` / `createWorkspaceForKey()` (`src/workspace_key.hpp`), which marks it ready on the next event-loop turn through an owned `doLaterLock`; `PLUGIN_EXIT` makes pending ones ready and cancels the queued callbacks. |
| `IHyprRenderer::renderLayer(..., popups, lockscreen, workspaceScene)` | Overview and tiles thunks take and forward `workspaceScene`; the two background/bottom-layer snapshot calls pass `false`. Pre-existing mismatch: upstream `a1c2428` already had this signature. |
| `CPlacementController::moveWorkspaceToMonitor(..., noWarpCursor, carryFocus, replace)` | The tiles thunk forwards `replace`; its own old-tile replacement only runs when `replace` is true. The exact tiles symbol string was updated (it would otherwise disable tiles). |
| Legacy GLES2 renderer (`m_eglContextVersion == EGL_CONTEXT_GLES_2_0`) | Stage soft edges fall back to the hard viewport clip, the overview Gaussian blur and framebuffer blits are skipped, before any GLES3 state is touched. Not run on a GLES2 compositor. |

Guards added so the next native signature change fails at build or load time:

- `HYMISSION_NATIVE_HOOK_ABI` (`src/hook_abi.hpp`) compiles each changed thunk's
  member type against the native member (overview `renderLayer`, tiles
  `renderLayer` and `moveWorkspaceToMonitor`). The three changed free-function
  workspace thunks use equivalent `static_assert` checks against the selected
  `Config::Actions::changeWorkspace` overloads.
- CTest `hymission-hook-abi-test` runs `tools/verify_dev_hooks.py --types-only`
  (49 thunk/call types). With `--hyprland <binary>` the script also audits 46
  name lookups and every exact tiles symbol (41) against the binary.
- `PLUGIN_INIT` refuses to load when `__hyprland_api_get_client_hash()` differs
  from the running compositor's `__hyprland_api_get_hash()`.
- CMake adds only the selected `hyprland.pc` prefix's `hyprland/src`; it used to
  add `<dir>/hyprland/src` for every dependency include dir, including
  `/usr/include` (a different installed Hyprland).

## Validation

Exact headers and binary: official `main`
`ab6141897d57e609e24c571a762c30c963e0885a`, from
`/home/wilf/.local/state/hyprland-plugins-maintenance/hyprland/ab6141897d57e609e24c571a762c30c963e0885a`.
The generated hook compile flags select this prefix, not `/usr/include/hyprland`.
Commands below run from the task worktree (`$REPO`); `$PREFIX` is this prefix.

- `/home/wilf/.local/share/hyprland-plugins-maintenance/bin/plugin-build.sh --trusted "$REPO" "$PREFIX" nofocus`:
  exit 0, Release build with no warnings, `100% tests passed out of 20`,
  `== OK`. Log: `build-nofocus.log`. Includes `hymission-hook-abi-test`
  running `--types-only` and native preload tests against the exact binary.
- `python3 tools/verify_dev_hooks.py --build-dir build-nofocus --flags-file build-nofocus/hook-abi-flags.rsp --hyprland "$PREFIX/bin/Hyprland"`:
  exit 0; `PASS: 49 upstream hook/call signature checks`,
  `PASS: 46 lookups, 42 unique exported targets; each resolves exactly once`,
  `PASS: 41 exact tiles symbols resolve exactly once`.
- `/home/wilf/.local/share/hyprland-plugins-maintenance/bin/plugin-smoke.sh "$PREFIX/bin/Hyprland" "$REPO/build-nofocus/libhymission.so" hymission:toggle hymission:toggle`
  (outside the Codex sandbox; nested bubblewrap cannot create the loopback
  netlink socket): `load: ok`, two `dispatch hl.plugin.hymission.toggle: ok`,
  `unload: ok`, `SMOKE PASS`.
- Nix 2.35.4: `flake.nix` pins `github:hyprwm/Hyprland/ab6141897d57e609e24c571a762c30c963e0885a`;
  `nix flake lock` with a local store (`--store`, experimental features
  `nix-command flakes`) locked that revision with Hyprland's own inputs, and
  `nix eval .#packages.x86_64-linux.hymission.drvPath` resolved
  `hymission-0.12.1`. `nix build` was not run.
- No `.clang-format` exists, so clang-format was skipped.

Not verified for this revision: runtime focus retention with
`hl.dsp.workspace.show`, a Debug `-Werror` build, `nix build`, and a live
session.

## Historical initial failure (2026-10-11)

The initial check at upstream `663b29b846e4bad17cfa29941f6d2fbb6b61f139`
failed during Hymission compilation. The migration subsequently addressed:

- `managers/KeybindManager.hpp` was replaced by the `keybinds` subsystem.
- Window headers moved from `desktop/view/Window.hpp` to `desktop/view/window/Window.hpp`.
- Legacy `WORKSPACEID` is unavailable; upstream now uses typed workspace IDs and a new workspace subsystem.
- `SHyprCtlCommand` / `eHyprCtlOutputFormat` were replaced by `IPC::Socket1::SCommand` / `eOutputFormat`, with request/response handlers.
- Renderer state and passes moved from `m_renderData` / `m_renderPass` to explicit render contexts. GL scissor and render-window entry points changed signatures.

Those errors describe the historical check, not the current build result.

## Continuous checks

The branch workflow updates the upstream input before each build and uploads
resolved input metadata even when compilation fails. Push/PR checks become active
after publication. The daily schedule also requires the workflow on GitHub's
default branch. No workflow execution or remote publication occurred in this run.

The latest [Release symbol lookup follow-up](../workspace-tiles-symbol-lookup.md)
validates canonical mangled-name decoding with both normal and deliberately
mispaired API metadata in the same e5a03b6 Release compositor.
