#include <bionic_time.h>

#define tzset bt_tzset
#define tzsetwall bt_tzsetwall
#define tzname bt_tzname
#define timezone bt_timezone
#define daylight bt_daylight
#define altzone bt_altzone
#define localtime bt_localtime
#define localtime_r bt_localtime_r
#define gmtime bt_gmtime
#define gmtime_r bt_gmtime_r
#define offtime bt_offtime
#define ctime bt_ctime
#define ctime_r bt_ctime_r
#define asctime bt_asctime
#define asctime_r bt_asctime_r
#define mktime bt_mktime
#define timelocal bt_timelocal
#define timegm bt_timegm
#define timeoff bt_timeoff
#define time2posix bt_time2posix
#define posix2time bt_posix2time
#define strftime bt_strftime

struct tm* bt_localtime(const time_t*);
struct tm* bt_localtime_r(const time_t*, struct tm*);
struct tm* bt_gmtime(const time_t*);
struct tm* bt_gmtime_r(const time_t*, struct tm*);
char* bt_asctime(const struct tm*);
char* bt_asctime_r(const struct tm*, char*);
time_t bt_mktime(struct tm*);
void bt_tzset(void);
