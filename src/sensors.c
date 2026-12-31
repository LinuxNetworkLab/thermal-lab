/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L

#include "sensors.h"

#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool read_file_trimmed(const char *path, char *buf, size_t buf_size) {
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    if (!fgets(buf, (int)buf_size, f)) {
        fclose(f);
        return false;
    }
    fclose(f);
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' || buf[len - 1] == ' ' || buf[len - 1] == '\t')) {
        buf[--len] = '\0';
    }
    return len > 0;
}

static bool read_file_long(const char *path, long *out_val) {
    char buf[64];
    if (!read_file_trimmed(path, buf, sizeof(buf))) {
        return false;
    }
    char *endptr = NULL;
    errno = 0;
    long v = strtol(buf, &endptr, 10);
    if (errno != 0 || endptr == buf) {
        return false;
    }
    *out_val = v;
    return true;
}

static int strcasecmp_ascii(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool strcasestr_ascii(const char *haystack, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

/* -------------------------------------------------------------------------
 * Protocol packet encoding (USB HID 2e3c:0a12, Report ID 0x20)
 * ------------------------------------------------------------------------- */

void aio_build_report(uint8_t out[AIO_REPORT_LEN], uint8_t cmd, size_t offset, int value) {
    if (value < 0) value = 0;
    if (value > 9999) value = 9999;
    memset(out, 0, AIO_REPORT_LEN);
    out[0] = AIO_REPORT_ID;
    out[1] = cmd;
    if (offset + 1 < AIO_REPORT_LEN) {
        out[offset]     = (uint8_t)((value >> 8) & 0xFF);
        out[offset + 1] = (uint8_t)(value & 0xFF);
    }
}

int aio_c_to_f(double celsius) {
    return (int)lround(celsius * 9.0 / 5.0 + 32.0);
}

/* -------------------------------------------------------------------------
 * HID discovery & transport
 * ------------------------------------------------------------------------- */

void hid_display_init(HidDisplay *disp) {
    disp->fd = -1;
    disp->device_path[0] = '\0';
    disp->last_errno = 0;
}

bool hid_find_device(char *out_path, size_t out_size) {
    DIR *dir = opendir("/sys/class/hidraw");
    if (!dir) {
        return false;
    }
    char target[64];
    snprintf(target, sizeof(target), "HID_ID=0003:%08X:%08X", AIO_USB_VID, AIO_USB_PID);

    struct dirent *ent;
    bool found = false;
    while ((ent = readdir(dir)) != NULL) {
        if (strncmp(ent->d_name, "hidraw", 6) != 0) {
            continue;
        }
        char uevent_path[320];
        snprintf(uevent_path, sizeof(uevent_path), "/sys/class/hidraw/%.255s/device/uevent", ent->d_name);
        FILE *f = fopen(uevent_path, "r");
        if (!f) {
            continue;
        }
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
                line[--len] = '\0';
            }
            if (strcasecmp_ascii(line, target) == 0) {
                snprintf(out_path, out_size, "/dev/%.100s", ent->d_name);
                found = true;
                break;
            }
        }
        fclose(f);
        if (found) break;
    }
    closedir(dir);
    return found;
}

bool hid_display_open(HidDisplay *disp) {
    hid_display_close(disp);
    disp->last_errno = 0;

    char path[128];
    if (!hid_find_device(path, sizeof(path))) {
        disp->device_path[0] = '\0';
        disp->last_errno = ENODEV;
        return false;
    }
    snprintf(disp->device_path, sizeof(disp->device_path), "%s", path);

    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        disp->last_errno = errno;
        return false;
    }
    disp->fd = fd;
    return true;
}

void hid_display_close(HidDisplay *disp) {
    if (disp->fd >= 0) {
        close(disp->fd);
        disp->fd = -1;
    }
}

