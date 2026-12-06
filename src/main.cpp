#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <string>

// Routes input polling through the e2e injector; without it injected input
// never reaches gameplay.
#define AFTER_HOURS_ENABLE_E2E_TESTING
#include "afterhours/ah.h"
#include "afterhours/src/crash_handler.h"
#include "afterhours/src/drawing_helpers.h"
#include "afterhours/src/font_helper.h"
#include "afterhours/src/frame_rate_stats.h"
#include "afterhours/src/graphics.h"
#include "afterhours/src/plugin.h"
#include "afterhours/src/plugins/audio_helpers.h"
#include "afterhours/src/plugins/input_system.h"
#include "afterhours/src/plugins/present.h"
#include "afterhours/src/plugins/window_manager.h"
#include "afterhours/src/random_engine.h"

using namespace afterhours;

constexpr int WIN_SCORE = 5;
constexpr float BALL_SPEED = 500.f;
// Paddle hits cap the rebound angle at 60° from horizontal: |vy| <= sin(60°)
// leaves |vx| = sqrt(1 - vy²) >= 0.5, so the ball can never go purely
// vertical (where vx = 0) and get stuck bouncing between the walls.
constexpr float kMaxBallVelY = 0.866f;
constexpr float PADDLE_SPEED = 450.f;
constexpr int GAME_W = 1280;
constexpr int GAME_H = 720;
constexpr Vector2Type kCenter{GAME_W / 2.f, GAME_H / 2.f};
constexpr char FONT_PATH[] =
    "resources/fonts/AtkinsonHyperlegible-Regular.ttf";

struct GameState : BaseComponent {
  int left = 0;
  int right = 0;
  bool game_over = false;
  bool paused = true;
};

// The custom font, or afterhours's bundled default font when it fails to load.
static Font game_font{};

static SoundType hit_sound{};
static SoundType score_sound{};
static FrameRateStats fps_stats(0.25f);
static float current_fps = 0.f;

struct RenderScore : System<GameState> {
  virtual void for_each_with(const Entity &, const GameState &state,
                             const float) const override {
    draw_text_centered(
        game_font,
        (std::to_string(state.left) + " : " + std::to_string(state.right))
            .c_str(),
        GAME_W / 2, 10, 30, colors::RAYWHITE);
    if (state.game_over) {
      draw_text_centered(
          game_font,
          ((state.left > state.right ? "P1" : "P2") +
           std::string(" WINS - R to play again"))
              .c_str(),
          GAME_W / 2, GAME_H / 2 - 40, 30, colors::RAYWHITE);
    }
  }
};

enum class InputAction { P1Up, P1Down, P2Up, P2Down, Launch };

std::map<InputAction, input::ValidInputs> get_mapping() {
  const auto stick = [](int dir) {
    return input::GamepadAxisWithDir{
        .axis = static_cast<input::GamepadAxis>(gamepad_axes::LEFT_Y),
        .dir = dir};
  };
  return {
      {InputAction::P1Up,
       {keys::UP, stick(-1), gamepad_buttons::LEFT_FACE_UP}},
      {InputAction::P1Down,
       {keys::DOWN, stick(1), gamepad_buttons::LEFT_FACE_DOWN}},
      {InputAction::P2Up, {keys::W, stick(-1), gamepad_buttons::LEFT_FACE_UP}},
      {InputAction::P2Down,
       {keys::S, stick(1), gamepad_buttons::LEFT_FACE_DOWN}},
      {InputAction::Launch,
       {keys::SPACE, gamepad_buttons::RIGHT_FACE_UP,
        gamepad_buttons::RIGHT_FACE_DOWN, gamepad_buttons::RIGHT_FACE_LEFT,
        gamepad_buttons::RIGHT_FACE_RIGHT}},
  };
}

struct Transform : BaseComponent {
  Vector2Type position;
  Vector2Type size;
  Vector2Type prev;

