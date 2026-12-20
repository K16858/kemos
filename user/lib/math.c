#include <math.h>

double fabs(double v) { return v < 0 ? -v : v; }

long double ldexpl(long double v, int exp) {
  for (; exp > 0; --exp) {
    v *= 2;
  }
  for (; exp < 0; ++exp) {
    v /= 2;
  }
  return v;
}

double ldexp(double v, int exp) { return (double)ldexpl(v, exp); }
