#include <stdlib.h>

extern char *__progname;

char compat_gles_program[] = "app_process";
char *__progname = compat_gles_program;

namespace android {

void setGLDebugLevel(int)
{
}

}
