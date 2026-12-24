#include <errno.h>
#include <time.h>
#include <openssl/rand.h>

extern unsigned char __stdcall SystemFunction036(void *buf, unsigned long span);

void SetLastError(unsigned long kod)
{
    errno = (int) kod;
}

unsigned long GetLastError(void)
{
    return (unsigned long) errno;
}

struct tm *gmtime_r(const time_t *timeVal, struct tm *retVal)
{
    return gmtime_s(retVal, timeVal) == 0 ? retVal : NULL;
}

void *UI_OpenSSL(void)
{
    return NULL;
}

int RAND_poll(void)
{
    unsigned char buf[64];
    if (!SystemFunction036(buf, sizeof(buf)))
        return 0;
    RAND_add(buf, sizeof(buf), sizeof(buf));
    return 1;
}
