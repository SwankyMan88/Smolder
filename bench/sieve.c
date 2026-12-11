#include <stdio.h>
#include <stdlib.h>
int main() { long long n = 20000000; char* f = malloc(n); for (long long i = 0; i < n; i++) f[i] = 1;
  long long c = 0; for (long long i = 2; i < n; i++) if (f[i]) { c++; for (long long j = i*2; j < n; j += i) f[j] = 0; }
  printf("%lld\n", c); }