  void update(const Vector2Type &v) {
    prev = position;
    position = v;
  }
  Transform(Vector2Type pos, Vector2Type sz)
      : position(pos), size(sz), prev(pos) {}
  RectangleType rect() const {
    return RectangleType{position.x, position.y, size.x, size.y};
  }
  RectangleType prev_rect() const {
    return RectangleType{prev.x, prev.y, size.x, size.y};
  }
};

struct HasVelocity : BaseComponent {
  Vector2Type vel{};
};

struct PlayerID : BaseComponent {
  input::GamepadID id;
  PlayerID(input::GamepadID i) : id(i) {}
};

struct Ball : BaseComponent {};

struct ImpulseBall : System<HasVelocity, Ball> {
  // Any player may serve: there is no serve ownership in pong, so Launch
  // deliberately ignores the action's player id (unlike ImpulsePaddle).
  virtual void for_each_with(Entity &, HasVelocity &vel, Ball &,
                             const float) override {
    if (input::is_pressed(InputAction::Launch) &&
        std::abs(vel.vel.x) < 1e-6f && std::abs(vel.vel.y) < 1e-6f) {
      float angle =
          (float)RandomEngine::get().get_int(-35, 35) * (3.14159265f / 180.f);
      float dir = RandomEngine::get().get_bool() ? 1.f : -1.f;
      vel.vel.x = dir * cosf(angle);
      vel.vel.y = sinf(angle);
    }
  }
};

struct MovePaddle : System<Transform, HasVelocity, PlayerID> {
  virtual void for_each_with(Entity &, Transform &transform, HasVelocity &vel,
                             PlayerID &, const float dt) override {
    Vector2Type p = transform.position;
    p.y = std::clamp(p.y + vel.vel.y * PADDLE_SPEED * dt, 0.f,
                     (float)GAME_H - transform.size.y);
    transform.update(p);
  }
};

struct MoveBall : System<Transform, HasVelocity, Ball> {
  virtual void for_each_with(Entity &, Transform &transform, HasVelocity &vel,
                             Ball &, const float dt) override {
    Vector2Type p = transform.position;
    p.x += vel.vel.x * BALL_SPEED * dt;
    p.y += vel.vel.y * BALL_SPEED * dt;

    if (p.y < 0 || p.y + transform.size.y > GAME_H) {
      vel.vel.y *= -1;
      if (p.y < 0)
        p.y = -p.y;
      else
        p.y = 2 * (GAME_H - transform.size.y) - p.y;
    }

    if (p.x + transform.size.x < 0 || p.x > GAME_W) {
      afterhours::PlaySound(score_sound);
      GameState &state = get_singleton<GameState>();
      if (p.x + transform.size.x < 0)
        state.right++;
      else
        state.left++;
      state.game_over = state.left >= WIN_SCORE || state.right >= WIN_SCORE;
      p = kCenter;
      vel.vel = {0, 0};
    }

    transform.update(p);
  }
};

struct ImpulsePaddle : System<HasVelocity, PlayerID> {
  input::PossibleInputCollector inpc;

  void once(const float) override { inpc = input::get_input_collector(); }

  virtual void for_each_with(Entity &, HasVelocity &vel, PlayerID &playerID,
                             const float) override {
    if (!inpc.has_value()) {
      vel.vel.y = 0.f;
      return;
    }

    bool up = false;
    bool down = false;

    int up_action = static_cast<int>(playerID.id == 0 ? InputAction::P1Up
                                                      : InputAction::P2Up);
    int down_action = static_cast<int>(playerID.id == 0
                                           ? InputAction::P1Down
                                           : InputAction::P2Down);

    for (auto &actions_done : inpc.inputs()) {
      // Keyboard input arrives once per pad id, so accept any keyboard input
      // for this paddle's action; gamepad input must match its pad id.
      if (actions_done.id != playerID.id &&
          actions_done.medium != input::DeviceMedium::Keyboard)
        continue;
      if (actions_done.action == up_action)
        up = true;
      else if (actions_done.action == down_action)
        down = true;
    }

    vel.vel.y = static_cast<float>(down) - static_cast<float>(up);
  }
};

struct Collide : System<Transform, HasVelocity, Ball> {
  RefEntities colliders;