static bool hid_write_raw(HidDisplay *disp, const uint8_t pkt[AIO_REPORT_LEN]) {
    if (disp->fd < 0) {
        disp->last_errno = EBADF;
        return false;
    }
    ssize_t n = write(disp->fd, pkt, AIO_REPORT_LEN);
    if (n != AIO_REPORT_LEN) {
        disp->last_errno = (n < 0) ? errno : EIO;
        return false;
    }
    return true;
}

bool hid_display_send_cpu(HidDisplay *disp, int value) {
    uint8_t pkt1[AIO_REPORT_LEN];
    uint8_t pkt2[AIO_REPORT_LEN];
    aio_build_report(pkt1, 0x01, 5, value);
    aio_build_report(pkt2, 0x02, 6, value);
    return hid_write_raw(disp, pkt1) && hid_write_raw(disp, pkt2);
}

bool hid_display_send_gpu(HidDisplay *disp, int value) {
    uint8_t pkt[AIO_REPORT_LEN];
    aio_build_report(pkt, 0x04, 8, value);
    return hid_write_raw(disp, pkt);
}

bool hid_display_send_rpm(HidDisplay *disp, int value) {
    uint8_t pkt[AIO_REPORT_LEN];
    aio_build_report(pkt, 0x10, 11, value);
    return hid_write_raw(disp, pkt);
}

/* -------------------------------------------------------------------------
 * Sensor scanning & reading
 * ------------------------------------------------------------------------- */

static int cmp_sensors(const void *a, const void *b) {
    const HwmonSensor *sa = (const HwmonSensor *)a;
    const HwmonSensor *sb = (const HwmonSensor *)b;
    return strcmp(sa->path, sb->path);
}

SensorList sensors_scan_hwmon(void) {
    SensorList list = { NULL, 0 };
    size_t cap = 0;

    DIR *root = opendir("/sys/class/hwmon");
    if (!root) {
        return list;
    }

    struct dirent *hent;
    while ((hent = readdir(root)) != NULL) {
        if (strncmp(hent->d_name, "hwmon", 5) != 0) {
            continue;
        }
        char hdir[300];
        snprintf(hdir, sizeof(hdir), "/sys/class/hwmon/%.255s", hent->d_name);

        char name_path[320];
        snprintf(name_path, sizeof(name_path), "%s/name", hdir);
        char chip[64];
        if (!read_file_trimmed(name_path, chip, sizeof(chip))) {
            snprintf(chip, sizeof(chip), "%.63s", hent->d_name);
        }

        DIR *sub = opendir(hdir);
        if (!sub) continue;

        struct dirent *fent;
        while ((fent = readdir(sub)) != NULL) {
            size_t nlen = strlen(fent->d_name);
            if (nlen <= 6 || strcmp(fent->d_name + nlen - 6, "_input") != 0) {
                continue;
            }
            SensorKind kind;
            if (strncmp(fent->d_name, "temp", 4) == 0) {
                kind = SENSOR_KIND_TEMP;
            } else if (strncmp(fent->d_name, "fan", 3) == 0) {
                kind = SENSOR_KIND_FAN;
            } else {
                continue;
            }

            if (list.count == cap) {
                size_t new_cap = cap == 0 ? 16 : cap * 2;
                HwmonSensor *tmp = realloc(list.items, new_cap * sizeof(HwmonSensor));
                if (!tmp) break;
                list.items = tmp;
                cap = new_cap;
            }

            HwmonSensor *s = &list.items[list.count++];
            snprintf(s->chip, sizeof(s->chip), "%.63s", chip);
            snprintf(s->path, sizeof(s->path), "%.190s/%.63s", hdir, fent->d_name);
            s->kind = kind;

            char prefix[64];
            size_t plen = nlen - 6;
            if (plen >= sizeof(prefix)) plen = sizeof(prefix) - 1;
            memcpy(prefix, fent->d_name, plen);
            prefix[plen] = '\0';

            char label_path[400];
            snprintf(label_path, sizeof(label_path), "%s/%s_label", hdir, prefix);
            if (!read_file_trimmed(label_path, s->label, sizeof(s->label))) {
                snprintf(s->label, sizeof(s->label), "%s", prefix);
            }
        }
        closedir(sub);
    }
    closedir(root);

    if (list.count > 1) {
        qsort(list.items, list.count, sizeof(HwmonSensor), cmp_sensors);
    }
    return list;
}

