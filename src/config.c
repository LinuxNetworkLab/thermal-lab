/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "config.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

static char *get_config_file_path(void) {
    return g_build_filename(g_get_user_config_dir(), "thermal-lab", "config.ini", NULL);
}

static char *get_autostart_file_path(void) {
    return g_build_filename(g_get_user_config_dir(), "autostart", APP_ID ".desktop", NULL);
}

void config_defaults(AppConfig *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->enabled = true;
    cfg->show_gpu = true;
    cfg->show_cpu = true;
    cfg->show_rpm = false;
    cfg->rotate_seconds = 5;
    cfg->use_fahrenheit = false;
    cfg->run_in_background = true;
    cfg->autostart = config_is_autostart_enabled();
}

void config_load(AppConfig *cfg) {
    config_defaults(cfg);

    char *path = get_config_file_path();
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        GError *err = NULL;
        gboolean b;
        gint n;
        char *s;

        b = g_key_file_get_boolean(kf, "Display", "Enabled", &err);
        if (!err) cfg->enabled = b;
        g_clear_error(&err);

        b = g_key_file_get_boolean(kf, "Display", "ShowGPU", &err);
        if (!err) cfg->show_gpu = b;
        g_clear_error(&err);

        b = g_key_file_get_boolean(kf, "Display", "ShowCPU", &err);
        if (!err) cfg->show_cpu = b;
        g_clear_error(&err);

        b = g_key_file_get_boolean(kf, "Display", "ShowRPM", &err);
        if (!err) cfg->show_rpm = b;
        g_clear_error(&err);

        n = g_key_file_get_integer(kf, "Display", "RotateSeconds", &err);
        if (!err && n >= 1 && n <= 60) cfg->rotate_seconds = n;
        g_clear_error(&err);

        b = g_key_file_get_boolean(kf, "Display", "Fahrenheit", &err);
        if (!err) cfg->use_fahrenheit = b;
        g_clear_error(&err);

        b = g_key_file_get_boolean(kf, "App", "RunInBackground", &err);
        if (!err) cfg->run_in_background = b;
        g_clear_error(&err);

        s = g_key_file_get_string(kf, "Sensors", "CPU", &err);
        if (!err && s) {
            g_strlcpy(cfg->cpu_sensor, s, sizeof(cfg->cpu_sensor));
            g_free(s);
        }
        g_clear_error(&err);

        s = g_key_file_get_string(kf, "Sensors", "GPU", &err);
        if (!err && s) {
            g_strlcpy(cfg->gpu_sensor, s, sizeof(cfg->gpu_sensor));
            g_free(s);
        }
        g_clear_error(&err);

        s = g_key_file_get_string(kf, "Sensors", "Fan", &err);
        if (!err && s) {
            g_strlcpy(cfg->fan_sensor, s, sizeof(cfg->fan_sensor));
            g_free(s);
        }
        g_clear_error(&err);
    }
    cfg->autostart = config_is_autostart_enabled();

    g_key_file_free(kf);
    g_free(path);
}

bool config_save(const AppConfig *cfg) {
    char *dir = g_build_filename(g_get_user_config_dir(), "thermal-lab", NULL);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);

    GKeyFile *kf = g_key_file_new();
    g_key_file_set_boolean(kf, "Display", "Enabled", cfg->enabled);
    g_key_file_set_boolean(kf, "Display", "ShowGPU", cfg->show_gpu);
    g_key_file_set_boolean(kf, "Display", "ShowCPU", cfg->show_cpu);
    g_key_file_set_boolean(kf, "Display", "ShowRPM", cfg->show_rpm);
    g_key_file_set_integer(kf, "Display", "RotateSeconds", cfg->rotate_seconds);
    g_key_file_set_boolean(kf, "Display", "Fahrenheit", cfg->use_fahrenheit);

    g_key_file_set_boolean(kf, "App", "RunInBackground", cfg->run_in_background);

    g_key_file_set_string(kf, "Sensors", "CPU", cfg->cpu_sensor);
    g_key_file_set_string(kf, "Sensors", "GPU", cfg->gpu_sensor);
    g_key_file_set_string(kf, "Sensors", "Fan", cfg->fan_sensor);

    char *path = get_config_file_path();
    gboolean ok = g_key_file_save_to_file(kf, path, NULL);
    g_key_file_free(kf);
    g_free(path);
    return ok ? true : false;
}

bool config_is_autostart_enabled(void) {
    char *path = get_autostart_file_path();
    bool exists = g_file_test(path, G_FILE_TEST_EXISTS);
    g_free(path);
    return exists;
}

bool config_set_autostart(bool enable, const char *exec_path) {
    char *path = get_autostart_file_path();
    if (!enable) {
        g_unlink(path);
        g_free(path);
        return true;
    }

    char *dir = g_build_filename(g_get_user_config_dir(), "autostart", NULL);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);

    const char *cmd = (exec_path && exec_path[0]) ? exec_path : APP_BIN_NAME;
    char *content = g_strdup_printf(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=%s\n"
        "Comment=Drive compatible USB HID AIO pump displays on Linux\n"
        "Exec=\"%s\" --background\n"
        "Icon=%s\n"
        "Terminal=false\n"
        "Categories=System;Monitor;\n"
        "X-GNOME-Autostart-enabled=true\n",
        APP_NAME, cmd, APP_ID
    );
    gboolean ok = g_file_set_contents(path, content, -1, NULL);
    g_free(content);
    g_free(path);
    return ok ? true : false;
}