  void once(const float) override {
    colliders = EntityQuery().whereHasComponent<PlayerID>().gen();
  }

  virtual void for_each_with(Entity &, Transform &transform,
                             HasVelocity &hasVel, Ball &,
                             const float) override {
    const auto swept = rect::bounding(transform.rect(), transform.prev_rect());

    for (auto &ref : colliders) {
      Entity &other_e = ref.get();
      const Transform &other = other_e.get<Transform>();
      if (!rect::overlaps(swept, other.rect()))
        continue;

      const auto c = rect::center(transform.rect());
      const auto oc = rect::center(other.rect());
      const Vector2Type d{c.x - oc.x, c.y - oc.y};
      bool approaching =
          (hasVel.vel.x > 0 && d.x < 0) || (hasVel.vel.x < 0 && d.x > 0);
      if (!approaching)
        continue;

      hasVel.vel.x *= -1.f;

      const float offset = d.y / (other.size.y / 2.f);
      const float paddle_vy = other_e.get<HasVelocity>().vel.y;
      hasVel.vel.y = std::clamp(offset + paddle_vy * 0.2f, -kMaxBallVelY,
                                kMaxBallVelY);
      float dir = hasVel.vel.x > 0 ? 1.f : -1.f;
      hasVel.vel.x =
          dir * sqrtf(std::max(0.f, 1.f - hasVel.vel.y * hasVel.vel.y));

      Vector2Type p = transform.position;
      p.x = hasVel.vel.x > 0 ? other.position.x + other.size.x
                             : other.position.x - transform.size.x;
      transform.update(p);
      afterhours::PlaySound(hit_sound);
      break;
    }
  }
};

struct RenderEntities : System<Transform, HasColor> {
  virtual void for_each_with(const Entity &, const Transform &transform,
                             const HasColor &color,
                             const float) const override {
    draw_rectangle(transform.rect(), color.color());
  }
};

void make_paddle(input::GamepadID id) {
  auto &entity = EntityHelper::createEntity();

  Vector2Type position = {.x = id == 0 ? 150.f : (float)GAME_W - 180.f,
                          .y = (float)GAME_H / 2.f};

  entity.addComponent<PlayerID>(id);
  entity.addComponent<Transform>(position, Vector2Type{30.f, 150.f});
  entity.addComponent<HasVelocity>();
  entity.addComponent<HasColor>(colors::RAYWHITE);
}

Entity &make_ball() {
  auto &entity = EntityHelper::createEntity();

  entity.addComponent<Transform>(kCenter, Vector2Type{30.f, 30.f});
  entity.addComponent<HasVelocity>();
  entity.addComponent<HasColor>(colors::YELLOW);
  entity.addComponent<Ball>();
  return entity;
}

// Pong's e2e commands; included here because they inspect the game types.
#include "e2e_commands.h"

