/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef THERMAL_LAB_SENSORS_H
#define THERMAL_LAB_SENSORS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Compatible USB HID pump display (e.g. Enermax LIQMAX IV / LIQTECH XTR) */
#define AIO_USB_VID    0x2E3C
#define AIO_USB_PID    0x0A12
#define AIO_REPORT_ID  0x20
#define AIO_REPORT_LEN 65

typedef enum {
    SENSOR_KIND_TEMP = 0,
    SENSOR_KIND_FAN  = 1
} SensorKind;

typedef struct {
    char chip[64];
    char label[64];
    char path[256];
    SensorKind kind;
} HwmonSensor;

typedef struct {
    HwmonSensor *items;
    size_t count;
} SensorList;

typedef struct {
    int fd;
    char device_path[128];
    int last_errno;
} HidDisplay;

typedef struct {
    void *dl_handle;
    void *gpu_handle;
    int (*nvml_init)(void);
    int (*nvml_shutdown)(void);
    int (*nvml_get_handle)(unsigned int, void **);
    int (*nvml_get_temp)(void *, unsigned int, unsigned int *);
    int (*nvml_get_fan)(void *, unsigned int, unsigned int *);
    bool available;
} NvmlContext;

/* Protocol packet builders */
void aio_build_report(uint8_t out[AIO_REPORT_LEN], uint8_t cmd, size_t offset, int value);
int  aio_c_to_f(double celsius);

/* HID device control */
void hid_display_init(HidDisplay *disp);
bool hid_find_device(char *out_path, size_t out_size);
bool hid_display_open(HidDisplay *disp);
void hid_display_close(HidDisplay *disp);
bool hid_display_send_cpu(HidDisplay *disp, int value);
bool hid_display_send_gpu(HidDisplay *disp, int value);
bool hid_display_send_rpm(HidDisplay *disp, int value);

/* Sensor discovery & reading */
SensorList sensors_scan_hwmon(void);
void sensors_list_free(SensorList *list);
bool sensors_detect_cpu_path(const SensorList *list, char *out_path, size_t out_size);
bool sensors_detect_drm_gpu_path(char *out_path, size_t out_size);
bool sensors_detect_fan_path(const SensorList *list, char *out_path, size_t out_size);
bool sensors_read_temp_c(const char *path, double *out_c);
bool sensors_read_rpm(const char *path, int *out_rpm);

/* NVIDIA NVML via dlopen */
void nvml_ctx_init(NvmlContext *ctx, unsigned int gpu_index);
bool nvml_ctx_read_temp_c(NvmlContext *ctx, double *out_c);
void nvml_ctx_close(NvmlContext *ctx);

/* High-level GPU read (override -> NVML -> DRM hwmon) */
bool sensors_read_gpu_temp_c(NvmlContext *nvml, const char *override_path, const char *drm_path, double *out_c);

#endif /* THERMAL_LAB_SENSORS_H */
