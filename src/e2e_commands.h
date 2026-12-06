// Pong's e2e test hooks and state assertions. Assertions use cmd.expect so a
// state landing a frame late still passes; malformed commands fail().
#pragma once

#include "afterhours/src/plugins/e2e_testing/app.h"
#include "afterhours/src/plugins/e2e_testing/perf_commands.h"

namespace pong_e2e {
using namespace afterhours;
using namespace afterhours::testing;

static Entity *find_ball() {
  auto ball = EntityQuery().whereHasComponent<Ball>().gen_first();
  return ball.valid() ? &ball.asE() : nullptr;
}

static Entity *find_paddle(int id) {
  for (auto &ref : EntityQuery().whereHasComponent<PlayerID>().gen())
    if (ref.get().get<PlayerID>().id == id)
      return &ref.get();
  return nullptr;
}

// Moves without a swept trail (prev = pos), so no phantom collision.
static void place(Entity &e, Vector2Type pos, Vector2Type vel) {
  Transform &t = e.get<Transform>();
  t.update(pos);
  t.prev = pos;
  e.get<HasVelocity>().vel = vel;
}

static void expect_flag(PendingE2ECommand &cmd, bool GameState::*flag,
                        int want) {
  const bool v = get_singleton<GameState>().*flag;
  cmd.expect(v == (want != 0),
             cmd.name + ": is " + std::string(v ? "true" : "false"));
}

static void expect_ball_moving(PendingE2ECommand &cmd, bool want) {
  Entity *ball = find_ball();
  if (!ball) {
    cmd.fail(cmd.name + ": no ball");
    return;
  }
  const Vector2Type vel = ball->get<HasVelocity>().vel;
  const bool moving = std::abs(vel.x) > 0.01f || std::abs(vel.y) > 0.01f;
  cmd.expect(moving == want, moving ? "ball is moving" : "ball is stopped");
}

static void expect_ball_vel(PendingE2ECommand &cmd, float Vector2Type::*axis,
                            const std::string &cmp, float value) {
  Entity *ball = find_ball();
  if ((cmp != "gt" && cmp != "lt") || !ball) {
    cmd.fail(cmd.name + " needs gt|lt value");
    return;
  }
  const float vel = ball->get<HasVelocity>().vel.*axis;
  cmd.expect(cmp == "gt" ? vel > value : vel < value,
             "ball vel is " + std::to_string(vel));
}

inline void register_pong_commands(SystemManager &sm) {
  perf_commands::set_provider(
      {.get_fps = [] { return std::optional<float>(current_fps); }});
  perf_commands::register_perf_commands(sm);

  register_command(sm, "center_paddles", [](PendingE2ECommand &cmd) {
    for (int id = 0; id < 2; id++)
      if (Entity *paddle = find_paddle(id))
        place(*paddle,
              {paddle->get<Transform>().position.x, (float)GAME_H / 2.f},
              {0, 0});
    cmd.consume();
  });
  register_command<float, float, float, float>(
      sm, "teleport_ball",
      [](PendingE2ECommand &cmd, float x, float y, float vx, float vy) {
        Entity *ball = find_ball();
        if (!ball) {
          cmd.fail("teleport_ball: no ball");
          return;
        }
        place(*ball, {x, y}, {vx, vy});
        cmd.consume();
      });
  register_command<int>(sm, "assert_paused",
                        [](PendingE2ECommand &cmd, int want) {
                          expect_flag(cmd, &GameState::paused, want);
                        });
  register_command<int>(sm, "assert_game_over",
                        [](PendingE2ECommand &cmd, int want) {
                          expect_flag(cmd, &GameState::game_over, want);
                        });
  register_command<int, int>(
      sm, "assert_score", [](PendingE2ECommand &cmd, int left, int right) {
        const auto &state = get_singleton<GameState>();
        cmd.expect(state.left == left && state.right == right,
                   "score is " + std::to_string(state.left) + ":" +
                       std::to_string(state.right));
      });
  register_command(sm, "assert_ball_moving", [](PendingE2ECommand &cmd) {
    expect_ball_moving(cmd, true);
  });
  register_command(sm, "assert_ball_stopped", [](PendingE2ECommand &cmd) {
    expect_ball_moving(cmd, false);
  });
  register_command<std::string, float>(
      sm, "assert_ball_vel_x",
      [](PendingE2ECommand &cmd, std::string cmp, float value) {
        expect_ball_vel(cmd, &Vector2Type::x, cmp, value);
      });
  register_command<std::string, float>(
      sm, "assert_ball_vel_y",
      [](PendingE2ECommand &cmd, std::string cmp, float value) {
        expect_ball_vel(cmd, &Vector2Type::y, cmp, value);
      });
  register_command<int, std::string, float>(
      sm, "assert_paddle_y",
      [](PendingE2ECommand &cmd, int id, std::string cmp, float value) {
        Entity *paddle = find_paddle(id);
        if ((cmp != "lt" && cmp != "gt") || !paddle) {
          cmd.fail("assert_paddle_y needs player lt|gt value");
          return;
        }
        const float y = paddle->get<Transform>().position.y;
        cmd.expect(cmp == "lt" ? y < value : y > value,
                   "paddle y is " + std::to_string(y));
      });
}

} // namespace pong_e2e
