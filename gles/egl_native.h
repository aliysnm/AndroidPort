#ifndef __eglplatform_h_
#define __eglplatform_h_

#include <KHR/khrplatform.h>

#define EGLAPI KHRONOS_APICALL
#define EGLAPIENTRY KHRONOS_APIENTRY
#define EGLAPIENTRYP EGLAPIENTRY*

#ifdef __cplusplus
struct ANativeWindow;
struct egl_native_pixmap_t;
#endif

typedef void *EGLNativeDisplayType;
typedef struct egl_native_pixmap_t *EGLNativePixmapType;
typedef struct ANativeWindow *EGLNativeWindowType;

typedef EGLNativeDisplayType NativeDisplayType;
typedef EGLNativePixmapType NativePixmapType;
typedef EGLNativeWindowType NativeWindowType;

typedef khronos_int32_t EGLint;

#endif
