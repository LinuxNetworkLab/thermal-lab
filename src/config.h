/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef THERMAL_LAB_CONFIG_H
#define THERMAL_LAB_CONFIG_H

#include <stdbool.h>

#define APP_ID        "io.github.linuxnetworklab.ThermalLab"
#define APP_NAME      "Thermal Lab"
#define APP_DEV       "Linux Network Lab"
#define APP_VERSION   "1.0.0"
#define APP_BIN_NAME  "thermal-lab"
#define APP_HOMEPAGE  "https://github.com/LinuxNetworkLab/thermal-lab"

typedef struct {
    bool enabled;
    bool show_gpu;
    bool show_cpu;
    bool show_rpm;
    int  rotate_seconds;
    bool use_fahrenheit;
    bool run_in_background;
    bool autostart;
    char cpu_sensor[256]; /* empty = Auto */
    char gpu_sensor[256]; /* empty = Auto (NVML / DRM) */
    char fan_sensor[256]; /* empty = Auto */
} AppConfig;

void config_defaults(AppConfig *cfg);
void config_load(AppConfig *cfg);
bool config_save(const AppConfig *cfg);
bool config_set_autostart(bool enable, const char *exec_path);
bool config_is_autostart_enabled(void);

#endif /* THERMAL_LAB_CONFIG_H */