int main(int argc, char *argv[]) {
  crash::install_handler();

  auto e2e = testing::E2EApp::create(
      argc, argv, pong_e2e::register_pong_commands, "tests/e2e/screenshots");
  if (testing::should_run_e2e(argc, argv) && !e2e)
    return 1;
  // Seeded so the serve angles, and so the rally scripts, repeat exactly.
  if (e2e)
    e2e->set_seed(0xE2E);

  graphics::Config cfg;
  cfg.display =
      e2e ? e2e->args.display_mode() : graphics::DisplayMode::Windowed;
  cfg.width = GAME_W;
  cfg.height = GAME_H;
  cfg.title = "pong-afterhours";
  cfg.target_fps = 200;
  cfg.config_flags = graphics::FLAG_VSYNC_HINT;
  cfg.hidpi = true;
  cfg.audio = true;

  if (!graphics::init(cfg))
    return 1;
  if (!graphics::is_headless())
    graphics::set_exit_key(0);

  hit_sound = synth::beep(330.f, 0.09f);
  score_sound = synth::beep(660.f, 0.16f);

  game_font = load_font_at_display_size(FONT_PATH, 32);
  if (!font_is_usable(game_font))
    game_font = get_default_font();

  SystemManager systems;
  PluginContext ctx(systems);
  ctx.use(InputPlugin::from_enum(get_mapping()))
      .use(WindowManagerPlugin{.target_fps = cfg.target_fps});
  GameState &state = ctx.ensure_singleton<GameState>();

  make_paddle(0);
  make_paddle(1);
  Entity &ball = make_ball();
  EntityHelper::merge_entity_arrays();

  systems.register_system(Stage::Update, std::make_unique<ImpulseBall>(),
                          "gameplay");
  systems.register_system(Stage::Update, std::make_unique<ImpulsePaddle>(),
                          "gameplay");
  systems.register_system(Stage::Update, std::make_unique<MovePaddle>(),
                          "gameplay");
  systems.register_system(Stage::Update, std::make_unique<MoveBall>(),
                          "gameplay");
  systems.register_system(Stage::Update, std::make_unique<Collide>(),
                          "gameplay");

  systems.register_system(
      Stage::PreRender,
      [](float) { graphics::clear_background(colors::DARKGRAY); });
  systems.register_system(Stage::Render, std::make_unique<RenderScore>());
  systems.register_system(Stage::Render, std::make_unique<RenderEntities>());
  systems.register_system(
      Stage::Render, std::make_unique<input::RenderConnectedGamepads>());
  systems.register_system(Stage::OverlayRender, [](float) {
    const std::string fps =
        std::to_string(static_cast<int>(current_fps)) + " FPS";
    draw_text_right_aligned(game_font, fps.c_str(), GAME_W - 10, 0, 20,
                            colors::GREEN);
  });
  systems.register_system(Stage::OverlayRender, [&](float) {
    if (!state.paused)
      return;
    const char *text = state.left == 0 && state.right == 0
                           ? "PONG - P to play"
                           : "PAUSED - P to resume";
    const float w = measure_text(game_font, text, 30, 1.f).x;
    draw_text_with_shadow(game_font, text, GAME_W / 2.f - w * 0.5f,
                          GAME_H / 2.f - 20, 30, colors::RAYWHITE,
                          colors::BLACK);
  });

  auto last_frame = std::chrono::steady_clock::now();
  while ((graphics::is_headless() || !graphics::window_should_close()) &&
         (!e2e || !e2e->finished())) {
    const auto now = std::chrono::steady_clock::now();
    const float wall_dt =
        std::chrono::duration<float>(now - last_frame).count();
    last_frame = now;
    if (fps_stats.add(wall_dt))
      current_fps = fps_stats.fps();
    else if (!fps_stats.ready() && wall_dt > 0.f)
      current_fps = 1.f / wall_dt;

    const float dt =
        e2e ? (1.f / 60.f) : std::min(graphics::get_delta_time(), 1.f / 30.f);

    if (e2e)
      e2e->tick(dt);

    if (graphics::is_key_pressed(keys::R)) {
      state.left = state.right = 0;
      state.game_over = false;
      state.paused = false;
      ball.get<Transform>().update(kCenter);
      ball.get<HasVelocity>().vel = {0, 0};
    }
    if ((graphics::is_key_pressed(keys::P) ||
         graphics::is_key_pressed(keys::ESCAPE)) &&
        !state.game_over)
      state.paused = !state.paused;

    systems.set_group_enabled("gameplay", !state.paused && !state.game_over);
    systems.tick_all(EntityHelper::get_entities_for_mod(), dt);
    EntityHelper::cleanup();

    graphics::begin_frame();
    systems.render_all(dt);
    graphics::end_frame();

    if (e2e)
      e2e->post_render(graphics::get_render_texture());

    if (!graphics::is_headless()) {
      graphics::begin_drawing();
      graphics::clear_background(colors::BLACK);
      present_render_texture();
      graphics::end_drawing();
    }
  }

  afterhours::UnloadSound(hit_sound);
  afterhours::UnloadSound(score_sound);
  const int exit_code = e2e ? e2e->finish() : 0;
  graphics::shutdown();
  return exit_code;
}
