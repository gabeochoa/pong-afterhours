# afterhours gaps

Library gaps found while keeping pong-afterhours a minimal example of modern
afterhours (`src/main.cpp` is 433 lines, `src/e2e_commands.h` is 131 lines,
no vendored code of its own).

Bar for adding any item: would three or more games use it. Do not absorb
game rules (collision, scoring, win condition, pause semantics, serve
rules). Those are the game itself, not scaffolding, and absorbing them would
leave the example with nothing to teach.

## Done (on afterhours `main`)

- **Installable plugins & stages**: `PluginContext` + `Stage` (`PreUpdate` /
  `Update` / `PreRender` / `Render` / `OverlayRender`) + system groups
  (`set_group_enabled`). `InputPlugin::from_enum(...)` and
  `WindowManagerPlugin` replace manual singleton + system registration.
- **Enum-keyed input & helpers**: `std::map<Enum, ValidInputs>` directly,
  plus `input::is_pressed(Enum)` / `input::is_held(Enum)`.
- **Free singleton helper**: `afterhours::get_singleton<T>()`.
- **Typed E2E commands**: `testing::register_command<Args...>(sm, name, fn)`
  parses args and fails with usage/parse errors automatically;
  `PendingE2ECommand::expect(ok, mismatch)` handles retry-until-match.
- **One-call E2E setup**: `testing::E2EApp::create(...)` / `attach(...)`,
  `E2EApp::set_seed(s)`, `hold_key` / `release_key` builtins, and
  `perf_commands` (`expect_fps_above`).
- **E2E key routing in `graphics`**: `graphics::is_key_pressed(keys::...)`
  routes through `test_input` automatically under
  `AFTER_HOURS_ENABLE_E2E_TESTING`.
- **Letterboxed present**: `present_render_texture()` (`plugins/present.h`)
  blits the engine render texture with `window_manager::content_viewport`
  and handles the per-backend vertical flip.
- **Headless GL + audio in `graphics::init(Config)`**: `DisplayMode::Headless`
  runs offscreen `HeadlessGL` with a HiDPI render texture and real PNG
  screenshots; `cfg.audio = true` owns audio device init/shutdown.
- **Display-scaled fonts & bundled default**: `load_font_at_display_size`
  and `get_default_font()` (bundled Roboto Regular).
- **Text layout & palette**: `draw_text_centered`, `draw_text_right_aligned`,
  `draw_text_with_shadow`, and `afterhours::colors::*`.
- **Synth beep & crash handler**: `synth::beep(freq, seconds)` and
  `crash::install_handler()`.
- **Rect & FPS helpers**: `rect::bounding(a, b)`, `rect::overlaps`,
  `rect::center`, and `FrameRateStats`.

## Open

### Unify `graphics::run()` with `graphics::init(Config)` + letterbox present

`afterhours` currently splits app startup across two paths:

- `graphics::run(RunConfig)` (which `E2EApp::attach` wraps) owns the main
  loop and `step_dt`, but in `DisplayMode::Headless` it does not create a
  `HeadlessGL` context or render texture, and it does not present a canvas
  letterboxed.
- `graphics::init(Config)` creates `RaylibWindowed` or `RaylibHeadless`
  with a HiDPI render texture and audio, but forces every game to hand-write
  the `while` loop, `dt` clamping, `begin_frame`/`end_frame`,
  `e2e->tick`/`post_render`, and the windowed `present_render_texture()`
  block (~45 lines in `pong`'s `main()`).

Unifying `graphics::run()` on top of `graphics::init(Config)` (with optional
automatic `present_render_texture()` when not headless) would let
`E2EApp::attach` work seamlessly with headless screenshots and cut `main()`
roughly in half across every game.

### Per-player `input::is_held(Action, GamepadID)` / `input::is_pressed(Action, GamepadID)`

`ImpulseBall` shrank to a single `input::is_pressed(InputAction::Launch)`
call, while `ImpulsePaddle` is still 35 lines of boilerplate: fetching
`PossibleInputCollector`, casting `InputAction` to `int`, looping
`inpc.inputs()`, and filtering `actions_done.id != playerID.id &&
actions_done.medium != DeviceMedium::Keyboard`.

A player-scoped overload — `input::is_held(Action, GamepadID)` (and/or
`input::axis(neg_action, pos_action, GamepadID)`) that accepts matching
gamepad id or keyboard — would reduce `ImpulsePaddle` to ~8 lines and help
every local-multiplayer game.

### Working `graphics::get_fps()` under `RaylibHeadless` (and default `perf_commands` provider)

Under `RaylibHeadless`, `raylib::InitWindow` is never called, so
`graphics::get_fps()` returns `0`. Pong has to maintain its own
`FrameRateStats`, `std::chrono::steady_clock`, `wall_dt`, and `current_fps`
global plus `perf_commands::set_provider(...)` just so the FPS HUD and
`expect_fps_above` work headless.

If `graphics` updates an internal `FrameRateStats` in `end_frame()` (falling
back to `1 / wall_dt` before the first window closes) and `perf_commands`
defaults to `graphics::get_fps()`, every game gets working FPS in both
windowed and headless runs with zero timing boilerplate.

### `E2EApp::tick()` should clean up consumed `PendingE2ECommand` entities

`E2EApp::tick()` runs `CleanupE2ECommands`, which sets `e.cleanup = true`,
but never calls `EntityHelper::cleanup()`. Any host that calls
`systems.tick_all()` instead of `systems.run()` leaves consumed command
entities alive into the next frame, causing `HandleNamedCommand` to emit
false-positive shadowed-command warnings. Cleaning up inside `E2EApp::tick()`
(or `CleanupE2ECommands`) prevents that footgun.

### `GamepadAxisWithDir::axis` vs `gamepad_axes::*` type mismatch

`gamepad_axes::LEFT_Y` is `constexpr int`, while `GamepadAxisWithDir::axis`
is `raylib::GamepadAxis` on raylib, forcing a `static_cast<input::GamepadAxis>`
in every gamepad mapping. Making `GamepadAxisWithDir::axis` an `int` (or
typing `gamepad_axes::*` as `input::GamepadAxis`) removes the cast.

### RAII `OwnedSound` (matching `OwnedTexture` / `RenderTarget`)

`graphics::init(Config{.audio = true})` now owns audio device teardown, and
textures/render targets have RAII wrappers, but `SoundType` still requires
manual `UnloadSound(...)` before `graphics::shutdown()`. An `OwnedSound`
wrapper (or letting `SoundLibrary` register `synth::beep` waves directly)
would eliminate manual sound teardown.

### Upstream `-Wshadow` warning in `src/plugins/animation/track.h`

`Track::on_step(float step, ...)` at `track.h:219` shadows member
`Step step{}` at `track.h:382`, requiring consumers compiling with
`-Wshadow -Werror` to include afterhours via `-isystem`.

### Standard `Transform` / `HasVelocity`

Shared components. Must keep `prev` (swept collision uses it). Wait for a
second consumer.

## Explicitly not gaps

Collision response, scoring, win condition, pause semantics, serve rules.
If the library absorbs them, pong stops being an example of how to use
afterhours and becomes configuration for pong-in-a-box.
