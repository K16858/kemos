#include <sys/time.h>
#include <time.h>

#include "ulib.h"

time_t time(time_t* out) {
  const time_t now = syscall3(SYS_TIME, 0, 0, 0);
  if (out != NULL) {
    *out = now;
  }
  return now;
}

int gettimeofday(struct timeval* tv, void* tz) {
  (void)tz;
  tv->tv_sec = time(NULL);
  tv->tv_usec = 0;
  return 0;
}

clock_t clock(void) { return (clock_t)uptime_ms(); }

// 1970-01-01からの日数を暦の日付へ変える(Howard Hinnantのcivil_from_days)
struct tm* gmtime(const time_t* t) {
  static struct tm tm;
  long days = *t / 86400;
  long secs = *t % 86400;
  if (secs < 0) {
    secs += 86400;
    --days;
  }
  tm.tm_hour = (int)(secs / 3600);
  tm.tm_min = (int)(secs / 60 % 60);
  tm.tm_sec = (int)(secs % 60);
  tm.tm_wday = (int)((days + 4) % 7 + 7) % 7;
  const long z = days + 719468;
  const long era = (z >= 0 ? z : z - 146096) / 146097;
  const long doe = z - era * 146097;
  const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const long mp = (5 * doy + 2) / 153;
  const int month = (int)(mp < 10 ? mp + 3 : mp - 9);
  const long year = yoe + era * 400 + (month <= 2);
  tm.tm_mday = (int)(doy - (153 * mp + 2) / 5 + 1);
  tm.tm_mon = month - 1;
  tm.tm_year = (int)(year - 1900);
  const int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  static const int before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  tm.tm_yday = before[tm.tm_mon] + tm.tm_mday - 1 + (leap && tm.tm_mon > 1);
  tm.tm_isdst = 0;
  return &tm;
}

struct tm* localtime(const time_t* t) { return gmtime(t); }
