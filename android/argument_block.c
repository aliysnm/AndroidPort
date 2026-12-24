#include <stdlib.h>
#include <string.h>

int __real_main(int argc, char **argv);

int __wrap_main(int argc, char **argv)
{
    size_t total = 0;
    char *argBlock, *loc;
    char **newVal;
    int i;
    for (i = 0; i < argc; i++)
        total += strlen(argv[i]) + 1;
    argBlock = (char *) calloc(1, total + 1);
    newVal = (char **) calloc((size_t) argc + 1, sizeof(*newVal));
    if (!argBlock || !newVal)
        return 1;
    for (loc = argBlock, i = 0; i < argc; i++) {
        size_t span = strlen(argv[i]) + 1;
        memcpy(loc, argv[i], span);
        newVal[i] = loc;
        loc += span;
    }
    return __real_main(argc, newVal);
}
