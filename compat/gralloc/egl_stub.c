#ifdef _WIN32
#define EXPORT_API __declspec(dllexport)
#define EGL_CALL __stdcall
#else
#define EXPORT_API __attribute__((visibility("default")))
#define EGL_CALL
#endif

EXPORT_API int EGL_CALL eglGetError(void) { return 0x3000; }
EXPORT_API void *EGL_CALL eglGetDisplay(void *display) { (void) display; return 0; }
EXPORT_API void *EGL_CALL eglGetCurrentDisplay(void) { return 0; }
EXPORT_API void *EGL_CALL eglGetCurrentContext(void) { return 0; }
EXPORT_API void *EGL_CALL eglCreateSyncKHR(void *dpy, unsigned int type, const int *attrib) { (void) dpy; (void) type; (void) attrib; return 0; }
EXPORT_API unsigned int EGL_CALL eglDestroySyncKHR(void *dpy, void *sync) { (void) dpy; (void) sync; return 1; }
EXPORT_API int EGL_CALL eglClientWaitSyncKHR(void *dpy, void *sync, int flags, unsigned long long timeout) { (void) dpy; (void) sync; (void) flags; (void) timeout; return 0x30F6; }
EXPORT_API int EGL_CALL eglWaitSyncKHR(void *dpy, void *sync, int flags) { (void) dpy; (void) sync; (void) flags; return 1; }
EXPORT_API int EGL_CALL eglDupNativeFenceFDANDROID(void *dpy, void *sync) { (void) dpy; (void) sync; return -1; }
EXPORT_API void *EGL_CALL eglCreateImageKHR(void *dpy, void *ctx, unsigned int target, void *buffer, const int *attrib) { (void) dpy; (void) ctx; (void) target; (void) buffer; (void) attrib; return 0; }
EXPORT_API unsigned int EGL_CALL eglDestroyImageKHR(void *dpy, void *image) { (void) dpy; (void) image; return 1; }
EXPORT_API const char *EGL_CALL eglQueryStringImplementationANDROID(void *dpy, int name) { (void) dpy; (void) name; return ""; }