void sensors_list_free(SensorList *list) {
    free(list->items);
    list->items = NULL;
    list->count = 0;
}

bool sensors_detect_cpu_path(const SensorList *list, char *out_path, size_t out_size) {
    static const struct { const char *chip; const char *label; } preferred[] = {
        { "k10temp",  "Tctl" },
        { "k10temp",  "Tdie" },
        { "zenpower", "Tdie" },
        { "zenpower", "Tctl" },
        { "coretemp", "Package id 0" },
        { "coretemp", "Core 0" },
    };
    for (size_t p = 0; p < sizeof(preferred) / sizeof(preferred[0]); p++) {
        for (size_t i = 0; i < list->count; i++) {
            const HwmonSensor *s = &list->items[i];
            if (s->kind == SENSOR_KIND_TEMP &&
                strcmp(s->chip, preferred[p].chip) == 0 &&
                strcasecmp_ascii(s->label, preferred[p].label) == 0) {
                snprintf(out_path, out_size, "%s", s->path);
                return true;
            }
        }
    }
    static const char *fallback_chips[] = {
        "k10temp", "zenpower", "coretemp", "cpu_thermal", "x86_pkg_temp", "acpitz"
    };
    for (size_t c = 0; c < sizeof(fallback_chips) / sizeof(fallback_chips[0]); c++) {
        for (size_t i = 0; i < list->count; i++) {
            const HwmonSensor *s = &list->items[i];
            if (s->kind == SENSOR_KIND_TEMP && strcmp(s->chip, fallback_chips[c]) == 0) {
                snprintf(out_path, out_size, "%s", s->path);
                return true;
            }
        }
    }
    return false;
}

bool sensors_detect_drm_gpu_path(char *out_path, size_t out_size) {
    DIR *drm = opendir("/sys/class/drm");
    if (!drm) return false;

    struct dirent *cent;
    bool found = false;
    while ((cent = readdir(drm)) != NULL) {
        if (strncmp(cent->d_name, "card", 4) != 0 || strchr(cent->d_name, '-') != NULL) {
            continue;
        }
        char hwdir[320];
        snprintf(hwdir, sizeof(hwdir), "/sys/class/drm/%.255s/device/hwmon", cent->d_name);
        DIR *h = opendir(hwdir);
        if (!h) continue;

        struct dirent *hent;
        while ((hent = readdir(h)) != NULL) {
            if (strncmp(hent->d_name, "hwmon", 5) != 0) continue;
            char candidate[640];
            snprintf(candidate, sizeof(candidate), "%.319s/%.255s/temp1_input", hwdir, hent->d_name);
            long v = 0;
            if (read_file_long(candidate, &v)) {
                snprintf(out_path, out_size, "%s", candidate);
                found = true;
                break;
            }
        }
        closedir(h);
        if (found) break;
    }
    closedir(drm);
    return found;
}

bool sensors_detect_fan_path(const SensorList *list, char *out_path, size_t out_size) {
    static const char *keywords[] = { "pump", "aio", "cpu" };
    for (size_t k = 0; k < sizeof(keywords) / sizeof(keywords[0]); k++) {
        for (size_t i = 0; i < list->count; i++) {
            const HwmonSensor *s = &list->items[i];
            if (s->kind == SENSOR_KIND_FAN && strcasestr_ascii(s->label, keywords[k])) {
                int rpm = 0;
                if (sensors_read_rpm(s->path, &rpm) && rpm > 0) {
                    snprintf(out_path, out_size, "%s", s->path);
                    return true;
                }
            }
        }
    }
    for (size_t i = 0; i < list->count; i++) {
        const HwmonSensor *s = &list->items[i];
        if (s->kind == SENSOR_KIND_FAN) {
            int rpm = 0;
            if (sensors_read_rpm(s->path, &rpm) && rpm > 0) {
                snprintf(out_path, out_size, "%s", s->path);
                return true;
            }
        }
    }
    for (size_t i = 0; i < list->count; i++) {
        const HwmonSensor *s = &list->items[i];
        if (s->kind == SENSOR_KIND_FAN) {
            snprintf(out_path, out_size, "%s", s->path);
            return true;
        }
    }
    return false;
}

