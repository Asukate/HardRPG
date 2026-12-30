// The launcher card's tilt (src/native_launcher/tilt.h): direction, limits,
// settling, and that a Vita lying still asks for no redraws.
#include "native_launcher/tilt.h"
#include <cstdio>
#include <cstdlib>
#include <random>
using hardrpg::Tilt;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "tilt: line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
namespace {
const float dt = 1 / 60.0f;
struct Quat { float v[4]; };
Quat turn(float ax, float ay) { // small turns about the Vita's x and y axes
  Quat q{{std::sin(ax / 2), std::sin(ay / 2), 0, 0}};
  q.v[3] = std::sqrt(1 - q.v[0] * q.v[0] - q.v[1] * q.v[1]);
  return q;
}
int run(Tilt &t, Quat q, int frames) {
  int drawn = 0;
  for (int i = 0; i < frames; ++i)
    drawn += t.update(q.v, dt);
  return drawn;
}
} // namespace
int main() {
  {
    // Lying still with sensor noise (0.05 degrees): never drawn again.
    Tilt t;
    std::mt19937 random(1);
    std::normal_distribution<float> noise(0, 0.0009f);
    int drawn = 0;
    for (int i = 0; i < 60 * 60; ++i)
      drawn += t.update(turn(noise(random), noise(random)).v, dt);
    CHECK(drawn == 0);
    CHECK(t.flat());
  }
  {
    // A turn leans the card against it, never past full, then it settles
    // exactly flat (the reference follows the hand) and stops drawing.
    Tilt t;
    run(t, turn(0, 0), 10);
    CHECK(run(t, turn(0, 0.3f), 30) > 20);
    CHECK(t.x < -0.3f && t.x >= -1);
    CHECK(std::fabs(t.y) < 0.02f);
    run(t, turn(0, 0.3f), 60 * 25);
    CHECK(t.flat());
    CHECK(run(t, turn(0, 0.3f), 600) == 0);
    run(t, turn(0.3f, 0.3f), 30);
    CHECK(t.y < -0.3f);
  }
  {
    // Opposite signs of a quaternion are the same orientation.
    Tilt a, b;
    run(a, turn(0, 0), 5);
    run(b, turn(0, 0), 5);
    Quat q = turn(0.1f, -0.1f), n = q;
    for (auto &v : n.v)
      v = -v;
    run(a, q, 20);
    run(b, n, 20);
    CHECK(std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f);
    CHECK(a.x > 0 && a.y < 0);
  }
  {
    // Off (no orientation): eases back flat within a few seconds, then rests.
    Tilt t;
    run(t, turn(0, 0), 5);
    run(t, turn(0, 0.2f), 30);
    CHECK(!t.flat());
    int drawn = 0;
    for (int i = 0; i < 180; ++i)
      drawn += t.update(nullptr, dt);
    CHECK(t.flat() && drawn > 5 && drawn < 170);
    CHECK(!t.update(nullptr, dt));
  }
  std::puts("tilt: ok");
}
