#include <stdio.h>
int main() { long long t = 0; for (long long i = 0; i < 400000000; i++) { t += i*3+1; if (t > 1000000) t -= 999999; } printf("%lld\n", t); }
