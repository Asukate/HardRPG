#pragma once
#include <algorithm>
#include <cmath>

namespace hardrpg {
// The 3D tilt of the selected card: from the Vita's orientation to how far
// the card leans, -1..1 on each axis. No Vita calls here, so it can be tested.
//
// The orientation (the system's fused gyroscope and accelerometer) is
// compared with a reference that slowly follows it, so the card settles flat
// however the Vita is held. The card turns against the tilt: it keeps facing
// the player.
class Tilt {
public:
  static constexpr float maxAngle = 0.21f;      // 12 degrees is a full tilt
  static constexpr float followSeconds = 2.5f;  // how fast the reference follows the hand
  static constexpr float smoothSeconds = 0.2f;  // heavy smoothing
  // A Vita lying still still reports tiny turns. From rest the tilt must pass
  // wake to move, and it rests again after staying within settle for
  // restSeconds, so a still screen is not redrawn. Both are well under a
  // pixel on screen.
  static constexpr float wake = 0.02f, settle = 0.01f, restSeconds = 0.4f;

  float x = 0, y = 0; // what to draw with

  // q: the orientation (x, y, z, w), or null when the effect is not on
  // screen or the sensor has nothing yet: the card then eases back flat.
  // True when the screen must be drawn again.
  bool update(const float *q, float dt) {
    float toX = 0, toY = 0;
    if (q) {
      if (!haveRef) {
        std::copy(q, q + 4, ref);
        haveRef = true;
      }
      const float *a = ref, *b = q;
      // conj(ref) * now: the turn since the reference, in the Vita's axes.
      float rx = a[3] * b[0] - a[0] * b[3] - a[1] * b[2] + a[2] * b[1];
      float ry = a[3] * b[1] - a[1] * b[3] - a[2] * b[0] + a[0] * b[2];
      float rw = a[3] * b[3] + a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
      float sign = rw < 0 ? -1.0f : 1.0f;
      toX = -clamp(2 * ry * sign / maxAngle); // a side toward or away
      toY = -clamp(2 * rx * sign / maxAngle); // the top toward or away
      float follow = 1 - std::exp(-dt / followSeconds), len = 0;
      for (int i = 0; i < 4; ++i) {
        ref[i] += (b[i] * sign - ref[i]) * follow;
        len += ref[i] * ref[i];
      }
      len = std::sqrt(len);
      for (int i = 0; i < 4 && len > 0; ++i)
        ref[i] /= len;
    } else
      haveRef = false;
    float k = 1 - std::exp(-dt / smoothSeconds);
    smoothX += (toX - smoothX) * k;
    smoothY += (toY - smoothY) * k;
    if (resting) {
      if (far(smoothX, x, wake) || far(smoothY, y, wake)) {
        resting = false;
        quiet = 0;
        markX = smoothX, markY = smoothY;
      } else
        return false;
    } else if (far(smoothX, markX, settle) || far(smoothY, markY, settle)) {
      markX = smoothX, markY = smoothY;
      quiet = 0;
    } else if ((quiet += dt) >= restSeconds) {
      resting = true;
      // Nearly flat rests exactly flat, where text is drawn at its sharpest.
      bool flat = std::fabs(smoothX) < wake && std::fabs(smoothY) < wake;
      return show(flat ? 0 : smoothX, flat ? 0 : smoothY);
    }
    return show(smoothX, smoothY);
  }
  // Flat at once, without a redraw (another screen is shown).
  void reset() { *this = Tilt{}; }
  bool flat() const { return resting && x == 0 && y == 0; }

private:
  float ref[4] = {0, 0, 0, 1};
  bool haveRef = false, resting = true;
  float smoothX = 0, smoothY = 0, markX = 0, markY = 0, quiet = 0;
  static float clamp(float v) { return std::max(-1.0f, std::min(1.0f, v)); }
  static bool far(float a, float b, float by) { return std::fabs(a - b) > by; }
  bool show(float nx, float ny) {
    bool changed = nx != x || ny != y;
    x = nx, y = ny;
    return changed;
  }
};
} // namespace hardrpg
