#define WIN32_LEAN_AND_MEAN
#include <windows.h>

BOOLEAN WINAPI SystemFunction036(PVOID buffer, ULONG length);

const void *OBJ_bsearch_ex_(const void *key, const void *base, int num, int size,
                            int (*cmp)(const void *, const void *), int flags)
{
    const char *head = (const char *) base;
    const char *p = NULL;
    int alt = 0;
    int upper = num;
    int mid = 0;
    int retVal = 0;
    if (num == 0)
        return NULL;
    while (alt < upper) {
        mid = (alt + upper) / 2;
        p = head + mid * size;
        retVal = cmp(key, p);
        if (retVal < 0)
            upper = mid;
        else if (retVal > 0)
            alt = mid + 1;
        else
            break;
    }
    if (retVal != 0 && !(flags & 0x01))
        return NULL;
    if (retVal == 0 && (flags & 0x02)) {
        while (mid > 0 && cmp(key, head + (mid - 1) * size) == 0)
            mid--;
        p = head + mid * size;
    }
    return p;
}

int RAND_bytes(unsigned char *buffer, int count)
{
    return SystemFunction036(buffer, (ULONG) count) ? 1 : 0;
}

int RAND_pseudo_bytes(unsigned char *buffer, int count)
{
    return RAND_bytes(buffer, count);
}

void RAND_add(const void *buffer, int count, double entropy)
{
    (void) buffer;
    (void) count;
    (void) entropy;
}
