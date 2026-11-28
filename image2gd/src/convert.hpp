#pragma once
// Чистый алгоритм без зависимостей от GD: подбор спрайтов под картинку.
#include <vector>
#include <array>
#include <random>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <utility>

namespace i2g {

using Col = std::array<float, 3>;

struct Mask  { int id = 0; int w = 0, h = 0; float uw = 0, uh = 0; std::vector<float> a; };
struct Image { int w = 0, h = 0; std::vector<float> rgb; };
struct Params { int objects = 3000, tries = 25, colors = 32; float minPx = 2.f, maxFrac = 0.5f, rotStep = 0.f; };
struct Placed { int id; float x, y, rot, scale; int col; };
struct Output { std::vector<Placed> objs; std::vector<Col> palette; };

inline std::vector<Col> kmeans(const Image& im, int K, std::mt19937& rng) {
    int n = im.w * im.h;
    K = std::max(1, std::min(K, n));
    std::vector<Col> c(K);
    for (auto& k : c) {
        int i = rng() % n;
        k = {im.rgb[i * 3], im.rgb[i * 3 + 1], im.rgb[i * 3 + 2]};
    }
    std::vector<Col> sum(K);
    std::vector<int> cnt(K);
    for (int it = 0; it < 8; ++it) {
        sum.assign(K, Col{0, 0, 0});
        cnt.assign(K, 0);
        for (int i = 0; i < n; ++i) {
            float bd = 1e9f; int bk = 0;
            for (int k = 0; k < K; ++k) {
                float d = 0;
                for (int j = 0; j < 3; ++j) { float e = im.rgb[i * 3 + j] - c[k][j]; d += e * e; }
                if (d < bd) { bd = d; bk = k; }
            }
            for (int j = 0; j < 3; ++j) sum[bk][j] += im.rgb[i * 3 + j];
            cnt[bk]++;
        }
        for (int k = 0; k < K; ++k)
            if (cnt[k] > 0) for (int j = 0; j < 3; ++j) c[k][j] = sum[k][j] / cnt[k];
    }
    return c;
}

struct Cand { int m; float x, y, s, rot; };

struct Solver {
    const Image& t;
    const std::vector<Mask>& masks;
    std::vector<Col> pal;
    float upp;
    int W, H;
    std::vector<float> cv;
    std::vector<std::pair<int, float>> px;

    Solver(const Image& t_, const std::vector<Mask>& m_, std::vector<Col> p_, float u_)
        : t(t_), masks(m_), pal(std::move(p_)), upp(u_), W(t_.w), H(t_.h) {
        int n = W * H;
        Col avg{0, 0, 0};
        for (int i = 0; i < n; ++i) for (int k = 0; k < 3; ++k) avg[k] += t.rgb[i * 3 + k];
        for (int k = 0; k < 3; ++k) avg[k] /= n;
        cv.resize(n * 3);
        for (int i = 0; i < n; ++i) for (int k = 0; k < 3; ++k) cv[i * 3 + k] = avg[k];
    }

