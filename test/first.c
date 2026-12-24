#include <pthread.h>
#include <time.h>

_Static_assert(sizeof(void *) == 4, "32-bit target required");
_Static_assert(sizeof(time_t) == 8, "time_t must be 64-bit");

static void *increment(void *arg)
{
    *(int *)arg += 1;
    return 0;
}

int main(void)
{
    pthread_t thread;
    int val = 0;
    if (pthread_create(&thread, 0, increment, &val) != 0)
        return 1;
    if (pthread_join(thread, 0) != 0)
        return 2;
    return val == 1 ? 0 : 3;
}
