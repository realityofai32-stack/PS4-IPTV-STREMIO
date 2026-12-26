// gen <out dir> <scene>: blinds, roller shutters, louvres and fences at 48 pictures/s (the truth between two 24 fps
// pictures), with new film grain in every picture, sampled 3 x 3 a pixel from an exact movement. The scene's name says
// what is in it: blinds|roll|vert|fence|persp|soft  -static|-sway|-slow|-fast|-push  [-person] [-light]
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>
static const int W = 1920, H = 1080, N = 42;
static std::vector<float> noise(int w, int h, double sigma, unsigned seed) {
    std::mt19937 g(seed); std::normal_distribution<float> d;
    std::vector<float> a((size_t) (w * h)), b(a.size());
    for (float &v: a) v = d(g);
    const int r = std::max(1, (int) std::ceil(sigma * 3));
    std::vector<float> k; float s = 0;
    for (int i = -r; i <= r; i++) { k.push_back((float) std::exp(-i * i / (2 * sigma * sigma))); s += k.back(); }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float v = 0; for (int i = -r; i <= r; i++) v += k[(size_t) (i + r)] * a[(size_t) (y * w + ((x + i) % w + w) % w)];
        b[(size_t) (y * w + x)] = v / s; }
    double q = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float v = 0; for (int i = -r; i <= r; i++) v += k[(size_t) (i + r)] * b[(size_t) ((((y + i) % h + h) % h) * w + x)];
        a[(size_t) (y * w + x)] = v / s; q += (v / s) * (v / s); }
    q = std::sqrt(q / a.size());
    for (float &v: a) v = (float) (v / q);
    return a;
}
static float at(const std::vector<float> &t, int w, int h, float x, float y) {
    const float fx = std::floor(x), fy = std::floor(y); const float ax = x - fx, ay = y - fy;
    auto p = [&](int i, int j) { return t[(size_t) (((j % h) + h) % h * w + ((i % w) + w) % w)]; };
    const int i = (int) fx, j = (int) fy;
    return (p(i, j) * (1 - ax) + p(i + 1, j) * ax) * (1 - ay) + (p(i, j + 1) * (1 - ax) + p(i + 1, j + 1) * ax) * ay;
}
int main(int, char **v) {
    const std::string s = v[2];
    auto has = [&](const char *w) { return s.find(w) != std::string::npos; };
    unsigned seed = 7; for (char c: s) seed = seed * 31 + (unsigned char) c;
    const auto room = noise(1024, 1024, 45, seed), tex = noise(1024, 1024, 1.3, seed + 1), skin = noise(1024, 1024, 5, seed + 2);
    FILE *o = fopen((std::string(v[1]) + "/" + s + ".yuv").c_str(), "wb");
    std::vector<uint8_t> Y((size_t) (W * H)), C((size_t) (W * H / 4));
    const bool fence = has("fence"), vert = has("vert"), roll = has("roll"), persp = has("persp"), soft = has("soft");
    const float P = roll ? 13.f : vert ? 34.f : 26.f;
    auto picture = [&](float x, float y) {
        const float wall = 100 + 16 * at(room, 1024, 1024, x, y) + 3 * at(tex, 1024, 1024, x, y);
        if (fence) {
            if (y < 300) return wall;
            const float a = x / 22 - std::floor(x / 22), b = y / 22 - std::floor(y / 22);
            return a < .28f || b < .12f ? 190.f : wall;
        }
        if (x <= 300 || x >= 1640 || y <= 90 || y >= 960) return wall;
        if (x <= 330 || x >= 1610 || y <= 120 || y >= 930) return 200.f;
        if (!vert && std::fabs(std::fmod(x - 330, 360.f) - 180) < 2) return 30.f;   // the cords
        float u = vert ? x : y, p = P;
        if (persp) { p = P * (1 + .00035f * (x - 330)); u = y - 500 - .05f * (x - 330); }
        float t = u / p; t -= std::floor(t);
        const float line = t < .74f ? 1.f : 0.f;
        return soft ? 120 + 14 * line : 44 + line * (105 + 60 * t) + 2 * at(tex, 1024, 1024, x, y);
    };
    std::vector<float> f((size_t) (W * H));
    for (int n = 0; n < N; n++) {
        const float t = n / 2.f;
        float cx = 0, cy = 0, z = 1;
        if (has("sway")) { cx = 2.6f * std::sin(t * .55f) + 1.1f * std::sin(t * 1.7f); cy = 2.2f * std::sin(t * .43f + 1) + .9f * std::sin(t * 1.9f); }
        if (has("slow")) { cx = 6.3f * t; cy = 1.7f * t; }
        if (has("fast")) cx = 41 * t - 400;
        if (has("push")) z = 1 + .004f * t;
        const float light = has("light") ? 1 + .08f * std::sin(t * 2.1f) : 1, px = 200 + t * 31;
        const auto grain = noise(512, 512, .6, seed + 100 + (unsigned) n);
        std::mt19937 g(seed + 999 + (unsigned) n); const int gx = (int) (g() % 512), gy = (int) (g() % 512);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            float sum = 0;
            for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
                const float X = x + i / 3.f, Yy = y + j / 3.f;
                if (has("person")) {
                    const float a = (X - px) / 150, b = (Yy - 430) / 120;
                    if (a * a + b * b < 1 || (std::fabs(X - px) < 170 && Yy > 540)) { sum += 58 + 18 * at(skin, 1024, 1024, X - px, Yy); continue; }
                }
                sum += light * picture((X - W / 2) / z + W / 2 + cx, (Yy - H / 2) / z + H / 2 + cy);
            }
            const float e = sum / 9 + 5.f * grain[(size_t) (((y + gy) & 511) * 512 + ((x + gx) & 511))];
            Y[(size_t) (y * W + x)] = (uint8_t) std::min(235.f, std::max(16.f, 16 + e * .85f));
        }
        fwrite(Y.data(), 1, Y.size(), o);
        std::fill(C.begin(), C.end(), 124); fwrite(C.data(), 1, C.size(), o);
        std::fill(C.begin(), C.end(), 132); fwrite(C.data(), 1, C.size(), o);
    }
    fclose(o);
}