bool sensors_read_temp_c(const char *path, double *out_c) {
    if (!path || !path[0]) return false;
    long millideg = 0;
    if (!read_file_long(path, &millideg)) return false;
    *out_c = (double)millideg / 1000.0;
    return true;
}

bool sensors_read_rpm(const char *path, int *out_rpm) {
    if (!path || !path[0]) return false;
    long val = 0;
    if (!read_file_long(path, &val)) return false;
    *out_rpm = (int)val;
    return true;
}

/* -------------------------------------------------------------------------
 * NVIDIA NVML via dlopen
 * ------------------------------------------------------------------------- */

void nvml_ctx_init(NvmlContext *ctx, unsigned int gpu_index) {
    memset(ctx, 0, sizeof(*ctx));
    static const char *libs[] = { "libnvidia-ml.so.1", "libnvidia-ml.so" };
    for (size_t i = 0; i < 2; i++) {
        void *h = dlopen(libs[i], RTLD_LAZY | RTLD_LOCAL);
        if (!h) continue;

        ctx->nvml_init       = (int (*)(void))dlsym(h, "nvmlInit_v2");
        ctx->nvml_shutdown   = (int (*)(void))dlsym(h, "nvmlShutdown");
        ctx->nvml_get_handle = (int (*)(unsigned int, void **))dlsym(h, "nvmlDeviceGetHandleByIndex_v2");
        ctx->nvml_get_temp   = (int (*)(void *, unsigned int, unsigned int *))dlsym(h, "nvmlDeviceGetTemperature");
        ctx->nvml_get_fan    = (int (*)(void *, unsigned int, unsigned int *))dlsym(h, "nvmlDeviceGetFanSpeed");

        if (ctx->nvml_init && ctx->nvml_shutdown && ctx->nvml_get_handle && ctx->nvml_get_temp) {
            if (ctx->nvml_init() == 0) {
                if (ctx->nvml_get_handle(gpu_index, &ctx->gpu_handle) == 0) {
                    ctx->dl_handle = h;
                    ctx->available = true;
                    return;
                }
                ctx->nvml_shutdown();
            }
        }
        dlclose(h);
    }
}

bool nvml_ctx_read_temp_c(NvmlContext *ctx, double *out_c) {
    if (!ctx || !ctx->available) return false;
    unsigned int temp = 0;
    if (ctx->nvml_get_temp(ctx->gpu_handle, 0, &temp) == 0) {
        *out_c = (double)temp;
        return true;
    }
    return false;
}

void nvml_ctx_close(NvmlContext *ctx) {
    if (ctx && ctx->available) {
        if (ctx->nvml_shutdown) ctx->nvml_shutdown();
        if (ctx->dl_handle) dlclose(ctx->dl_handle);
        memset(ctx, 0, sizeof(*ctx));
    }
}

bool sensors_read_gpu_temp_c(NvmlContext *nvml, const char *override_path, const char *drm_path, double *out_c) {
    if (override_path && override_path[0]) {
        return sensors_read_temp_c(override_path, out_c);
    }
    if (nvml && nvml->available && nvml_ctx_read_temp_c(nvml, out_c)) {
        return true;
    }
    if (drm_path && drm_path[0] && sensors_read_temp_c(drm_path, out_c)) {
        return true;
    }
    return false;
}
