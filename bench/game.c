#include <stdio.h>
#include <stdlib.h>
typedef struct { double x, y, vx, vy; } Ball;
static void step(Ball* b, double dt) { b->vy += 9.81*dt; b->x += b->vx*dt; b->y += b->vy*dt;
  if (b->y > 100.0) { b->y = 100.0; b->vy = -b->vy*0.9; } if (b->x > 200.0 || b->x < 0.0) b->vx = -b->vx; }
int main() { Ball* bs = calloc(1000, sizeof(Ball)); for (int i = 0; i < 1000; i++) { bs[i].x = i % 200; bs[i].vx = (i % 7) - 3.0; }
  for (int f = 0; f < 20000; f++) for (int i = 0; i < 1000; i++) step(&bs[i], 0.016);
  double s = 0; for (int i = 0; i < 1000; i++) s += bs[i].y; printf("%lld\n", (long long)s); }
