// The ray tracer of ray.smd in C, line for line. gcc -O2 ray.c
#include <stdio.h>
#include <math.h>
#include <windows.h>
typedef struct { double x, y, z; } Vec;
typedef struct { Vec c; double r; Vec col; double shine; } Sphere;
static Vec plus(Vec a, Vec b) { return (Vec){a.x + b.x, a.y + b.y, a.z + b.z}; }
static Vec minus(Vec a, Vec b) { return (Vec){a.x - b.x, a.y - b.y, a.z - b.z}; }
static Vec times(Vec a, double k) { return (Vec){a.x * k, a.y * k, a.z * k}; }
static double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static Vec unit(Vec a) { return times(a, 1.0 / sqrt(dot(a, a))); }
static double hit(Sphere s, Vec o, Vec d) {
    Vec oc = minus(o, s.c);
    double b = dot(oc, d), c = dot(oc, oc) - s.r * s.r, disc = b * b - c;
    if (disc < 0) return -1;
    double q = sqrt(disc), t = -b - q;
    if (t > 0.0001) return t;
    double t2 = -b + q;
    if (t2 > 0.0001) return t2;
    return -1;
}
static int pixels[1600 * 1200];
int main(void) {
    Sphere scene[] = {
        {{0, -1000, -5}, 999, {0.6, 0.6, 0.6}, 0.2},
        {{0, 0, -5}, 1, {0.9, 0.2, 0.2}, 0.5},
        {{2.2, -0.3, -4.5}, 0.7, {0.2, 0.9, 0.2}, 0.3},
        {{-2.2, -0.2, -4}, 0.8, {0.2, 0.3, 0.9}, 0.4},
        {{0.8, 1.6, -6.5}, 0.9, {0.9, 0.9, 0.2}, 0.6},
        {{-1, -0.6, -3}, 0.4, {0.9, 0.5, 0.9}, 0.1},
    };
    int ns = 6, w = 1600, h = 1200, np = 0;
    Vec light = unit((Vec){-1, 2, 1.5});
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    for (int py = 0; py < h; py++)
        for (int px = 0; px < w; px++) {
            double u = (px - w / 2.0) / h, v = (h / 2.0 - py) / h;
            Vec o = {0, 0, 0}, d = unit((Vec){u, v, -1}), col = {0, 0, 0};
            double weight = 1;
            for (int bounce = 0; bounce < 3; bounce++) {
                double best = 1e30; int which = -1;
                for (int i = 0; i < ns; i++) { double t = hit(scene[i], o, d); if (t > 0 && t < best) { best = t; which = i; } }
                if (which < 0) { double sky = 0.5 + 0.5 * d.y; col = plus(col, times((Vec){0.5 * sky, 0.7 * sky, 1}, weight)); break; }
                Sphere s = scene[which];
                Vec p = plus(o, times(d, best)), n = unit(minus(p, s.c));
                double lit = dot(n, light);
                if (lit < 0) lit = 0;
                for (int i = 0; i < ns; i++) if (lit > 0 && hit(scene[i], p, light) > 0) lit = 0;
                double shade = 0.15 + 0.85 * lit;
                col = plus(col, times(s.col, shade * weight * (1 - s.shine)));
                weight *= s.shine;
                o = p;
                d = minus(d, times(n, 2 * dot(d, n)));
            }
            int r = (int)(fmin(col.x, 1) * 255), g = (int)(fmin(col.y, 1) * 255), b = (int)(fmin(col.z, 1) * 255);
            pixels[np++] = r << 16 | g << 8 | b;
        }
    QueryPerformanceCounter(&t1);
    long long sum = 0;
    for (int i = 0; i < np; i++) sum = (sum * 31 + pixels[i]) % 1000000007;
    printf("rendered in %.0f ms, checksum %lld\n", (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, sum);
}
