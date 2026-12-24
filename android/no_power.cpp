#include <hardware_legacy/power.h>
#include <suspend/autosuspend.h>

int acquire_wake_lock(int, const char*)
{
    return 0;
}

int release_wake_lock(const char*)
{
    return 0;
}

int autosuspend_enable(void)
{
    return 0;
}

int autosuspend_disable(void)
{
    return 0;
}
