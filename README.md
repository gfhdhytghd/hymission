# hymission

`hymission` is a Hyprland plugin that provides a Mission Control-style overview with live compositor-side previews, scope-aware collection, trackpad gestures, and a workspace strip for active-workspace overview mode.

**Default layout change:** `layout_engine` now defaults to `"natural"`, using the former natural2 algorithm. To keep the previous grid layout, set `layout_engine = "grid"`. `"natural2"` remains a compatible alias.

See the [changelog](https://gfhdhytghd.github.io/hymission/) for release history and unreleased changes.

> [!IMPORTANT]
> This README focuses on installation, public usage, and user-facing configuration. The behavioral contract lives in [`docs/spec.md`](docs/spec.md).

> [!WARNING]
> Hyprland plugins run inside the compositor process. Install plugins only from sources you trust.

> [!WARNING]
> This software is vibe coded: 2% human, 20% Claude, 78% OpenAI Codex. It has been manually audited; warning in case you mind it.

**Inspired By Apple Mission Control**

**Referenced [hyprexpo](https://github.com/hyprwm/hyprland-plugins/tree/main/hyprexpo), [hycov](https://github.com/ernestoCruz05/hycov), and [Hyprspace](https://github.com/KZDKM/Hyprspace).**
## Features

- Mission Control-style overview with animated window previews
- Scope control with default config scope, `onlycurrentworkspace`, and `forceall`
- Mouse, keyboard, and trackpad-driven overview interaction
- Optional selected-preview expansion with local push-away animation
- Gesture-only `recommand` mode for two-sided `toggle` gestures
- Workspace strip for the active-workspace scope, optionally shown in all scopes
- Multi-monitor support
- Optional workspace tiles: up to three independent workspace viewports per monitor
- Pinned-window, special-workspace, and scrolling-layout aware behavior
- Workspace-to-workspace overview transitions without showing the native workspace animation in the middle



https://github.com/user-attachments/assets/7d711730-72f6-4165-94fa-af38bae37385




## Hyprland compatibility

`master` follows the latest official Hyprland release: **v0.57.2** =
`hyprwm/Hyprland` [`11cbc6c5`](https://github.com/hyprwm/Hyprland/releases/tag/v0.57.2),
with locked aquamarine `52ea11f`. `hyprland-master` tracks official `hyprwm/Hyprland`
`main`. A `my-hyprland-master` branch exists only while the project's fork
`gfhdhytghd/Hyprland` needs plugin source changes that the official tree does
not; currently the same source builds for both.

Same-named tags of different trees are different commits with a different ABI
(the fork's v0.57.0 is `f6725e43`): always build against the headers of the
compositor that will load the plugin. When they do not match the running
compositor, the plugin refuses to load and shows a notification; rebuild it for
that compositor (`hyprpm` builds from the running compositor's own headers).

See the [compatibility record](docs/compatibility/hyprland-master.md) for the
tested revisions, the hook ABI checks and runtime evidence limits.

The flake on `hyprland-master` follows official `main`. It currently locks
`87679d0f2626d85a2eb361585aeaa43e21bc3e8f` (aquamarine `590a73b0`).
To check the latest `main`:

```sh
nix flake update hyprland
nix build -L .#hymission
```

Commit the updated `flake.lock` with any required API fixes after the build and
offline tests pass. The compatibility workflow checks
official `main` daily and on `hyprland-master` pushes/PRs, and records resolved
input revisions. GitHub schedules only activate when the workflow also exists on
the repository's default branch. A successful build does not establish live
compositor behavior; runtime acceptance is separate and plugin reloads must be
performed from a safe context.

## Installation

### Install on Omarchy

Hymission ships as an [Omarchy](https://omarchy.org/) shell plugin. Add and enable it with:

```sh
omarchy plugin add https://github.com/gfhdhytghd/hymission.git --enable
```

On first enable a terminal opens, installs any missing build dependencies with `pacman` (it asks for your password), and compiles the plugin against the Hyprland you are running. The build lives in `~/.cache/io.github.gfhdhytghd.hymission/`; nothing is installed system-wide and your Hyprland config files are not edited. When the build finishes the plugin loads and these bindings are registered at runtime:

| Input | Action | Replaces Omarchy default |
| --- | --- | --- |
| `Super + Tab` | Mission Control | Next workspace |
| `Super + Shift + Tab` | Mission Control across all workspaces | Previous workspace |
| Three-finger vertical swipe | Open or close Mission Control | — |

A key you bound yourself is never taken over; it is skipped and logged instead. To choose your own bindings and settings, copy [`omarchy/defaults.lua`](omarchy/defaults.lua) to `~/.config/hymission/omarchy.lua` and edit it. When that file exists it replaces the defaults above, and it is applied after every config reload. Configure `plugin.hymission` there rather than in `hyprland.lua`: the plugin is not loaded yet when your main config first runs.

After a Hyprland update, a notification offers to rebuild. `omarchy plugin update` pulls new versions and asks for a rebuild only when the native code changed. If you previously installed Hymission with `hyprpm`, run `hyprpm disable hymission` first so only one copy is loaded.

`omarchy plugin disable io.github.gfhdhytghd.hymission` unloads the plugin and restores Omarchy's bindings. `omarchy plugin remove io.github.gfhdhytghd.hymission` does the same and deletes the checkout; remove `~/.cache/io.github.gfhdhytghd.hymission` as well to reclaim the build space.

### Install with `hyprpm`

`hyprpm` is the preferred user-facing install path in the Hyprland ecosystem.

```sh
hyprpm update
hyprpm add https://github.com/gfhdhytghd/hymission
hyprpm enable hymission
hyprpm reload
```

The build also installs `hymission-search-input` to `~/.local/bin/`, following the
same user-local helper installation approach as HyprCapture. The plugin checks
this location directly, so it does not need to be on `PATH`.

If you use Hyprland's permission system, you may need to allow `hyprpm` in your config:

```lua
hl.permission("/usr/(bin|local/bin)/hyprpm", "plugin", "allow")
```

Do not also manually `hyprctl plugin load` the same plugin if you manage it through `hyprpm`.

### Manual build and reload

For local development, `hymission` uses CMake and outputs `build-cmake/libhymission.so`.

Requirements:

- Hyprland development headers for the exact Hyprland build you are running (the plugin refuses to load otherwise)
- `cmake`
- `pkg-config`
- a C++23-capable compiler
- GLib 2, GTK 4, gtk4-layer-shell, and libadwaita (used by the bundled Wayland IME search helper; libadwaita follows the system light/dark preference)

`nlohmann/json` is bundled as a single header under `src/vendor/` (v3.12.0),
so no system package is required. Do not re-add `find_package(nlohmann_json)`.

Build:

```sh
cmake -DCMAKE_BUILD_TYPE=Release -B build-cmake
cmake --build build-cmake -j"$(nproc)"
ctest --test-dir build-cmake --output-on-failure
```

Unload (optional): only needed if a previous copy is already loaded, so you
start from a clean state. `plugin not loaded` is expected and harmless when a
path was not the active copy.

```sh
hyprctl plugin unload "$(pwd)/build-cmake/libhymission.so"
```

> If you previously built into a different directory, unload that path too,
> e.g. `build/` or `build-meson/`.

Load the freshly built copy and confirm it is active:

```sh
hyprctl plugin load "$(pwd)/build-cmake/libhymission.so"
hyprctl plugin list
```

Build outputs:

- Plugin: `build-cmake/libhymission.so`
- Search input helper: `build-cmake/hymission-search-input`
- Layout demo: `build-cmake/hymission-layout-demo`
- Layout test: `build-cmake/hymission-mission-layout-test`
- Logic test: `build-cmake/hymission-overview-logic-test`

## Usage

### Dispatchers

```lua
hl.bind("SUPER + TAB", hl.plugin.hymission.toggle)
hl.bind("SUPER + SHIFT + TAB", function()
    hl.plugin.hymission.toggle("reverse")
end)
hl.bind("SUPER + CTRL + TAB", hl.plugin.hymission.close)
hl.bind("SUPER + C", function()
    hl.plugin.hymission.toggle("onlycurrentworkspace")
end)
hl.bind("SUPER + A", function()
    hl.plugin.hymission.toggle("forceall")
end)
hl.bind("SUPER + M", hl.plugin.hymission.debug_current_layout)
```

Lua configuration should normally call the native plugin functions shown below. The
colon-form names are the corresponding legacy dispatchers for non-Lua
configuration.

| Lua function | Legacy dispatcher | Arguments | Behavior | Why it exists |
| --- | --- | --- | --- | --- |
| `hl.plugin.hymission.toggle(args?)` | `hymission:toggle` | Optional scope; optional `reverse` | Opens overview while it is hidden and closes it while it is visible. In toggle switch mode, repeated calls cycle the selection instead of closing it. | Provides the normal one-key overview entry point. Its state-aware behavior also lets the same modifier-backed binding act as an Alt-Tab-style switcher. |
| `hl.plugin.hymission.open(args?)` | `hymission:open` | Optional scope | Ensures overview is open. Calling it again with the same scope is a no-op; a different scope rebuilds the visible overview for that scope. | Gives gestures, scripts, and other stateful integrations a deterministic “show overview” operation without the risk that `toggle` closes an already-visible overview. |
| `hl.plugin.hymission.close()` | `hymission:close` | None | Ensures overview is closed. Calling it while overview is already inactive or closing is a no-op. | Gives cancellation paths, scripts, and integrations a deterministic “leave overview” operation without the risk that `toggle` opens it. |
| `hl.plugin.hymission.debug_current_layout()` | `hymission:debug_current_layout` | None | Computes the default-scope layout and shows a notification containing the preview count and up to three preview rectangles, without entering overview. | Started as the layout-prototype entry point and remains a low-risk way to verify window collection and layout geometry without taking over input or rendering overview. |

#### Scope arguments

| Argument | Accepted by | Meaning |
| --- | --- | --- |
| No argument | `toggle`, `open` | Use the collection scope selected by the plugin configuration. |
| `onlycurrentworkspace` | `toggle`, `open` | Show only the current regular workspace on the anchor monitor. |
| `forceall` | `toggle`, `open` | Show all regular workspaces across participating monitors and include currently visible special workspaces. |
| `reverse` | `toggle` only | Move backward in toggle switch mode. It can be combined with one scope, for example `forceall,reverse`. Outside an active switch session it only affects the initial switch-mode selection. |

### Toggle Switch Mode

Toggle switch mode only changes `hymission:toggle`; `open`, `close`, and gesture
paths keep their normal behavior.

| Option | Type | Default | Meaning | Why it exists |
| --- | --- | --- | --- | --- |
| `toggle_switch_mode` | bool | `0` | Turns a hidden-state `toggle` into the start of a switch session. While that session is visible, later `toggle` calls cycle through the existing overview order instead of closing overview. | A normal toggle can only alternate between open and closed. This mode adds a transient Alt-Tab / Super-Tab workflow without creating a separate task-switch list or changing explicit `open` and `close`. |
| `switch_toggle_auto_next` | bool | `1` | Immediately advances one target when the first `toggle` opens a switch session. `reverse` changes that first step to the previous target. | Makes the first modifier-plus-Tab press select a different window, matching conventional task switchers; disable it when the session should initially stay on the current selection. |
| `switch_release_key` | string | `Super_L` | Commits the current selection and closes the switch session when this keysym or `code:N` key is released. Release state is checked across active keyboards and by a polling fallback. | Lets the overview remain visible only while the modifier is held, and keeps release-to-commit reliable across focus changes, multiple keyboards, and missed per-window release events. |

With a binding such as `hl.bind("SUPER + TAB", hl.plugin.hymission.toggle)` and:

```lua
hl.config({
    plugin = {
        hymission = {
            toggle_switch_mode = 1,
            switch_toggle_auto_next = 1,
            switch_release_key = "Super_L",
        },
    },
})
```

| Input | Result |
| --- | --- |
| First `SUPER+TAB` | Opens overview as a switch session and, with `switch_toggle_auto_next = 1`, selects the next target. |
| Repeated `TAB` while `SUPER` stays held | Cycles forward through the current overview order with wraparound. |
| `SUPER+SHIFT+TAB` bound to `toggle("reverse")` | Opens and cycles the switch session backward. |
| Release `SUPER` | Commits the current selection and exits overview. |

This mode is intended for modifier-backed bindings such as `ALT+TAB` and
`SUPER+TAB`.

Hymission exposes native plugin functions under `hl.plugin.hymission`:

```lua
hl.bind("SUPER + TAB", hl.plugin.hymission.toggle)
hl.bind("SUPER + A", function()
    hl.plugin.hymission.toggle("forceall")
end)
hl.bind("SUPER + S", function()
    hl.plugin.hymission.open("onlycurrentworkspace")
end)
hl.bind("SUPER + Escape", hl.plugin.hymission.close)
hl.bind("SUPER + O", function()
    hl.plugin.hymission.fullscreen({ mode = "maximized", action = "toggle" })
end)
```

Available functions:

- `hl.plugin.hymission.toggle(args?)`
- `hl.plugin.hymission.open(args?)`
- `hl.plugin.hymission.close()`
- `hl.plugin.hymission.fullscreen({ mode = "fullscreen"|"maximized", action = "toggle"|"set"|"unset" })`
- `hl.plugin.hymission.debug_current_layout()`
- `hl.plugin.hymission.dispatch(name, args?)`
- `hl.plugin.hymission.gesture(table|string, disable_inhibit?)`

`toggle` and `open` accept the optional scope arguments `forceall` and `onlycurrentworkspace`. Only `toggle` additionally accepts `reverse` as a switch-session direction modifier.

### Gestures

Register Hymission gestures through `hl.plugin.hymission.gesture(...)` instead of `hl.gesture({ action = function() ... end })` when you want continuous overview progress:

```lua
hl.plugin.hymission.gesture({
    fingers = 4,
    direction = "vertical",
    action = "toggle",
    args = "forceall",
})

hl.plugin.hymission.gesture({
    fingers = 4,
    direction = "vertical",
    action = "toggle",
    recommand = true,
})

hl.plugin.hymission.gesture({
    fingers = 4,
    direction = "vertical",
    action = "open",
    scope = "onlycurrentworkspace",
})

hl.plugin.hymission.gesture({
    fingers = 3,
    direction = "horizontal",
    action = "scroll",
    mode = "layout",
})

-- Native alternative:
-- hl.gesture({ fingers = 3, direction = "horizontal", action = "scroll_move" })

hl.plugin.hymission.gesture({
    fingers = 3,
    direction = "vertical",
    action = "workspace",
})
```

Optional gesture fields are `mods`, `scale`, and `disable_inhibit`.

Gesture notes:

- `vertical` and `horizontal` are supported for plugin-managed overview gestures; `hymission:scroll,layout` also supports `swipe`
- default gesture semantics are state-aware: hidden overview opens in the configured direction, and visible `hymission:toggle,*` overview can close in either swipe direction
- `recommand` is gesture-only and is only valid with `hymission:toggle`
- scrolling layout movement supports both `hymission:scroll,layout` and Hyprland's official `scrollMove` / Lua `scroll_move`
- workspace swipes should use `hl.plugin.hymission.gesture({ ..., action = "workspace" })`; Hymission already intercepts that path while overview is visible
- with `gestures:workspace_swipe_forever` enabled, each overview workspace transition consumes its swipe distance; one physical gesture can create at most one new empty workspace, even past the final workspace. Existing workspaces remain navigable; `gestures:workspace_swipe_create_new = 0` disables creation and retains native target/wrap selection
- in `recommand` mode, one side opens `forceall` and the other side opens `onlycurrentworkspace`
- in `onlycurrentworkspace` overview, an empty workspace cannot be extended into another new workspace, even with a fresh gesture. Open or move a non-pinned window into it before creating the next one. Existing workspaces remain reachable; empty workspaces on the opposite side or another monitor do not block creation.
- switching from one visible `recommand` side to the other only works in the side-changing direction; it must pass through hidden state and then cross a small transfer gap before the opposite side starts opening
- swiping the other visible `recommand` direction only exits overview back to hidden and does not continue into the opposite side
- a gesture that started from hidden can still be pulled back to cancel, but it cannot become a new visible-start close/transfer gesture until you lift and swipe again
- release still uses a `50% + velocity` commit rule

## Configuration

All user-facing settings live under `plugin.hymission` in `hl.config`.

Overview reserves a 64 logical pixel search header after layer-shell exclusive
zones and the workspace strip. The search box is centered in that header on the
owning output, including when the strip is anchored at the top. The header stays
reserved while search is hidden, so starting a search does not move previews.
`outer_padding_top` adds space below the header; its default remains `32`.
If you previously used `92` solely to avoid the search box, change it to `32`:
keeping `92` is supported and adds another 60 pixels of breathing room.
`hide_bar_when_strip` hides exclusive bars visually but keeps their reservation,
so hiding a bar does not move the strip or search box into its reserved area.

With workspace tiles enabled, strip columns keep their existing per-tile layout.
All overview uses one combined content area; workspace overview keeps previews
inside each tile and reserves the search header in every tile. Both scopes use
one search box over the combined content area, because search already filters
all collected workspaces, including all visible tiles in workspace overview.
Changing tile focus does not change the search scope.

The default backdrop adds one translucent black quad per overview output, without
blur or extra snapshot allocation. Transparent color with `backdrop_blur = 0`
skips that pass; tint opacity follows the overview opening/closing progress.
Stage alone is not dimmed, and strip/Stage snapshot rendering excludes the tint.

Example:

```lua
hl.config({
    plugin = {
        hymission = {
            -- Layout: common geometry and sizing
            outer_padding_top = 32, -- Additional gap below the automatic search header
            outer_padding_right = 32,
            outer_padding_bottom = 32,
            outer_padding_left = 32,
            row_spacing = 32,
            column_spacing = 32,
            min_window_length = 120,
            min_preview_short_edge = 32,
            small_window_boost = 1.35,
            max_preview_scale = 0.95,
            workspace_overview_max_preview_scale = 0.95,
            min_slot_scale = 0.10,
            one_workspace_per_row = 0,

            -- Layout: engine selection and per-engine settings
            layout_engine = "natural",
            layout_engine_forceall = "",
            layout_engine_all = "",
            layout_engine_onlycurrentworkspace = "",
            layout_scale_weight = 1.0,
            layout_space_weight = 0.10,

            -- Behavior: workspace scope and transitions
            multi_workspace_sort_recent_first = 1,
            only_active_workspace = 0,
            only_active_monitor = 0,
            show_special = 0,
            workspace_change_keeps_overview = 1,

            -- Behavior: hover and selection
            selected_expand_scale = 1.18,
            hover_expand_scale = 1.18,
            overview_focus_follows_mouse = 1,
            show_focus_indicator = 0,
            grouped_windows_policy = "expanded",
            grouped_windows_collapsed_labels = 1,
            grouped_windows_collapsed_scroll = 1,

            -- Animation: hover relayout
            hover_relayout_animation = "",
            hover_relayout_duration = 140,
            hover_relayout_curve = "ease_out_cubic",

            -- Behavior: toggle switch and gestures
            toggle_switch_mode = 0,
            switch_toggle_auto_next = 1,
            switch_release_key = "Super_L",
            gesture_invert_vertical = 0,

            -- Niri mode
            niri_mode = 0,
            niri_scroll_pixels_per_delta = 1.0,
            niri_workspace_scale = 1.0,
            niri_scrolling_preview_gap = 24,

            -- Workspace strip and bar
            workspace_strip_anchor = "left",
            workspace_strip_empty_mode = "existing",
            workspace_strip_thickness = 160,
            workspace_strip_gap = 24,
            workspace_strip_force_show = 0,
            workspace_strip_refresh_ms = 500,
            hide_bar_when_strip = 1,
            hide_hyprbars_during_overview = 0,
            hide_hyprglass_during_overview = 1,
            bar_single_mission_control = 0,
            hide_bar_animation = 1,
            hide_bar_animation_blur = 1,
            hide_bar_animation_move_multiplier = 0.8,
            hide_bar_animation_scale_divisor = 1.1,
            hide_bar_animation_alpha_end = 0,

            -- Label picking and window controls
            pick_labels_enabled = 0,
            pick_labels_show = 1,
            pick_labels_mode = "sequential",
            pick_labels_direct_activate = 0,
            window_decoration_enabled = 1,
            close_button_enabled = 0,
            close_button_size = 18,
            close_button_inset = 0,

            -- Appearance and color customization
            backdrop_blur = 0,
            backdrop_color = "rgba(00000026)",
            focus_hover_color = "rgba(f2f7ff8c)",
            focus_selected_color = "rgba(3dc7fff2)",
            focus_hover_thickness = 2,
            focus_selected_thickness = 3,
            workspace_strip_inactive_tint_color = "rgba(00000000)",

            -- Debug
            debug_logs = 0,
            debug_surface_logs = 0,
        },
    }
})
```

### Layout

#### Common geometry and sizing

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `outer_padding` | int | `32` | Legacy fallback for all four edge paddings. |
| `outer_padding_top` | int | `32` | Additional top padding below the reserved search header. |
| `outer_padding_right` | int | `32` | Right padding for the overview content area. |
| `outer_padding_bottom` | int | `32` | Bottom padding for the overview content area. |
| `outer_padding_left` | int | `32` | Left padding for the overview content area. |
| `row_spacing` | int | `32` | Vertical spacing between preview rows. |
| `column_spacing` | int | `32` | Horizontal spacing between preview columns. |
| `min_window_length` | int | `120` | Minimum edge length used before layout scoring. |
| `min_preview_short_edge` | int | `32` | Minimum rendered short edge for previews, used to keep ultra-wide, ultra-tall, or very small windows recognizable. |
| `small_window_boost` | float | `1.35` | Weight boost applied to smaller windows during layout. |
| `max_preview_scale` | float | `0.95` | Maximum preview scale for all-workspace / multi-workspace overview. |
| `workspace_overview_max_preview_scale` | float | `0.95` | Maximum preview scale for active-workspace overview, including niri direct overview. |
| `min_slot_scale` | float | `0.10` | Minimum allowed slot scale. |
| `one_workspace_per_row` | bool | `0` | Keep each workspace on its own row instead of searching for the best row count. |

#### Engine selection and scope overrides

An empty scope override inherits `layout_engine`.

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `layout_engine` | string | `natural` | Geometry solver. `natural` uses the former natural2 algorithm; `natural2`, `apple`, `apple-like`, `expose`, and `mission-control` are aliases. `grid` keeps row search; `thumbnail` / `thumbnails` preserves workspace miniature geometry. |
| `layout_engine_forceall` | string | empty | Engine override for the explicit `forceall` dispatcher scope. Falls back to `layout_engine_all`, then `layout_engine`. |
| `layout_engine_all` | string | empty | Engine override for the default all-workspace / multi-workspace scope. |
| `layout_engine_onlycurrentworkspace` | string | empty | Engine override for `onlycurrentworkspace` and default active-workspace scope. |

#### Grid / row-search engine

These scoring weights affect `grid` (and a thumbnail grid fallback) only. The natural engine does not use them.

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `layout_scale_weight` | float | `1.0` | Weight of preview scale in the layout scoring pass. |
| `layout_space_weight` | float | `0.10` | Weight of space utilization in the layout scoring pass. |

#### Natural engine

The default natural engine preserves source positions with uniform scaling when they fit without overlap. Otherwise it packs workspace bands and scrolling columns into centered rows, preserving aspect ratios and spatial order. Stable window identities retain allocations during one overview session, including filtering and local insertions; separate monitor/tile/workspace regions own separate history.

Padding is applied once to the supplied region. `row_spacing` and `column_spacing` set minimum gaps; `min_window_length` reserves space for small windows and `small_window_boost` weights their allocation. Preview scale caps remain in effect. `min_slot_scale` and `min_preview_short_edge` are readability goals: infeasible layouts reduce spacing and then size rather than dropping windows or distorting aspect ratios. `one_workspace_per_row` forces separate workspace bands.

While overview is open, an unchanged window set keeps its base slots and source geometry frozen, including native resizes caused by focus. Selected/hovered enlargement is a separate, order-preserving ripple; it reduces growth when necessary to avoid crossing another preview. Opening/closing/filtering windows, changing regions or changing layout constraints can update the layout.

Recent-use sorting does not impose a size gradient or override natural spatial ordering. The legacy natural solver, its iterative repulsion, corner filling and per-window free-scale optimization have been removed.

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `natural_scale_flex` | float | `0.22` | Deprecated, ignored. Still accepted so existing configurations do not produce errors. |

Non-finite numeric settings use their defaults. Layout padding, spacing and minimum lengths are limited to 0–4096 logical pixels; preview scales to 0–4, small-window boost to 0.1–4, and layout weights to 0–100. The minimum slot scale cannot exceed the maximum preview scale. Workspace strip refresh intervals are limited to 0–60000 ms (0 keeps frame-driven refresh). Gesture finger counts must be decimal integers from 2 to 9; scales must be finite and are limited to 0.1–10.

### Behavior

#### Workspace scope, ordering, and transitions

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `multi_workspace_sort_recent_first` | bool | `1` | Multi-workspace overview only. When enabled, `forceall` and any default overview scope that spans multiple workspaces place more recently used windows earlier in the grid, filling left-to-right then top-to-bottom. Toggle switch sessions always use this order. |
| `only_active_workspace` | bool | `0` | Restrict the default scope to the active regular workspace per participating monitor. |
| `only_active_monitor` | bool | `0` | Restrict the default scope to the monitor under the cursor. |
| `show_special` | bool | `0` | Include currently visible special workspaces in the default scope. |
| `workspace_change_keeps_overview` | bool | `1` | Keep overview open when switching workspaces in active-workspace scope. |
| `gesture_close_restores_focus` | bool | `1` | When a trackpad close gesture (swipe) commits, return focus to the window that was focused before overview opened instead of activating the hovered preview. Click and `Return` still activate the selection. Set to `0` for the old behaviour where a swipe-close commits whatever the pointer hovers. |

In multi-workspace overview, hover-driven real focus may still cross workspaces,
but the overview grid stays anchored instead of rebuilding on every workspace
change. In active-workspace overview, workspace changes use the dedicated
overview-to-overview transition path.

#### Hover and selection behavior

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `selected_expand_scale` | float | `1.18` | Selected-preview scale multiplier. Values are clamped to `1.0` - `2.0`; `1.0` disables selected expansion, and layout bounds may cap the visible result. |
| `hover_expand_scale` | float | `1.18` | Independently hovered-preview scale multiplier when `overview_focus_follows_mouse = 0`. Values are clamped to `1.0` - `2.0`; `1.0` disables hover expansion. It is ignored when focus follows the mouse. |
| `overview_focus_follows_mouse` | bool | `1` | Keep the overview selection aligned with hover and sync real focus when allowed. When enabled, hover uses `selected_expand_scale` through the updated selection and `hover_expand_scale` is ignored. When disabled, different selected and hovered previews may be enlarged at the same time; if both refer to the same preview, the larger scale wins (scales do not multiply). |
| `expand_selected_window` | bool | `0` | Deprecated compatibility key. It is accepted to avoid a config error but ignored, and an on-screen migration notice asks the user to switch to `selected_expand_scale` / `hover_expand_scale`. |
| `show_focus_indicator` | bool | `0` | Render selected and hovered preview focus chrome. |

To enlarge only the hovered preview, without giving the previously focused
window a persistent size bonus, set these values inside your existing
`plugin.hymission` table passed to `hl.config`:

```lua
selected_expand_scale = 1.0,
hover_expand_scale = 1.25,
overview_focus_follows_mouse = 0,
```

This keeps selection independent of hover: the selected window also enlarges
while hovered and returns to its base scale when the pointer leaves. Keyboard
selection remains available, but hover no longer changes selection or real
focus. A window already under the pointer when overview opens can still enlarge
because it is hovered.

| `overview_focus_follows_mouse` | `selected_expand_scale` | `hover_expand_scale` | Result |
| --- | --- | --- | --- |
| `0` | `1.0` | `1.25` | Hover expansion only, including over the selected window. |
| `0` | `1.25` | `1.0` | Selected expansion only. |
| `0` | `1.0` | `1.0` | Neither selected nor hovered expansion. |
| `0` | `1.25` | `1.5` | Independent expansion; the same preview uses `1.5`. |
| `1` | `1.0` | `1.25` | No expansion; the hover scale is ignored in this mode. |
| `1` | `1.25` | `1.0` | Selection follows hover and uses `1.25`. |

Remove the deprecated `expand_selected_window` key when migrating: setting it
to either `0` or `1` does not override either scale. These effects apply to grid
and natural layouts, not the thumbnail layout. The requested multiplier is
limited by available space, spacing and collision constraints; `2.0` can therefore
look the same as a smaller value in a crowded layout. A single-window overview
does not expand its preview.

While overview is visible, vertical mouse-wheel input cycles the selected
window in overview order: scrolling down selects the next window and scrolling
up selects the previous one, wrapping at either end. In collapsed grouped-window
mode, scrolling over a grouped preview continues to cycle that group's members
instead.

#### Toggle switch behavior

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `toggle_switch_mode` | bool | `0` | Turn `hymission:toggle` into a toggle-only switch session. Intended for modifier-backed bindings such as `ALT+TAB` / `SUPER+TAB`. |
| `switch_toggle_auto_next` | bool | `1` | Toggle switch mode only. When enabled, the first switch-mode `toggle` both opens overview and advances to the next target. |
| `switch_release_key` | string | `Super_L` | Toggle switch mode only. Release of this key commits the current selection and closes the switch session. Supports keysym names such as `Alt_L` / `Super_L` and `code:N`, and release tracking is resilient to missing per-window release events. |

Toggle switch mode keeps the normal hover semantics: with
`overview_focus_follows_mouse = 1`, moving the pointer can retarget the final
selection committed when the modifier is released.

#### Gesture behavior

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `gesture_invert_vertical` | bool | `0` | Invert the plugin-managed vertical overview gesture direction. |

### Animations

#### Hover relayout animation

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `hover_relayout_animation` | string | empty | Hyprland animation leaf used for selected-preview hover relayout, for example `windowsMove`. When set to a valid leaf, Hyprland's animation tree controls speed and supports both bezier and spring curves. Invalid or empty values fall back to `hover_relayout_duration` / `hover_relayout_curve`. |
| `hover_relayout_duration` | float | `140` | Fallback selected-preview hover relayout duration in milliseconds. Values are clamped to `0` - `2000`; `0` completes immediately. Ignored when `hover_relayout_animation` resolves to a valid Hyprland animation leaf. |
| `hover_relayout_curve` | string | `ease_out_cubic` | Fallback selected-preview hover relayout easing curve. First tries a Hyprland registered bezier name such as `default`, `linear`, or `easeOutQuint`; otherwise supports `ease_in_cubic`, `ease_out_cubic`, and `ease_in_out_cubic`, with invalid values falling back to `ease_out_cubic`. Ignored when `hover_relayout_animation` is active. |

### Niri mode

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `niri_mode` | bool | `0` | Enable niri-like overflow behavior for the edge workspace strip. This is opt-in and does not turn the strip into the main overview content. |
| `niri_scroll_pixels_per_delta` | float | `1.0` | Multiplier for `hymission:scroll,layout` movement outside overview. A value of `1.0` maps roughly one `gestures:workspace_swipe_distance` of finger travel to one viewport of scrolling-layout movement. Native `scrollMove` ignores this option. |
| `niri_workspace_scale` | float | `1.0` | Niri mode strip thumbnail scale inside the configured strip thickness. Values are clamped to `0.05` - `1.0`; `1.0` uses the full strip cross-axis size. |
| `niri_scrolling_preview_gap` | int | `24` | Extra gap in pixels between niri direct scrolling-layout preview cells along the scrolling axis. In horizontal scrolling layouts this is the horizontal preview gap. |

With `niri_mode = 1`, the strip stays in the configured edge band and the main
overview remains the scaled window overview. The strip uses monitor-aspect
workspace thumbnails, centers the active workspace on open, and allows the
thumbnail list to overflow instead of shrinking every workspace into view.
Tiled `scrolling` layout previews use `workspace_overview_max_preview_scale` on
the non-scrolling axis and may overflow along the scrolling axis, so gesture
panning moves the centered row or column. Both `hymission:scroll,layout` and Lua
`scroll_move` can scroll the layout inside the niri overview; workspace switching
continues to use `hl.plugin.hymission.gesture({ ..., action = "workspace" })`.

### Grouped windows

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `grouped_windows_policy` | string | `expanded` | `expanded` shows every member of a Hyprland window group as a separate live preview. `collapsed` gives each group one stable overview slot bound to its current member. Unknown values fall back to `expanded`. |
| `grouped_windows_collapsed_labels` | bool | `1` | In `collapsed` mode, draw an equal-width title tab for every group member. Clicking a tab changes the current member immediately without closing overview. |
| `grouped_windows_collapsed_scroll` | bool | `1` | In `collapsed` mode, vertical scrolling over a grouped preview selects the previous or next member. The selection is committed immediately and remains after closing with `Escape`. |

Hymission suppresses Hyprland's native groupbar only while overview is visible.
In `expanded` mode, inactive group members ignore Hyprland's group-layout alpha
inside overview while retaining their normal rule and fade opacity. Dragging any
group member moves the whole group: all member previews shrink into a bounded
stack under the pointer, then return together or animate into the target
workspace thumbnail. Group order, membership, and lock state are preserved.

### Keyboard navigation

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `vim_keys` | bool | `0` | Use `h/j/k/l` to move left/down/up/right. Forces keyboard pick labels off and shows a warning, regardless of `pick_labels_enabled`. Overview opens ready for navigation; press `/` to search. |

Outside search, `Tab` and `Shift+Tab` cycle the selection in the same order the mouse wheel uses, independent of
`vim_keys`. `Return` activates the selection and `Escape` closes overview.

### Label picking

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `pick_labels_enabled` | bool | `0` | Enable direct keyboard selection in the configured `pick_labels_mode`. When labels are shown, it reuses `close_button_color` / `close_button_glyph_color` / `close_button_size` for styling; previews too small for a legible chip skip drawing it but remain selectable. |
| `pick_labels_show` | bool | `1` | Controls whether label chips are drawn. Set to `0` to keep keyboard picking active without displaying labels; `pick_labels_enabled` must still be `1`. |
| `pick_labels_mode` | string | `sequential` | `sequential` keeps the numbered `1`-`9`, `A1`-`Z9` scheme. `spatial` maps the physical ANSI alphanumeric and punctuation area to preview centers across the participating monitors. Up to 47 windows receive distinct single-key labels; denser layouts share a primary key and show a two-key route such as `FF` or `FR`. |
| `pick_labels_direct_activate` | bool | `0` | Only applies when `pick_labels_enabled = 1`. `0` only moves the selection (still requires `Return` to confirm, same as arrow keys); `1` activates and closes overview immediately when a pick label is hit. |

- In `sequential` mode, past the 9th window a letter key (`A`-`Z`) arms a ~1.5s prefix waiting for its digit (e.g. `A` then `2` picks `A2`); any other key cancels the prefix without losing its own normal effect (e.g. `Esc` still closes overview).
- In `spatial` mode, key positions and activation use physical ANSI alphanumeric and punctuation keycodes (`` ` 1-0 - = Q-P [ ] \\ A-L ; ' Z-M , . / ``), while badge text follows the active keyboard's current XKB layout automatically (using its unshifted level, so Shift/Caps Lock do not change the badge). A shared primary waits up to ~1.5s for the same key (center) or an adjacent key in the labelled direction; equivalent adjacent keys in that direction are also accepted.
- Label input only consumes plain keys (Shift and Caps Lock are allowed). Ctrl, Alt, and Super combinations are left to Hyprland, so global shortcuts remain available while overview is open.

### Window search

Search filters the current overview scope by Unicode-normalized, case-insensitive window title or class and relayouts matching previews as the query changes.

- With `vim_keys = 1`, overview opens ready for `h/j/k/l` navigation with pick labels forcibly disabled. Press `/` to enter search; letters then type normally.
- Outside search, `Tab` / `Shift+Tab` cycle selection forward / backward, independently of `vim_keys`.
- With `vim_keys = 0` and `pick_labels_enabled = 0`, overview opens with the top-centered search bar visible and focused, ready for typing or IME input.
- With `pick_labels_enabled = 1`, press `/` to enter search. This takes priority over the spatial `/` label. Labels and label-prefix state are disabled for the remainder of that overview search session.
- An empty query restores all scoped windows while keeping search active. A query with no matches keeps overview open and displays `0 results`.
- Arrow keys navigate matching previews, `Return` activates the selection, and `Escape` exits overview. While an IME preedit is active, candidate navigation, confirmation, and cancellation are handled by the IME first.
- The helper is installed with Hymission and communicates only through an inherited Unix socketpair; it does not expose a filesystem or network socket.

### Window decorations and controls

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `window_decoration_enabled` | bool | `1` | Preserve eligible window borders and shadows on overview previews. This does not control Hymission's label chips or close buttons. |
| `close_button_enabled` | bool | `0` | Show a clickable close button on eligible window previews. |
| `close_button_size` | int | `18` | Close-button size in logical pixels. Also supplies the label-chip font-size scale. Values below `8` are clamped. |
| `close_button_inset` | int | `0` | Additional inset applied to the close-button position. |

### Appearance

#### General appearance

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `backdrop_blur` | bool | `0` | Blur the full-monitor overview backdrop. |
| `focus_hover_thickness` | float | `2` | Hover focus outline thickness in logical pixels, rounded to a whole number; `0` draws no outline. |
| `focus_selected_thickness` | float | `3` | Selected focus outline thickness in logical pixels, rounded to a whole number; `0` draws no outline. |

### Workspace strip and bar

#### Workspace tiles

Tiles are disabled by default. Enable the feature in your existing plugin block:

```lua
hl.config({ plugin = { hymission = {
    tiles_enabled = 1,
    tile_min_width = 240,       -- logical pixels
    tile_divider_hit_width = 8, -- total divider hit width
} } })

hl.plugin.hymission.tile_add() -- split the focused tile, create a workspace
hl.plugin.hymission.tile_focus("left")
hl.plugin.hymission.tile_move_window("right")
hl.plugin.hymission.tile_resize({ delta = "+80px" })
hl.plugin.hymission.tile_remove()
```

Each physical monitor supports at most three tiles. Each tile keeps its own
active workspace and history. Requesting a workspace already visible in another
tile focuses that tile; an explicit on-current-monitor request swaps the active
workspaces. Native directional focus crosses tile boundaries. New windows enter
the focused tile unless an explicit native placement rule chooses otherwise.
Fullscreen and maximize stay inside the owning tile. Special workspaces and
pinned windows retain monitor-wide behavior.

`tile_add({ workspace = "name:dev", width = "40%" })` can use a hidden workspace
already on that monitor. The new width comes from the focused tile. Resize accepts
either `width` or `delta`, with an optional `neighbor = "left"` or `"right"`;
percentages refer to the physical monitor's logical width. Tile boundaries have
no persistent divider line. Drag a boundary to
resize its adjacent pair; Esc restores the starting widths. Removing a tile
hides its workspace without merging or closing its windows. Disabling tiles
keeps the focused workspace and restores the full output area.

Overview windows and workspace strips are grouped by tile. Vertical strips use
two columns per group; horizontal strips use two rows. Clicking a workspace
targets its group. Stage places a sidebar inside each tile, beside its desktop.
Drag a preview to another column or desktop to move its window; drag an empty
part of a stage card to move the whole stage. With one tile, dropping on a desktop
half splits it. With two tiles, a source-tile half or another tile's outer 20%
can create the third. At three tiles, desktop drops move windows. The translucent
preview and divider show the result; Esc or returning to the source cancels it.

`hl.plugin.hymission.tiles_state()` and `hyprctl -j hymission-tiles-state` expose
both per-monitor `tiles` and a flat `tiles` array for bars. Each entry includes
`id`, `name`, physical `monitor`, logical geometry, `scale`, `transform`,
`activeWorkspace` and global `focused`. Use `(monitor, id)` as the tile identity;
use `activeWorkspace.selector` for a native workspace request. The
`hymission-tiles` socket2 event signals changes. `initError`, `edge_effect` and
`edge_error` report initialization or hard-clip fallback status.

Legacy config mode provides `hymission:tile_add`, `tile_resize`, `tile_remove`,
`tile_focus` and `tile_move_window`; arguments use `key=value` fields or
`left`/`right`. See the [design](docs/workspace-tiles-design.md) and
[validation record](docs/workspace-tiles-validation.md) for details.

#### Persistent desktop sidebar (stage mode)

Stage mode is separate from overview. It reserves a left band on each monitor;
the native layout resizes the actual desktop to the remaining area. Applications
keep their normal rendering scale and input coordinates. The sidebar lists only
that monitor's **inactive workspaces**. Each card preserves the windows' original
positions, relative sizes and overlap using one workspace-wide scale.
When tiles are enabled, each tile gets its own sidebar and the active workspace
also has a card so it can be dragged into Split View.
Previews draw live window surfaces and receive native frame callbacks, with a
16 ms repaint schedule. Window switches use Stage's animation for clicks, keys
and swipes; incoming and outgoing window edges remain within the owning output.
Overview transitions progressively reveal or restore the visible Stage crop and
edge gradient, including partial cards and exits to a different workspace.
There are no number/name labels or card/sidebar background fills: the real wallpaper
shows through the gaps. Card aspect ratios match the reduced desktop
after the monitor's existing reserved areas have been subtracted.

Enable it in your existing plugin configuration **after updating the plugin**:

```lua
hl.config({
    plugin = {
        hymission = {
            stage_enabled = 1,
            stage_card_min_width = 120,
            stage_card_max_width = 0, -- automatic: output width / 5
            stage_window_rounding = -1.0, -- half of decoration:rounding
            stage_window_decorations = 0,
            stage_scrolling_desktop_edge_width = 32,
            stage_scrolling_preview_edge_width = 16, -- 0 keeps hard clipping
            stage_show_empty = 0,
            stage_show_active = 0,
            stage_empty_slots = 0,
            stage_backdrop = 0,
            stage_active_glow = 0,
            stage_even_spacing = 0,
            stage_drop_follow = 0,
            stage_drag_reorder = 1,
            stage_click_hover_recenter_guard = 1,
            stage_maximize_cover_strip = 0,
        },
    },
})
```

Stage can also be toggled at runtime, including when `stage_enabled = 0`:

```lua
hl.bind("SUPER + comma", function() hl.plugin.hymission.stage_toggle() end)
hl.plugin.hymission.gesture({
    fingers = 4, direction = "horizontal", mods = "SUPER", action = "stage_toggle",
})
```

Swipe right to reveal Stage and continuously reserve space on the desktop; swipe
left to hide it. In horizontal scrolling layouts with several columns, Stage pushes the
whole tape away from the sidebar. Columns keep their pixel widths, capped at
the remaining desktop width for maximized or wider columns; the hidden part
can be scrolled into view. A workspace with a single column (stacked windows in one column
count as one), covered by a fullscreen window, or scrolling vertically, instead
reduces its sizing viewport to the remaining desktop width, so its windows are
resized to make room. Closing restores the original viewport and positions. With
multiple tiles, each receives its share of the remaining desktop width, retaining
full height.
Reversing the swipe reverses progress. Release past halfway to
commit; cancellation restores the previous state. Keyboard toggles and release
settling use `stage_transition_ms`. The runtime choice lasts until plugin reload.
Stage toggles are ignored during overview or a Stage workspace swipe. The legacy
dispatcher is `hymission:stage_toggle`; Lua also supports `dispatch("stage_toggle")`.
`hyprctl hymission-stage-state` exposes `visible` and `visibility_progress`.

| Option | Default | Behavior |
| --- | --- | --- |
| `stage_enabled` | `0` | Default Stage visibility when the plugin starts: `0` hidden, `1` visible. Keyboard/gesture changes override it until plugin reload; config reload alone keeps the current runtime state. |
| `stage_card_min_width` | `120` | Minimum card width in logical pixels. Below this limit, excess cards scroll vertically. |
| `stage_card_max_width` | `0` | `0` automatically caps card width at one fifth of each output's logical width. Positive values override the cap in logical pixels. |
| `stage_window_rounding` | `-1.0` | Window miniature corner radius in logical pixels at its displayed size. Negative values use half of `decoration:rounding`; `0` makes square corners. |
| `stage_window_decorations` | `0` | Hide compositor window decorations in miniatures; `1` includes them. Client-drawn titlebars remain part of application content. |
| `stage_scrolling_desktop_edge_width` | `32` | Native `scrolling` tiled windows progressively blur and fade inside the desktop edge facing the sidebar; follows Smartisan side changes. Width in displayed logical pixels. `0` (or negative) keeps a hard clip with no blur/fade. |
| `stage_scrolling_preview_edge_width` | `16` | Blur/fade width at each side of a scrolling workspace miniature, in displayed logical pixels. Large widths are reduced to avoid overlap. `0` (or negative) keeps hard clipping. |
| `stage_padding` | `-1` | Follow `general:gaps_out` on the outer left/top/bottom edges; the desktop-facing edge accounts for native gaps. Nonnegative values override all sidebar edges in logical pixels. |
| `stage_card_gap` | `-1` | Follow the sum of top/bottom `general:gaps_in`; nonnegative values override the vertical card gap. |
| `stage_desktop_gap` | `-1` | No additional gap beyond native spacing; nonnegative values add explicit spacing before the desktop. |
| `stage_transition_ms` | `300` | Workspace window flights; `0` disables. Shared timeline, symmetric ease-in-out translation and ease-out scale. Incoming desktop stays above departing windows. Respects `animations:enabled`. |
| `stage_smartisan_mode` | `0` | Swap sidebar and desktop sides on every ordinary workspace switch. The sidebar exits its current edge and enters from the opposite edge; the selected workspace expands while the old desktop shrinks into its matching card. Each monitor alternates independently. |
| `stage_show_empty` | `0` | Hide inactive empty workspaces; `1` keeps them as transparent empty slots and keeps the numbering contiguous: a missing numbered workspace below the highest one on the monitor is listed as a synthetic slot that creates it on click or drop. Slots remain clickable and accept drops without a hover outline. No plus card. |
| `stage_show_active` | `0` | Keep the active workspace in the sidebar instead of swapping it out for the previously active one; every workspace stays listed, including empty ones. The active card keeps live previews and is outlined with a soft glow in the `focus_selected_color` when `stage_active_glow` is `1`. Clicking the active card is a no-op. |
| `stage_empty_slots` | `0` | Always list numbered workspace slots `1..N` on each monitor, synthesizing empty cards for workspaces that do not exist yet (Hyprland destroys empty workspaces on switch). Slots are clickable and accept window drops; using one creates the workspace. Ids owned by other monitors are skipped. `0` keeps the existing behavior of listing only real workspaces. |
| `stage_backdrop` | `0` | When enabled (`1`), draw every card over the desktop region of the monitor's background and bottom layer surfaces (wallpaper and background-layer dashboards), so previews match what the desktop shows; `0` (default) keeps cards transparent. Refreshes every two seconds while visible. |
| `stage_active_glow` | `0` | Outline the active workspace card with a soft glow in the `focus_selected_color`; `0` disables the outline. Only meaningful with `stage_show_active = 1`. |
| `stage_even_spacing` | `0` | Stretch the vertical card gaps so the stack spans the full sidebar height evenly instead of clustering at the top; `0` clusters cards at the top. Only meaningful with `stage_empty_slots > 0`. |
| `stage_click_hover_recenter_guard` | `1` | After clicking a Stage card to switch workspaces, suppress hover-induced scrolling-layout recentering while moving right. The first leftward motion ends the guard. Hover focus and explicit click/keyboard focus remain available. `0` disables the guard. |
| `stage_drop_follow` | `0` | After dropping a window, stay on the current workspace; `1` follows the moved window. |
| `stage_drag_reorder` | `1` | Dragging a workspace card to another slot in its own sidebar column changes the real workspace numbers: numbers stay with the slots, the dragged workspace takes the number of the slot it is dropped on and the workspaces in between shift by one. Workspaces keep their windows and layout state; only their ids change, so `Super+N` and relative workspace navigation follow the new order. Only this monitor's (and tile column's) numbered cards take part; named workspaces never move, and dragging outside the sidebar cancels. `0` keeps the cards fixed in numeric order. |
| `stage_maximize_cover_strip` | `0` | Maximization fills the right desktop; `1` lets maximization also cover the sidebar. True fullscreen always covers the output. |
| `stage_refresh_ms` | `16` | Live preview repaint scheduling interval, clamped to `1`–`16` ms. Each repaint reads current window surfaces and sends native frame feedback; hidden sidebars stop repainting. Actual frame rate depends on output refresh, client updates and rendering load. |

Cards automatically grow or shrink within the configured bounds to fit the
available height. Scroll the sidebar if they cannot fit at minimum width.
Click a card to switch that monitor's workspace. The selected workspace leaves
the sidebar and the previously active workspace returns to it unless
`stage_show_active` keeps every workspace listed. Use the normal compositor
window-move drag (for example, your existing `SUPER + left mouse` binding) to
drop a window onto a card. Holding a drag near the top/bottom scrolls the list;
the width remains fixed during the drag. File/text drags inside applications
and window-resize gestures do not move windows between workspaces.

True fullscreen slides the sidebar out; exiting restores it. Overview and special
workspaces temporarily hide the persistent sidebar while preserving its desktop
reservation. With `stage_show_empty = 0`, a monitor without visible cards releases
the sidebar reservation. A monitor with no inactive workspace cards likewise
releases the reservation. Extremely small outputs prioritize a usable desktop
over the minimum card width, or suspend the sidebar if neither can fit.

`hyprctl hymission-stage-state` reports each monitor's computed dimensions,
workspace cards, coverage and suspension state. See
[`docs/stage_mode.md`](docs/stage_mode.md) for implementation details and the
live acceptance checklist. Disabling the mode restores native work areas;
existing `workspace_strip_*` options continue to control overview only.

#### Workspace strip behavior and geometry

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `workspace_strip_anchor` | string | `left` | Strip anchor. Supports `top`, `left`, and `right`. |
| `workspace_strip_empty_mode` | string | `existing` | Empty-workspace strip policy. `existing` only shows real workspaces; `continuous` inserts the next missing numbered workspace in each positive-id gap without expanding named-workspace spans. |
| `workspace_strip_force_show` | bool | `0` | Show the workspace strip in all overview scopes, including `forceall`. Internal thumbnail previews still suppress the strip. |
| `workspace_strip_thickness` | int | `160` | Strip thickness. |
| `workspace_strip_gap` | int | `24` | Gap between the strip and the main overview content. |
| `workspace_strip_refresh_ms` | int | `500` | Live workspace thumbnail refresh interval in milliseconds. Interaction changes refresh immediately; `0` (or a negative value) restores per-frame refresh. |

By default, the workspace strip is shown when the current overview scope displays only the
active workspace. Set `workspace_strip_force_show = 1` to also show it in other scopes,
including `forceall`, for dragging windows between workspaces. In `forceall`, clicking
a strip card does not switch workspaces; drag-and-drop remains available.
By default it only shows real workspaces plus the trailing
new-workspace card. In `continuous` mode, synthetic empty workspaces progressively
expose numbered gaps one slot at a time and render the monitor
background/wallpaper when available.

#### Bar integration

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `hide_bar_when_strip` | bool | `1` | Replace matching exclusive bars with a short self-blur / slide / scale proxy handoff while the strip is shown. |
| `hide_hyprbars_during_overview` | bool | `0` | Suppress drawing of `hyprbars` title bars while overview renders, without changing their reserved decoration space. Covers the official plugin and Omarchy's titlebars plugin, whose floating-window bars otherwise stay at the windows' real positions above the previews. This is a no-op unless one of them is loaded. The Omarchy integration turns it on. |
| `hide_hyprglass_during_overview` | bool | `1` | Suppress drawing of `hyprglass` window glass while overview renders. hyprglass sizes its glass pane from the window's own geometry, which the overview transform never reaches, so previews end up buried under full-size panes. Defaults to on because the previews are unreadable otherwise. This is a no-op unless `hyprglass` is loaded. |
| `bar_single_mission_control` | bool | `0` | Multi-workspace overview only. Keep this at `0` to preserve the bar's normal numbered workspace display. When enabled, the bar workspace list collapses to a single `Mission Control` entry and the other regular overview workspaces are renamed to an internal hidden prefix so bars can filter them out. Intended for Waybar `ignore-workspaces`. |

#### Bar handoff animation

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `hide_bar_animation` | bool | `1` | Enable the bar handoff animation. When disabled, matching bars hide/show instantly with the strip. |
| `hide_bar_animation_blur` | bool | `1` | Enable blur during the bar handoff. When disabled, the handoff keeps alpha / move / scale only. |
| `hide_bar_animation_move_multiplier` | float | `0.8` | Multiplier for how much the bar follows strip movement. Clamped to `0.0` - `2.0`. `1.0` matches full strip travel and `2.0` doubles it. |
| `hide_bar_animation_scale_divisor` | float | `1.1` | Bar scale divisor at full strip reveal. A value of `n` means the proxy scales to `1 / n` of its original size at maximum. `1.0` disables scaling. |
| `hide_bar_animation_alpha_end` | float | `0.0` | Final bar proxy alpha when the strip is fully revealed. Clamped to `0.0` - `1.0`. `0.0` fully fades out; higher values keep part of the bar visible. |

### Color customization

Color values below use Hyprland `rgba(rrggbbaa)` syntax.

#### Overview, focus, and title

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `backdrop_color` | color | `rgba(00000026)` | Full-monitor overview backdrop tint; approximately 15% black by default. Use `rgba(00000000)` for no dimming. |
| `focus_hover_color` | color | `rgba(f2f7ff8c)` | Hover focus outline color. |
| `focus_selected_color` | color | `rgba(3dc7fff2)` | Selected focus outline color. |
| `focus_title_color` | color | `rgba(ffffffff)` | Selected window title text color. |

#### Window controls and label chips

Label chips reuse the close-button background, glyph, and size settings.

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `close_button_color` | color | `rgba(29292eeb)` | Close button idle fill and label-chip background color. |
| `close_button_hover_color` | color | `rgba(f24d47f2)` | Close button hover fill color. |
| `close_button_glyph_color` | color | `rgba(fffffffa)` | Close button glyph and label-chip text color. |

#### Workspace strip colors

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `workspace_strip_background_color` | color | `rgba(0812243d)` | Strip band background color. |
| `workspace_strip_inactive_color` | color | `rgba(0d17262e)` | Inactive workspace card fill. |
| `workspace_strip_active_color` | color | `rgba(1a2e523d)` | Active workspace card fill. |
| `workspace_strip_empty_color` | color | `rgba(0f1a292e)` | Synthetic empty workspace card fill. |
| `workspace_strip_new_color` | color | `rgba(1c293b42)` | New-workspace card fill. |
| `workspace_strip_hover_tint_color` | color | `rgba(ffffff0f)` | Tint drawn over the hovered workspace thumbnail. |
| `workspace_strip_active_tint_color` | color | `rgba(5794f21a)` | Tint drawn over the active workspace thumbnail. |
| `workspace_strip_inactive_tint_color` | color | `rgba(00000000)` | Tint drawn over inactive workspace thumbnails. Defaults to transparent. |
| `workspace_strip_plus_color` | color | `rgba(f7fbffe0)` | Plus glyph color for the new-workspace card. |

### Optional Waybar Single-Entry Setup

Leave `bar_single_mission_control = 0` if you want `hyprland/workspaces` to keep showing the usual numbered workspaces.

If you explicitly want `hyprland/workspaces` to collapse to a single `Mission Control` button while multi-workspace overview is visible:

1. Set `bar_single_mission_control = 1` in `hl.config({ plugin = { hymission = { ... } } })`.
2. Add an `ignore-workspaces` rule that hides the plugin's temporary names:

```jsonc
"hyprland/workspaces": {
  "all-outputs": true,
  "disable-scroll": true,
  "on-click": "activate",
  "persistent_workspaces": {},
  "ignore-workspaces": ["^__hymission_hidden__:"]
}
```

This keeps normal workspace names untouched outside overview. While overview is open, the anchor workspace remains `Mission Control` and the other regular overview workspaces are renamed to the hidden prefix so Waybar drops them from the module.

### Debug options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `debug_logs` | bool | `0` | Enable overview debug logging (includes window titles/classes and workspace names). |
| `debug_surface_logs` | bool | `0` | Enable more verbose surface-level debug logging. |

Locking the session cancels active search, discards pending search keys and stops helper focus retries. Hymission passes keyboard events through while locked; unlocking does not restart search or replay buffered keys.

Debug output also goes to Hyprland’s logger. The separate log is `$XDG_RUNTIME_DIR/hymission-debug.log`, restricted to the current user (`0600`). File logging is skipped unless the runtime directory is private and user-owned; symbolic links, hard links and non-regular log files are rejected. There is no `/tmp` fallback. Older versions wrote `/tmp/hymission-debug.log`; existing copies may contain desktop information and should be removed by their owner.

## Development

Useful commands:

```sh
./build-cmake/hymission-layout-demo
./build-cmake/hymission-layout-demo --list-scenes
./build-cmake/hymission-layout-demo --scene forceall --engine natural --output /tmp/hymission-forceall-natural.svg
./build-cmake/hymission-layout-demo --scene forceall --engine grid --output /tmp/hymission-forceall-grid.svg
./build-cmake/hymission-layout-demo --stress 5000 --seed 1 --output /tmp/hymission-stress-worst.svg
./build-cmake/hymission-mission-layout-test
./build-cmake/hymission-overview-logic-test
hyprctl dispatch hymission:debug_current_layout
```

`hymission-layout-demo` runs the geometry solver without loading the Hyprland plugin. In SVG output, dashed rectangles are source window geometry and solid rectangles are overview targets. Built-in scenes include `forceall`, `default`, `stacked`, `right-biased`, and `workspace-rows`. It also reports gravity, heatmap balance, motion, and x/y inversion metrics; SVG output draws heat cells, the screen center, and the target-area centroid. `--stress` generates random pathological scenes and writes the worst-scoring case for solver tuning.

Project docs:

- [`docs/spec.md`](docs/spec.md): behavior and user-facing semantics
- [`docs/architecture.md`](docs/architecture.md): controller, hooks, and state-machine structure
- [`docs/research.md`](docs/research.md): layout tradeoffs and prior-art notes
- [`docs/workspace_strip_plan.md`](docs/workspace_strip_plan.md): strip-specific implementation planning
- [`docs/todo.md`](docs/todo.md): current gaps and next steps
- [`devlog/`](devlog): implementation notes for recent iterations

## Notes

- The repository includes a root [`hyprpm.toml`](hyprpm.toml) manifest, which is expected by `hyprpm`.
- For inclusion in the official `hyprland-plugins` repository, Hyprland asks plugin authors to coordinate with the repository maintainer first.

## Lua Config Mode (Hyprland 0.55+)

Since Hyprland 0.55, the default configuration format is Lua. If your setup uses `configProvider: lua` (check with `hyprctl systeminfo`), follow these notes.

### Loading order

In Lua config mode, `hyprland.conf` is **not loaded**. Your entry point is `~/.config/hypr/hyprland.lua`. The `source` directive only works for `.conf` (hyprlang) files — it will silently ignore `.lua` files.

Load hymission via `require` in your `hyprland.lua`:

```lua
-- ~/.config/hypr/hyprland.lua
require("default.hypr.omarchy")  -- or your framework's defaults
require("hypr.hymission")
```

This expects `hymission.lua` at `~/.config/hypr/hymission.lua` (create the `hypr/` directory if needed).

### Plugin must be loaded before bindings

`hl.plugin.hymission` is only available **after** the plugin binary is loaded. In Lua config mode, `hl.exec_cmd` is asynchronous, so the plugin is not yet loaded when your config file first runs.

Guard your bindings to avoid a nil error:

```lua
-- hymission.lua
hl.exec_cmd("hyprctl plugin load " .. os.getenv("HOME") .. "/.local/lib/hymission.so")

if hl.plugin and hl.plugin.hymission then
  hl.bind("SUPER + TAB", hl.plugin.hymission.toggle)
  -- ... other bindings
end
```

The plugin calls `HyprlandAPI::reloadConfig()` after loading, which re-runs all Lua files. On that second pass `hl.plugin.hymission` is available and your bindings register.

For belt-and-suspenders, also load the plugin at session start:

```lua
-- In your autostart.lua
hl.on("hyprland.start", function()
  hl.exec_cmd("hyprctl plugin load ~/.local/lib/hymission.so")
end)
```

### hl.config error handling

Invalid keys inside `hl.config({ plugin = { hymission = { ... } } })` cause a runtime error. In Lua config mode this can abort the rest of the file before bindings and gestures are registered.

The full list of valid config keys is documented in [Configuration](#configuration) above. If you encounter silent failures, check `hyprctl configerrors` and verify your config block uses the correct key names.

### Persisting binding overrides across updates

If you override default Hyprland bindings (e.g. rebinding `SUPER+TAB` to `hymission:toggle`), be aware that plugin or framework updates may overwrite the original binding file. To persist your overrides:

- In Omarchy 4: the default bindings live in Lua files under `~/.local/share/omarchy/default/hypr/bindings/`. Add a `post-update` hook in `~/.config/omarchy/hooks/post-update` to re-apply your changes after `omarchy update`.
- In other setups: prefer overriding bindings in your own Lua config files (loaded after defaults) rather than editing default files directly.

### Omarchy 4 integration example

> [!TIP]
> On Omarchy, [Install on Omarchy](#install-on-omarchy) sets all of this up for you and keeps Omarchy's own files untouched. The manual pattern below is for setups that load Hymission some other way.

Omarchy 4 uses a pure Lua config (`configProvider: lua`). Here is a tested integration pattern:

```lua
-- ~/.config/hypr/hyprland.lua (add after other requires)
require("hypr.hymission")
```

```lua
-- ~/.config/hypr/hymission.lua
-- Load plugin (async; will trigger config reload after init)
hl.exec_cmd("hyprctl plugin load ~/.local/lib/hymission.so")

-- macOS-like config
hl.config({
  plugin = {
    hymission = {
      toggle_switch_mode = 1,
      switch_toggle_auto_next = 1,
      switch_release_key = "Super_L",
      gesture_invert_vertical = 1,
    },
  },
})

-- Bindings (only register when plugin is available)
if hl.plugin and hl.plugin.hymission then
  hl.bind("SUPER + TAB", hl.plugin.hymission.toggle, { description = "Mission Control" })
  hl.bind("SUPER + SHIFT + TAB", function()
    hl.plugin.hymission.toggle("reverse")
  end, { description = "Mission Control (reverse)" })
  hl.bind("SUPER + CTRL + TAB", hl.plugin.hymission.close, { description = "Close Mission Control" })
  hl.bind("SUPER + A", function()
    hl.plugin.hymission.toggle("forceall")
  end, { description = "Mission Control (all)" })
end

-- Gesture: 3-finger swipe up opens overview
hl.gesture({
  fingers = 3,
  direction = "up",
  action = function()
    if hl.plugin and hl.plugin.hymission then
      hl.plugin.hymission.toggle("forceall")
    end
  end,
})
```

```lua
-- ~/.config/hypr/autostart.lua
hl.on("hyprland.start", function()
  hl.exec_cmd("hyprctl plugin load ~/.local/lib/hymission.so")
end)
```

The default `SUPER+TAB` binding in Omarchy's `tiling.lua` is bound to workspace switching. To override it, you can either:

1. Comment out the binding in `~/.local/share/omarchy/default/hypr/bindings/tiling.lua` and add a `post-update` hook to re-apply:

   ```bash
   #!/bin/bash
   # ~/.config/omarchy/hooks/post-update
   TILING="$HOME/.local/share/omarchy/default/hypr/bindings/tiling.lua"
   if [ -f "$TILING" ] && ! grep -q 'omarchy-hymission-override' "$TILING" 2>/dev/null; then
     sed -i '30,32s/^/-- [omarchy-hymission-override] /' "$TILING" 2>/dev/null
   fi
   ```

2. Or accept both bindings: the default workspace-switch `SUPER+TAB` stays, and you add `SUPER+A` or another key for Mission Control.

> [!NOTE]
> `hl.unbind` does not reliably remove bindings created by Omarchy's `o.bind()` wrapper during config load. The override-hook pattern above is the most reliable approach.

## Troubleshooting

### Bindings don't register after plugin load

**Symptom**: `SUPER+TAB` or other bindings don't work despite the plugin being loaded.

**Cause**: In Lua config mode, `hl.plugin.hymission` is nil when the config first runs because `hl.exec_cmd("hyprctl plugin load ...")` is asynchronous. If your binding code is not guarded, it silently fails.

**Fix**: Guard all `hl.plugin.hymission.*` calls:

```lua
if hl.plugin and hl.plugin.hymission then
  hl.bind("SUPER + TAB", hl.plugin.hymission.toggle)
end
```

The plugin triggers `reloadConfig()` after loading, which re-runs your Lua config with the plugin available.

### Gestures don't work

**Symptom**: Trackpad gestures (swipe, pinch) have no effect.

**Check**: Verify gesture registration with `hyprctl configerrors`. Also ensure the gesture is not conflicting with another gesture using the same finger count and direction (e.g. 3-finger horizontal workspace swipe and 3-finger drag).

**Fix**: If gestures conflict, disable competing features (e.g. `drag_3fg = 0` in touchpad config to free 3-finger gestures for overview).

### Plugin loads but overview shows empty

**Symptom**: Overview opens but shows no windows.

**Check**: Run `hyprctl dispatch hymission:debug_current_layout` to see a notification with the layout count and preview rectangles.

**Fix**: Verify `show_special` and `only_active_monitor` settings match your expected scope.

### Idempotent Stage integration

External edge triggers can use `hl.plugin.hymission.stage_open()` and
`stage_close()` in Lua configs (legacy: `hymission:stage_open` / `stage_close`).
Repeated requests preserve the requested state and do not restart its animation;
closing an already hidden Stage succeeds. Overview/workspace gestures still
reject state changes. These actions affect Stage globally, as `stage_toggle` does.

`hl.plugin.hymission.stage_region(monitor_name)` returns the current target
reserved strip as `{x, y, width, height, monitor, visible=true}` in global logical coordinates, including
its desktop gap and the output's full vertical extent. It updates with actual
Stage geometry and includes the boundary-to-strip gap from output reservations.
It returns nil when hidden, unavailable, covered or suspended. Target geometry
is available during the opening animation. The read-only command
`hyprctl hymission-stage-region MONITOR` returns the same rectangle as JSON or
`null`. `hymission-stage-state` exposes the explicit visible state and screens.
These are read-only queries, with no compositor reload or geometry mutation.

## AI-powered maintenance

This repository uses AI-powered automated maintenance, shared with the maintainer's other
Hyprland plugins and the [Hyprland fork](https://github.com/gfhdhytghd/Hyprland). An agent
checks new issues, pull requests and comments every two hours (replies and reviews within
about ten minutes), so your [issues](https://github.com/gfhdhytghd/hymission/issues) and
[pull requests](https://github.com/gfhdhytghd/hymission/pulls) will usually be handled or
receive a response within three hours. Human maintainers periodically review the project and
its changes to ensure code quality.

The agent may reply, review, request changes, fix reproducible bugs, merge contributor pull
requests, and push to the long-lived branches (`master`, `hyprland-master`, `omarchy-
plugin`, `omarchy-marketplace`) and keep them in sync. Before anything is merged or pushed,
the change is built and tested in a sandbox against the exact Hyprland revision each branch
targets, loaded into a private headless compositor, and reviewed independently. Larger
changes (hooks or ABI, config semantics, Hyprland pin bumps, packaging) are opened as a pull
request for the maintainer instead. Releases, tags and marketplace submissions stay manual.

If you want a human to look at something, say so in the issue or pull request; the agent
then steps back and briefs the maintainer. The pipeline is documented in
[hymission/maintenance](https://github.com/gfhdhytghd/hymission/tree/master/maintenance).
