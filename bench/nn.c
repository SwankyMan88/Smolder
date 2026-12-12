// The neural network of nn.smd in C, line for line. gcc -O2 nn.c
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <windows.h>
static long long seed = 12345;
static double rnd(void) { seed = (seed * 1103515245 + 12345) % 2147483648LL; return (double)seed / 2147483648.0; }
int main(void) {
    enum { N = 8192, D = 16, H = 128, K = 10 };
    static double centers[K * D], x[N * D], w1[D * H], b1[H], w2[H * K], b2[K], h[N * H], z[N * K], dw1[D * H], db1[H], dw2[H * K], db2[K], dh[N * H];
    static int y[N];
    for (int i = 0; i < K * D; i++) centers[i] = rnd() * 4.0 - 2.0;
    for (int n = 0; n < N; n++) { int c = n % K; y[n] = c; for (int d = 0; d < D; d++) x[n * D + d] = centers[c * D + d] + (rnd() - 0.5) * 3.0; }
    for (int i = 0; i < D * H; i++) w1[i] = (rnd() - 0.5) * 0.5;
    for (int i = 0; i < H * K; i++) w2[i] = (rnd() - 0.5) * 0.5;
    double lr = 0.5;
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    for (int epoch = 0; epoch < 60; epoch++) {
        for (int n = 0; n < N; n++) {
            for (int j = 0; j < H; j++) h[n * H + j] = b1[j];
            for (int d = 0; d < D; d++) { double v = x[n * D + d]; for (int j = 0; j < H; j++) h[n * H + j] += v * w1[d * H + j]; }
            for (int j = 0; j < H; j++) h[n * H + j] = tanh(h[n * H + j]);
            for (int k = 0; k < K; k++) z[n * K + k] = b2[k];
            for (int j = 0; j < H; j++) { double v = h[n * H + j]; for (int k = 0; k < K; k++) z[n * K + k] += v * w2[j * K + k]; }
        }
        double loss = 0; int right = 0;
        for (int n = 0; n < N; n++) {
            double top = z[n * K]; int best = 0;
            for (int k = 1; k < K; k++) if (z[n * K + k] > top) { top = z[n * K + k]; best = k; }
            if (best == y[n]) right++;
            double sum = 0;
            for (int k = 0; k < K; k++) { z[n * K + k] = exp(z[n * K + k] - top); sum += z[n * K + k]; }
            loss -= log(z[n * K + y[n]] / sum);
            for (int k = 0; k < K; k++) z[n * K + k] = z[n * K + k] / sum / N;
            z[n * K + y[n]] -= 1.0 / N;
        }
        if (epoch % 10 == 0 || epoch == 59) printf("epoch %d: loss %f, accuracy %f%%\n", epoch, loss / N, right * 100.0 / N);
        for (int i = 0; i < H * K; i++) dw2[i] = 0;
        for (int k = 0; k < K; k++) db2[k] = 0;
        for (int i = 0; i < D * H; i++) dw1[i] = 0;
        for (int j = 0; j < H; j++) db1[j] = 0;
        for (int n = 0; n < N; n++) {
            for (int j = 0; j < H; j++) { double v = h[n * H + j], g = 0; for (int k = 0; k < K; k++) { dw2[j * K + k] += v * z[n * K + k]; g += z[n * K + k] * w2[j * K + k]; } dh[n * H + j] = g * (1 - v * v); }
            for (int k = 0; k < K; k++) db2[k] += z[n * K + k];
            for (int j = 0; j < H; j++) db1[j] += dh[n * H + j];
            for (int d = 0; d < D; d++) { double v = x[n * D + d]; for (int j = 0; j < H; j++) dw1[d * H + j] += v * dh[n * H + j]; }
        }
        for (int i = 0; i < D * H; i++) w1[i] -= lr * dw1[i];
        for (int j = 0; j < H; j++) b1[j] -= lr * db1[j];
        for (int i = 0; i < H * K; i++) w2[i] -= lr * dw2[i];
        for (int k = 0; k < K; k++) b2[k] -= lr * db2[k];
    }
    QueryPerformanceCounter(&t1);
    printf("trained in %.0f ms\n", (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart);
}
