#include <math.h>

double fabs(double v) { return v < 0 ? -v : v; }

double ldexp(double v, int exp) {
  long double r = v;
  for (; exp > 0; --exp) {
    r *= 2;
  }
  for (; exp < 0; ++exp) {
    r /= 2;
  }
  return (double)r;
}