    // Возвращает выигрыш (уменьшение ошибки). Пиксели кандидата остаются в px.
    float eval(const Cand& c, int& ci) {
        const Mask& M = masks[c.m];
        float pw = M.uw * c.s / upp, ph = M.uh * c.s / upp;
        float R = 0.5f * std::sqrt(pw * pw + ph * ph);
        int x0 = std::max(0, (int)std::floor(c.x - R)), x1 = std::min(W, (int)std::ceil(c.x + R));
        int y0 = std::max(0, (int)std::floor(c.y - R)), y1 = std::min(H, (int)std::ceil(c.y + R));
        if (x1 <= x0 || y1 <= y0 || pw < 0.5f || ph < 0.5f) return -1e9f;
        float rad = c.rot * 0.0174532925f, cs = std::cos(rad), sn = std::sin(rad);
        px.clear();
        float sa2 = 0, num[3] = {0, 0, 0};
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                float dx = x + 0.5f - c.x, dy = y + 0.5f - c.y;
                float lx = dx * cs + dy * sn, ly = -dx * sn + dy * cs;
                float u = lx / pw + 0.5f, v = ly / ph + 0.5f;
                if (u < 0 || u >= 1 || v < 0 || v >= 1) continue;
                float a = M.a[(int)(v * M.h) * M.w + (int)(u * M.w)];
                if (a < 0.05f) continue;
                int i = y * W + x;
                px.emplace_back(i, a);
                sa2 += a * a;
                for (int k = 0; k < 3; ++k) num[k] += a * (t.rgb[i * 3 + k] - cv[i * 3 + k] * (1 - a));
            }
        }
        if (px.size() < 2 || sa2 < 0.5f) return -1e9f;
        float col[3];
        for (int k = 0; k < 3; ++k) col[k] = std::clamp(num[k] / sa2, 0.f, 1.f);
        float bd = 1e9f; ci = 0;
        for (int p = 0; p < (int)pal.size(); ++p) {
            float d = 0;
            for (int k = 0; k < 3; ++k) { float e = pal[p][k] - col[k]; d += e * e; }
            if (d < bd) { bd = d; ci = p; }
        }
        const Col& pc = pal[ci];
        float gain = 0;
        for (auto& pr : px) {
            int i = pr.first; float a = pr.second;
            for (int k = 0; k < 3; ++k) {
                float cc = cv[i * 3 + k], tt = t.rgb[i * 3 + k];
                float nn = cc * (1 - a) + pc[k] * a;
                gain += (cc - tt) * (cc - tt) - (nn - tt) * (nn - tt);
            }
        }
        return gain;
    }

    void apply(int ci) {
        for (auto& pr : px) {
            int i = pr.first; float a = pr.second;
            for (int k = 0; k < 3; ++k) cv[i * 3 + k] = cv[i * 3 + k] * (1 - a) + pal[ci][k] * a;
        }
    }
};

// Координаты результата — в пикселях уменьшенной картинки (y вниз).
inline Output run(const Image& target, const std::vector<Mask>& masks, const Params& p,
                  float upp, std::atomic<bool>& cancel, std::atomic<int>& progress) {
    Output out;
    if (masks.empty() || target.w < 1 || target.h < 1) return out;
    std::mt19937 rng(12345);
    Solver S(target, masks, kmeans(target, p.colors, rng), upp);
    out.palette = S.pal;
    const int W = target.w, H = target.h;
    const float minD = std::max(1.f, p.minPx);
    const float maxD = std::max(minD + 1.f, p.maxFrac * W);
    auto rnd = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    int nrot = p.rotStep > 0 ? std::max(1, (int)(360.f / p.rotStep)) : 0;
    auto toScale = [&](int m, float d) {
        const Mask& M = masks[m];
        return d * upp / std::max(M.uw, M.uh);
    };

    for (int step = 0; step < p.objects && !cancel; ++step) {
        progress = step;
        float f = 1.f - (float)step / p.objects;
        float hiD = minD + (maxD - minD) * f * f;
        Cand best{}; float bestG = -1e9f; int bestCi = 0;
        for (int t = 0; t < p.tries; ++t) {
            Cand c;
            c.m = rng() % masks.size();
            c.x = rnd(0, (float)W); c.y = rnd(0, (float)H);
            float d = std::exp(rnd(std::log(minD), std::log(hiD + 0.01f)));
            c.s = toScale(c.m, d);
            c.rot = nrot ? p.rotStep * (float)(rng() % nrot) : rnd(0, 360);
            int ci; float g = S.eval(c, ci);
            if (g > bestG) { bestG = g; best = c; bestCi = ci; }
        }
        if (bestG <= 0) continue;
        for (int it = 0; it < 12; ++it) {
            Cand m = best;
            m.x += rnd(-2, 2); m.y += rnd(-2, 2);
            m.s *= rnd(0.85f, 1.15f);
            if (nrot) {
                if (rnd(0, 1) < 0.3f)
                    m.rot = std::fmod(m.rot + ((rng() & 1) ? p.rotStep : -p.rotStep) + 360.f, 360.f);
            } else m.rot += rnd(-15, 15);
            int ci; float g = S.eval(m, ci);
            if (g > bestG) { bestG = g; best = m; bestCi = ci; }
        }
        int ci; S.eval(best, ci); S.apply(ci);
        out.objs.push_back({masks[best.m].id, best.x, best.y, best.rot, best.s, ci});
    }
    progress = p.objects;
    return out;
}

} // namespace i2g
