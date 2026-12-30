// Cuts a textured triangle to a rectangle of its picture, for pictures kept as
// several textures. Vertices are x, y, u, v with u and v in picture pixels.
#pragma once
#include <vector>

namespace triangle_clip {

inline void append(const float *tri, float u0, float v0, float u1, float v1, std::vector<float> &out) {
    float a[2][9 * 4];
    int n = 3, cur = 0;
    for (int i = 0; i < 12; ++i) a[0][i] = tri[i];
    const float edge[4] = {u0, u1, v0, v1};
    for (int e = 0; e < 4 && n >= 3; ++e) {
        const int c = e < 2 ? 2 : 3;
        const float sign = (e & 1) ? -1.f : 1.f;
        const float *in = a[cur];
        float *to = a[cur ^ 1];
        int m = 0;
        for (int i = 0; i < n; ++i) {
            const float *p = in + i * 4, *q = in + ((i + 1) % n) * 4;
            const float dp = (p[c] - edge[e]) * sign, dq = (q[c] - edge[e]) * sign;
            if (dp >= 0) { for (int k = 0; k < 4; ++k) to[m * 4 + k] = p[k]; ++m; }
            if ((dp > 0 && dq < 0) || (dp < 0 && dq > 0)) {
                const float *f = dp > 0 ? p : q, *g = dp > 0 ? q : p;
                const float t = (edge[e] - f[c]) / (g[c] - f[c]);
                for (int k = 0; k < 4; ++k) to[m * 4 + k] = f[k] + (g[k] - f[k]) * t;
                to[m * 4 + c] = edge[e];
                ++m;
            }
        }
        n = m;
        cur ^= 1;
    }
    const float *p = a[cur];
    for (int i = 1; i + 1 < n; ++i) {
        out.insert(out.end(), p, p + 4);
        out.insert(out.end(), p + i * 4, p + i * 4 + 8);
    }
}

} // namespace triangle_clip
