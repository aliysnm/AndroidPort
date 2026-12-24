#ifndef ANDROIDPORT_WINDOWS_BRIDGE_H
#define ANDROIDPORT_WINDOWS_BRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int plugged;
    int status;
    int present;
    int level;
} CompatPower;

typedef struct {
    double latitude;
    double longitude;
    double altitude;
    float accuracy;
} CompatFix;

void compat_power_status(CompatPower *power);
int compat_location_open(void);
int compat_location_read(CompatFix *fix);
void compat_location_close(void);
void compat_erase_storage(void);

#ifdef __cplusplus
}
#endif

#endif
