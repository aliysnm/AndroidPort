#include <errno.h>
#include <io.h>
#include <stdio.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include "net_internal.h"

int compat_read(int descriptor, void *buffer, unsigned int count);
int compat_write(int descriptor, const void *buffer, unsigned int count);

struct hostent *gethostbyname(const char *name)
{
    static __thread CompatAddr addr;
    static __thread char *addrs[2];
    static __thread char itemName[256];
    static __thread struct hostent record;
    static __thread char *aliases[1];
    if (!name || compat_net_resolve(name, AF_INET, &addr, 1) <= 0) {
        errno = ENOENT;
        return NULL;
    }
    snprintf(itemName, sizeof(itemName), "%s", name);
    addrs[0] = (char *) addr.raw;
    addrs[1] = NULL;
    aliases[0] = NULL;
    record.h_name = itemName;
    record.h_aliases = aliases;
    record.h_addrtype = AF_INET;
    record.h_length = 4;
    record.h_addr_list = addrs;
    return &record;
}

int inet_aton(const char *text, struct in_addr *address)
{
    unsigned int a, b, c, d;
    char extraItems;
    if (sscanf(text, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extraItems) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
        return 0;
    address->s_addr = htonl((a << 24) | (b << 16) | (c << 8) | d);
    return 1;
}

in_addr_t inet_addr(const char *text)
{
    struct in_addr addr;
    return inet_aton(text, &addr) ? addr.s_addr : (in_addr_t) -1;
}

char *inet_ntoa(struct in_addr address)
{
    static __thread char textStr[16];
    uint32_t val = ntohl(address.s_addr);
    snprintf(textStr, sizeof(textStr), "%u.%u.%u.%u",
             (unsigned) (val >> 24), (unsigned) ((val >> 16) & 255),
             (unsigned) ((val >> 8) & 255), (unsigned) (val & 255));
    return textStr;
}

int writev(int descriptor, const struct iovec *vectors, int count)
{
    int total = 0;
    int i;
    for (i = 0; i < count; i++) {
        int written = compat_write(descriptor, vectors[i].iov_base, (unsigned int) vectors[i].iov_len);
        if (written < 0)
            return total ? total : -1;
        total += written;
        if ((size_t) written < vectors[i].iov_len)
            break;
    }
    return total;
}

int readv(int descriptor, struct iovec *vectors, int count)
{
    int total = 0;
    int i;
    for (i = 0; i < count; i++) {
        int bytesRead = compat_read(descriptor, (void *) vectors[i].iov_base, (unsigned int) vectors[i].iov_len);
        if (bytesRead < 0)
            return total ? total : -1;
        total += bytesRead;
        if ((size_t) bytesRead < vectors[i].iov_len)
            break;
    }
    return total;
}

struct servent *getservbyname(const char *name, const char *proto)
{
    (void) name;
    (void) proto;
    errno = ENOSYS;
    return NULL;
}
