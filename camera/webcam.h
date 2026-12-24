#ifndef ANDROIDPORT_WEBCAM_H
#define ANDROIDPORT_WEBCAM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Webcam Webcam;

int webcam_count(void);
Webcam* webcam_open(int index, int width, int height);
int webcam_width(Webcam* camera);
int webcam_height(Webcam* camera);
int webcam_read(Webcam* camera, uint32_t* rgba, unsigned* sequence, int timeout_ms);
void webcam_close(Webcam* camera);

#ifdef __cplusplus
}
#endif

#endif
