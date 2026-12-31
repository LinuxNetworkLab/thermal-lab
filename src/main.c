/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L

#include "config.h"
#include "sensors.h"

#include <adwaita.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef enum {
    METRIC_NONE = 0,
    METRIC_GPU,
    METRIC_CPU,
    METRIC_RPM
} ActiveMetric;

typedef struct {
    AdwApplication *app;
    AdwApplicationWindow *window;
    AppConfig cfg;

    HidDisplay hid;
    NvmlContext nvml;
    SensorList hwmon;
    char auto_cpu_path[256];
    char auto_drm_path[256];
    char auto_fan_path[256];
    char self_exec[512];

    /* Timing & rotation */
    gint64 start_us;
    guint timer_id;
    bool start_hidden;
    bool force_quit;
    bool holding_app;

    /* Live readings */
    bool has_cpu;
    bool has_gpu;
    bool has_rpm;
    double cpu_c;
    double gpu_c;
    int rpm_val;
    ActiveMetric active_metric;

    /* Widgets */
    AdwBanner *perm_banner;
    GtkLabel *preview_badge;
    GtkLabel *preview_value;
    GtkLabel *preview_status;
    GtkWidget *preview_ring;
    GtkLabel *pill_gpu;
    GtkLabel *pill_cpu;
    GtkLabel *pill_rpm;

    AdwSwitchRow *row_enabled;
    AdwSwitchRow *row_gpu;
    AdwSwitchRow *row_cpu;
    AdwSwitchRow *row_rpm;
    AdwSpinRow   *row_rotate;
    AdwComboRow  *row_unit;

    AdwComboRow  *row_cpu_sensor;
    AdwComboRow  *row_gpu_sensor;
    AdwComboRow  *row_fan_sensor;
    GPtrArray    *cpu_paths;
    GPtrArray    *gpu_paths;
    GPtrArray    *fan_paths;

    AdwSwitchRow *row_background;
    AdwSwitchRow *row_autostart;

    bool updating_ui;
} AppState;

/* -------------------------------------------------------------------------
 * Styling
 * ------------------------------------------------------------------------- */

static const char *APP_CSS =
    ".pump-card {"
    "  background: linear-gradient(145deg, #12161f 0%, #1c2230 100%);"
    "  border-radius: 20px;"
    "  padding: 20px;"
    "  border: 1px solid alpha(#ffffff, 0.10);"
    "  box-shadow: 0 8px 24px alpha(#000000, 0.35);"
    "}"
    ".pump-ring {"
    "  background: radial-gradient(circle at 50% 35%, #192130 0%, #090c12 100%);"
    "  border-radius: 999px;"
    "  min-width: 176px;"
    "  min-height: 176px;"
    "  border: 3px solid #3584e4;"
    "  box-shadow: 0 0 22px alpha(#3584e4, 0.35), inset 0 0 18px alpha(#000000, 0.8);"
    "}"
    ".pump-ring.mode-gpu {"
    "  border-color: #2ec27e;"
    "  box-shadow: 0 0 22px alpha(#2ec27e, 0.38), inset 0 0 18px alpha(#000000, 0.8);"
    "}"
    ".pump-ring.mode-cpu {"
    "  border-color: #3584e4;"
    "  box-shadow: 0 0 22px alpha(#3584e4, 0.38), inset 0 0 18px alpha(#000000, 0.8);"
    "}"
    ".pump-ring.mode-rpm {"
    "  border-color: #e5a50a;"
    "  box-shadow: 0 0 22px alpha(#e5a50a, 0.38), inset 0 0 18px alpha(#000000, 0.8);"
    "}"
    ".pump-ring.mode-off {"
    "  border-color: alpha(#ffffff, 0.16);"
    "  box-shadow: inset 0 0 18px alpha(#000000, 0.8);"
    "}"
    ".pump-badge {"
    "  font-size: 12px;"
    "  font-weight: 800;"
    "  letter-spacing: 2px;"
    "  color: alpha(#ffffff, 0.72);"
    "}"
    ".pump-value {"
    "  font-size: 44px;"
    "  font-weight: 800;"
    "  font-feature-settings: 'tnum' 1;"
    "  color: #ffffff;"
    "}"
    ".pump-status {"
    "  font-size: 12px;"
    "  color: alpha(#ffffff, 0.65);"
    "}"
    ".metric-pill {"
    "  background: alpha(#ffffff, 0.06);"
    "  border: 1px solid alpha(#ffffff, 0.08);"
    "  border-radius: 12px;"
    "  padding: 8px 14px;"
    "  min-width: 112px;"
    "}"
    ".metric-pill-title {"
    "  font-size: 11px;"
    "  font-weight: 700;"
    "  letter-spacing: 1px;"
    "  color: alpha(#ffffff, 0.55);"
    "}"
    ".metric-pill-val {"
    "  font-size: 18px;"
    "  font-weight: 700;"
    "  font-feature-settings: 'tnum' 1;"
    "  color: #ffffff;"
    "}";

/* -------------------------------------------------------------------------
 * Helpers
 * ------------------------------------------------------------------------- */

static void detect_self_exec(char *buf, size_t size) {
    if (g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS)) {
        snprintf(buf, size, "flatpak run %s", APP_ID);
        return;
    }
    ssize_t n = readlink("/proc/self/exe", buf, size - 1);
    if (n > 0) {
        buf[n] = '\0';
    } else {
        snprintf(buf, size, "%s", APP_BIN_NAME);
    }
}

static int format_temp(const AppConfig *cfg, double c) {
    return cfg->use_fahrenheit ? aio_c_to_f(c) : (int)lround(c);
}

static const char *unit_suffix(const AppConfig *cfg) {
    return cfg->use_fahrenheit ? "°F" : "°C";
}

static ActiveMetric pick_active_metric(const AppState *st) {
    if (!st->cfg.enabled) return METRIC_NONE;

    ActiveMetric order[3];
    int count = 0;
    if (st->cfg.show_gpu && st->has_gpu) order[count++] = METRIC_GPU;
    if (st->cfg.show_cpu && st->has_cpu) order[count++] = METRIC_CPU;
    if (st->cfg.show_rpm && st->has_rpm) order[count++] = METRIC_RPM;

    if (count == 0) {
        if (st->cfg.show_gpu) order[count++] = METRIC_GPU;
        if (st->cfg.show_cpu) order[count++] = METRIC_CPU;
        if (st->cfg.show_rpm) order[count++] = METRIC_RPM;
    }
    if (count == 0) return METRIC_NONE;
    if (count == 1) return order[0];

    int rot = st->cfg.rotate_seconds > 0 ? st->cfg.rotate_seconds : 5;
    gint64 elapsed_sec = (g_get_monotonic_time() - st->start_us) / G_USEC_PER_SEC;
    if (elapsed_sec < 0) elapsed_sec = 0;
    int idx = (int)((elapsed_sec / rot) % count);
    return order[idx];
}

static void refresh_sensors(AppState *st) {
    const char *cpu_path = st->cfg.cpu_sensor[0] ? st->cfg.cpu_sensor : st->auto_cpu_path;
    const char *fan_path = st->cfg.fan_sensor[0] ? st->cfg.fan_sensor : st->auto_fan_path;

    st->has_cpu = sensors_read_temp_c(cpu_path, &st->cpu_c);
    st->has_gpu = sensors_read_gpu_temp_c(&st->nvml, st->cfg.gpu_sensor, st->auto_drm_path, &st->gpu_c);
    st->has_rpm = sensors_read_rpm(fan_path, &st->rpm_val);
}

static void update_preview_widgets(AppState *st) {
    if (!st->window) return;

    char buf[256];
    const char *u = unit_suffix(&st->cfg);

    if (st->has_gpu) {
        snprintf(buf, sizeof(buf), "%d%s", format_temp(&st->cfg, st->gpu_c), u);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    gtk_label_set_text(st->pill_gpu, buf);

    if (st->has_cpu) {
        snprintf(buf, sizeof(buf), "%d%s", format_temp(&st->cfg, st->cpu_c), u);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    gtk_label_set_text(st->pill_cpu, buf);

    if (st->has_rpm) {
        snprintf(buf, sizeof(buf), "%d RPM", st->rpm_val);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    gtk_label_set_text(st->pill_rpm, buf);

    gtk_widget_remove_css_class(st->preview_ring, "mode-gpu");
    gtk_widget_remove_css_class(st->preview_ring, "mode-cpu");
    gtk_widget_remove_css_class(st->preview_ring, "mode-rpm");
    gtk_widget_remove_css_class(st->preview_ring, "mode-off");

    switch (st->active_metric) {
        case METRIC_GPU:
            gtk_widget_add_css_class(st->preview_ring, "mode-gpu");
            gtk_label_set_text(st->preview_badge, "GPU TEMP");
            if (st->has_gpu) {
                snprintf(buf, sizeof(buf), "%d%s", format_temp(&st->cfg, st->gpu_c), u);
                gtk_label_set_text(st->preview_value, buf);
            } else {
                gtk_label_set_text(st->preview_value, "--");
            }
            break;
        case METRIC_CPU:
            gtk_widget_add_css_class(st->preview_ring, "mode-cpu");
            gtk_label_set_text(st->preview_badge, "CPU TEMP");
            if (st->has_cpu) {
                snprintf(buf, sizeof(buf), "%d%s", format_temp(&st->cfg, st->cpu_c), u);
                gtk_label_set_text(st->preview_value, buf);
            } else {
                gtk_label_set_text(st->preview_value, "--");
            }
            break;
        case METRIC_RPM:
            gtk_widget_add_css_class(st->preview_ring, "mode-rpm");
            gtk_label_set_text(st->preview_badge, "FAN RPM");
            if (st->has_rpm) {
                snprintf(buf, sizeof(buf), "%d", st->rpm_val);
                gtk_label_set_text(st->preview_value, buf);
            } else {
                gtk_label_set_text(st->preview_value, "--");
            }
            break;
        default:
            gtk_widget_add_css_class(st->preview_ring, "mode-off");
            gtk_label_set_text(st->preview_badge, "DISPLAY OFF");
            gtk_label_set_text(st->preview_value, "--");
            break;
    }

    bool show_perm = false;
    if (st->hid.fd >= 0) {
        snprintf(buf, sizeof(buf), "Connected  •  %s", st->hid.device_path);
        gtk_label_set_text(st->preview_status, buf);
    } else if (st->hid.last_errno == EACCES || st->hid.last_errno == EPERM) {
        snprintf(buf, sizeof(buf), "Permission needed  •  %s", st->hid.device_path);
        gtk_label_set_text(st->preview_status, buf);
        show_perm = true;
    } else {
        gtk_label_set_text(st->preview_status, "Waiting for compatible AIO display (USB 2e3c:0a12)");
    }

    adw_banner_set_revealed(st->perm_banner, show_perm);
}

static gboolean on_tick(gpointer user_data) {
    AppState *st = (AppState *)user_data;

    refresh_sensors(st);
    st->active_metric = pick_active_metric(st);

    if (st->cfg.enabled && st->active_metric != METRIC_NONE) {
        if (st->hid.fd < 0) {
            hid_display_open(&st->hid);
        }
        if (st->hid.fd >= 0) {
            bool ok = true;
            if (st->active_metric == METRIC_GPU && st->has_gpu) {
                ok = hid_display_send_gpu(&st->hid, format_temp(&st->cfg, st->gpu_c));
            } else if (st->active_metric == METRIC_CPU && st->has_cpu) {
                ok = hid_display_send_cpu(&st->hid, format_temp(&st->cfg, st->cpu_c));
            } else if (st->active_metric == METRIC_RPM && st->has_rpm) {
                ok = hid_display_send_rpm(&st->hid, st->rpm_val);
            }
            if (!ok) {
                hid_display_close(&st->hid);
            }
        }
    }

    update_preview_widgets(st);
    return G_SOURCE_CONTINUE;
}

/* -------------------------------------------------------------------------
 * UI Callbacks
 * ------------------------------------------------------------------------- */

static void on_settings_changed(GObject *obj, GParamSpec *pspec, gpointer user_data) {
    (void)obj;
    (void)pspec;
    AppState *st = (AppState *)user_data;
    if (st->updating_ui) return;

    st->cfg.enabled           = adw_switch_row_get_active(st->row_enabled);
    st->cfg.show_gpu          = adw_switch_row_get_active(st->row_gpu);
    st->cfg.show_cpu          = adw_switch_row_get_active(st->row_cpu);
    st->cfg.show_rpm          = adw_switch_row_get_active(st->row_rpm);
    st->cfg.rotate_seconds    = (int)adw_spin_row_get_value(st->row_rotate);
    st->cfg.use_fahrenheit    = (adw_combo_row_get_selected(st->row_unit) == 1);
    st->cfg.run_in_background = adw_switch_row_get_active(st->row_background);

    guint idx;
    idx = adw_combo_row_get_selected(st->row_cpu_sensor);
    if (idx < st->cpu_paths->len) {
        g_strlcpy(st->cfg.cpu_sensor, (const char *)g_ptr_array_index(st->cpu_paths, idx), sizeof(st->cfg.cpu_sensor));
    }
    idx = adw_combo_row_get_selected(st->row_gpu_sensor);
    if (idx < st->gpu_paths->len) {
        g_strlcpy(st->cfg.gpu_sensor, (const char *)g_ptr_array_index(st->gpu_paths, idx), sizeof(st->cfg.gpu_sensor));
    }
    idx = adw_combo_row_get_selected(st->row_fan_sensor);
    if (idx < st->fan_paths->len) {
        g_strlcpy(st->cfg.fan_sensor, (const char *)g_ptr_array_index(st->fan_paths, idx), sizeof(st->cfg.fan_sensor));
    }

    config_save(&st->cfg);
    on_tick(st);
}

static void on_autostart_changed(GObject *obj, GParamSpec *pspec, gpointer user_data) {
    (void)obj;
    (void)pspec;
    AppState *st = (AppState *)user_data;
    if (st->updating_ui) return;

    bool want = adw_switch_row_get_active(st->row_autostart);
    st->cfg.autostart = want;
    config_set_autostart(want, st->self_exec);
    config_save(&st->cfg);
}

static const char *UDEV_FIX_CMD =
    "echo 'SUBSYSTEM==\"hidraw\", ATTRS{idVendor}==\"2e3c\", ATTRS{idProduct}==\"0a12\", MODE=\"0660\", TAG+=\"uaccess\"' "
    "| sudo tee /etc/udev/rules.d/70-thermal-lab.rules && sudo udevadm control --reload-rules && sudo udevadm trigger";

static void on_perm_dialog_response(AdwAlertDialog *dlg, const char *response, gpointer user_data) {
    (void)dlg;
    AppState *st = (AppState *)user_data;
    if (g_strcmp0(response, "copy") == 0) {
        GdkClipboard *cb = gdk_display_get_clipboard(gdk_display_get_default());
        gdk_clipboard_set_text(cb, UDEV_FIX_CMD);
        adw_banner_set_title(st->perm_banner, "Command copied — paste into a terminal to grant USB permission");
    }
}

static void on_perm_help_clicked(AdwBanner *banner, gpointer user_data) {
    (void)banner;
    AppState *st = (AppState *)user_data;

    char *body = g_strdup_printf(
        "To let non-root apps talk to the USB HID pump display (2e3c:0a12), run this once in a terminal:\n\n"
        "%s\n\n"
        "The rule must be numbered under 73 (e.g. 70-thermal-lab.rules) so Linux grants desktop user access automatically.",
        UDEV_FIX_CMD
    );
    AdwAlertDialog *dlg = ADW_ALERT_DIALOG(adw_alert_dialog_new("USB HID Permission Needed", body));
    g_free(body);

    adw_alert_dialog_add_response(dlg, "close", "Close");
    adw_alert_dialog_add_response(dlg, "copy", "Copy Command");
    adw_alert_dialog_set_response_appearance(dlg, "copy", ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(dlg, "copy");
    g_signal_connect(dlg, "response", G_CALLBACK(on_perm_dialog_response), st);
    adw_dialog_present(ADW_DIALOG(dlg), GTK_WIDGET(st->window));
}

static gboolean on_window_close_request(GtkWindow *win, gpointer user_data) {
    AppState *st = (AppState *)user_data;
    if (st->cfg.run_in_background && !st->force_quit) {
        if (!st->holding_app) {
            g_application_hold(G_APPLICATION(st->app));
            st->holding_app = true;
        }
        gtk_widget_set_visible(GTK_WIDGET(win), FALSE);
        return TRUE;
    }
    return FALSE;
}

static void action_about(GSimpleAction *action, GVariant *param, gpointer user_data) {
    (void)action;
    (void)param;
    AppState *st = (AppState *)user_data;

    AdwDialog *about = adw_about_dialog_new();
    adw_about_dialog_set_application_name(ADW_ABOUT_DIALOG(about), APP_NAME);
    adw_about_dialog_set_application_icon(ADW_ABOUT_DIALOG(about), APP_ID);
    adw_about_dialog_set_version(ADW_ABOUT_DIALOG(about), APP_VERSION);
    adw_about_dialog_set_developer_name(ADW_ABOUT_DIALOG(about), APP_DEV);
    adw_about_dialog_set_website(ADW_ABOUT_DIALOG(about), APP_HOMEPAGE);
    adw_about_dialog_set_comments(
        ADW_ABOUT_DIALOG(about),
        "Unofficial Linux controller for compatible USB HID AIO pump displays (USB 2e3c:0a12, such as Enermax LIQMAX IV and LIQTECH XTR). Not affiliated with or endorsed by Enermax."
    );
    const char *protocol_credits[] = {
        "sungwookson (liquidctl PR #903 — USB 2e3c:0a12 protocol)",
        NULL
    };
    adw_about_dialog_add_credit_section(ADW_ABOUT_DIALOG(about), "Protocol Discovery", protocol_credits);
    adw_about_dialog_set_license_type(ADW_ABOUT_DIALOG(about), GTK_LICENSE_GPL_3_0);
    adw_dialog_present(about, GTK_WIDGET(st->window));
}

static void action_quit(GSimpleAction *action, GVariant *param, gpointer user_data) {
    (void)action;
    (void)param;
    AppState *st = (AppState *)user_data;
    st->force_quit = true;
    if (st->holding_app) {
        g_application_release(G_APPLICATION(st->app));
        st->holding_app = false;
    }
    g_application_quit(G_APPLICATION(st->app));
}

/* -------------------------------------------------------------------------
 * UI Builder
 * ------------------------------------------------------------------------- */

static GtkWidget *make_metric_pill(const char *title, GtkLabel **out_val_label) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(box, "metric-pill");
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);

    GtkWidget *lbl_title = gtk_label_new(title);
    gtk_widget_add_css_class(lbl_title, "metric-pill-title");
    gtk_box_append(GTK_BOX(box), lbl_title);

    GtkWidget *lbl_val = gtk_label_new("--");
    gtk_widget_add_css_class(lbl_val, "metric-pill-val");
    gtk_box_append(GTK_BOX(box), lbl_val);

    *out_val_label = GTK_LABEL(lbl_val);
    return box;
}

static void populate_sensor_combo(
    AdwComboRow *combo,
    GPtrArray *paths,
    const SensorList *hwmon,
    SensorKind kind,
    const char *auto_label,
    const char *selected_path
) {
    GtkStringList *model = gtk_string_list_new(NULL);
    gtk_string_list_append(model, auto_label);
    g_ptr_array_add(paths, g_strdup(""));

    guint sel_idx = 0;
    for (size_t i = 0; i < hwmon->count; i++) {
        const HwmonSensor *s = &hwmon->items[i];
        if (s->kind != kind) continue;
        char entry[160];
        snprintf(entry, sizeof(entry), "%s — %s", s->chip, s->label);
        gtk_string_list_append(model, entry);
        g_ptr_array_add(paths, g_strdup(s->path));
        if (selected_path && selected_path[0] && strcmp(selected_path, s->path) == 0) {
            sel_idx = paths->len - 1;
        }
    }

    adw_combo_row_set_model(combo, G_LIST_MODEL(model));
    adw_combo_row_set_selected(combo, sel_idx);
    g_object_unref(model);
}

static void build_window(AppState *st) {
    st->updating_ui = true;

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, APP_CSS);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(css);

    st->window = ADW_APPLICATION_WINDOW(adw_application_window_new(GTK_APPLICATION(st->app)));
    gtk_window_set_title(GTK_WINDOW(st->window), APP_NAME);
    gtk_window_set_default_size(GTK_WINDOW(st->window), 460, 740);
    g_signal_connect(st->window, "close-request", G_CALLBACK(on_window_close_request), st);

    AdwToolbarView *toolbar_view = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    adw_application_window_set_content(st->window, GTK_WIDGET(toolbar_view));

    AdwHeaderBar *header = ADW_HEADER_BAR(adw_header_bar_new());
    adw_toolbar_view_add_top_bar(toolbar_view, GTK_WIDGET(header));

    GMenu *menu = g_menu_new();
    g_menu_append(menu, "About " APP_NAME, "app.about");
    g_menu_append(menu, "Quit Completely", "app.quit");

    GtkMenuButton *menu_btn = GTK_MENU_BUTTON(gtk_menu_button_new());
    gtk_menu_button_set_icon_name(menu_btn, "open-menu-symbolic");
    gtk_menu_button_set_menu_model(menu_btn, G_MENU_MODEL(menu));
    gtk_widget_set_tooltip_text(GTK_WIDGET(menu_btn), "Main Menu");
    adw_header_bar_pack_end(header, GTK_WIDGET(menu_btn));
    g_object_unref(menu);

    st->perm_banner = ADW_BANNER(adw_banner_new("Permission needed to write to USB HID pump display"));
    adw_banner_set_button_label(st->perm_banner, "How to Fix");
    adw_banner_set_revealed(st->perm_banner, FALSE);
    g_signal_connect(st->perm_banner, "button-clicked", G_CALLBACK(on_perm_help_clicked), st);
    adw_toolbar_view_add_top_bar(toolbar_view, GTK_WIDGET(st->perm_banner));

    GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    adw_toolbar_view_set_content(toolbar_view, GTK_WIDGET(scroll));

    AdwClamp *clamp = ADW_CLAMP(adw_clamp_new());
    adw_clamp_set_maximum_size(clamp, 520);
    adw_clamp_set_tightening_threshold(clamp, 420);
    gtk_scrolled_window_set_child(scroll, GTK_WIDGET(clamp));

    GtkBox *root_box = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 18));
    gtk_widget_set_margin_top(GTK_WIDGET(root_box), 16);
    gtk_widget_set_margin_bottom(GTK_WIDGET(root_box), 24);
    gtk_widget_set_margin_start(GTK_WIDGET(root_box), 16);
    gtk_widget_set_margin_end(GTK_WIDGET(root_box), 16);
    adw_clamp_set_child(clamp, GTK_WIDGET(root_box));

    /* ---- Live Pump-Head Preview Card ---- */
    GtkBox *card = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 14));
    gtk_widget_add_css_class(GTK_WIDGET(card), "pump-card");
    gtk_box_append(root_box, GTK_WIDGET(card));

    GtkBox *ring = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 4));
    gtk_widget_add_css_class(GTK_WIDGET(ring), "pump-ring");
    gtk_widget_set_halign(GTK_WIDGET(ring), GTK_ALIGN_CENTER);
    gtk_widget_set_valign(GTK_WIDGET(ring), GTK_ALIGN_CENTER);
    st->preview_ring = GTK_WIDGET(ring);

    GtkBox *ring_inner = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 2));
    gtk_widget_set_valign(GTK_WIDGET(ring_inner), GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(GTK_WIDGET(ring_inner), TRUE);
    gtk_box_append(ring, GTK_WIDGET(ring_inner));

    st->preview_badge = GTK_LABEL(gtk_label_new("GPU TEMP"));
    gtk_widget_add_css_class(GTK_WIDGET(st->preview_badge), "pump-badge");
    gtk_box_append(ring_inner, GTK_WIDGET(st->preview_badge));

    st->preview_value = GTK_LABEL(gtk_label_new("--"));
    gtk_widget_add_css_class(GTK_WIDGET(st->preview_value), "pump-value");
    gtk_box_append(ring_inner, GTK_WIDGET(st->preview_value));

    gtk_box_append(card, GTK_WIDGET(ring));

    st->preview_status = GTK_LABEL(gtk_label_new("Searching for cooler..."));
    gtk_widget_add_css_class(GTK_WIDGET(st->preview_status), "pump-status");
    gtk_box_append(card, GTK_WIDGET(st->preview_status));

    GtkBox *pills = GTK_BOX(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10));
    gtk_widget_set_halign(GTK_WIDGET(pills), GTK_ALIGN_CENTER);
    gtk_box_append(pills, make_metric_pill("GPU", &st->pill_gpu));
    gtk_box_append(pills, make_metric_pill("CPU", &st->pill_cpu));
    gtk_box_append(pills, make_metric_pill("FAN RPM", &st->pill_rpm));
    gtk_box_append(card, GTK_WIDGET(pills));

    /* ---- Display Settings Group ---- */
    AdwPreferencesGroup *grp_display = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(grp_display, "Display");
    adw_preferences_group_set_description(grp_display, "Choose which metrics appear on your AIO pump screen");
    gtk_box_append(root_box, GTK_WIDGET(grp_display));

    st->row_enabled = ADW_SWITCH_ROW(adw_switch_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_enabled), "Drive Pump Display");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(st->row_enabled), "Turn off to let the cooler screen sleep");
    adw_switch_row_set_active(st->row_enabled, st->cfg.enabled);
    g_signal_connect(st->row_enabled, "notify::active", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_display, GTK_WIDGET(st->row_enabled));

    st->row_gpu = ADW_SWITCH_ROW(adw_switch_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_gpu), "Show GPU Temperature");
    adw_switch_row_set_active(st->row_gpu, st->cfg.show_gpu);
    g_signal_connect(st->row_gpu, "notify::active", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_display, GTK_WIDGET(st->row_gpu));

    st->row_cpu = ADW_SWITCH_ROW(adw_switch_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_cpu), "Show CPU Temperature");
    adw_switch_row_set_active(st->row_cpu, st->cfg.show_cpu);
    g_signal_connect(st->row_cpu, "notify::active", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_display, GTK_WIDGET(st->row_cpu));

    st->row_rpm = ADW_SWITCH_ROW(adw_switch_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_rpm), "Show Fan / Pump RPM");
    adw_switch_row_set_active(st->row_rpm, st->cfg.show_rpm);
    g_signal_connect(st->row_rpm, "notify::active", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_display, GTK_WIDGET(st->row_rpm));

    GtkAdjustment *adj_rot = gtk_adjustment_new(st->cfg.rotate_seconds, 1.0, 60.0, 1.0, 5.0, 0.0);
    st->row_rotate = ADW_SPIN_ROW(adw_spin_row_new(adj_rot, 1.0, 0));
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_rotate), "Switch Interval (seconds)");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(st->row_rotate), "How long each metric stays on screen before rotating");
    g_signal_connect(st->row_rotate, "notify::value", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_display, GTK_WIDGET(st->row_rotate));

    st->row_unit = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_unit), "Temperature Unit");
    const char *units[] = { "Celsius (°C)", "Fahrenheit (°F)", NULL };
    GtkStringList *unit_model = gtk_string_list_new(units);
    adw_combo_row_set_model(st->row_unit, G_LIST_MODEL(unit_model));
    adw_combo_row_set_selected(st->row_unit, st->cfg.use_fahrenheit ? 1 : 0);
    g_object_unref(unit_model);
    g_signal_connect(st->row_unit, "notify::selected", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_display, GTK_WIDGET(st->row_unit));

    /* ---- Sensors Group ---- */
    AdwPreferencesGroup *grp_sensors = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(grp_sensors, "Sensors");
    gtk_box_append(root_box, GTK_WIDGET(grp_sensors));

    st->cpu_paths = g_ptr_array_new_with_free_func(g_free);
    st->gpu_paths = g_ptr_array_new_with_free_func(g_free);
    st->fan_paths = g_ptr_array_new_with_free_func(g_free);

    st->row_cpu_sensor = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_cpu_sensor), "CPU Sensor");
    populate_sensor_combo(st->row_cpu_sensor, st->cpu_paths, &st->hwmon, SENSOR_KIND_TEMP, "Auto-detect", st->cfg.cpu_sensor);
    g_signal_connect(st->row_cpu_sensor, "notify::selected", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_sensors, GTK_WIDGET(st->row_cpu_sensor));

    st->row_gpu_sensor = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_gpu_sensor), "GPU Sensor");
    populate_sensor_combo(st->row_gpu_sensor, st->gpu_paths, &st->hwmon, SENSOR_KIND_TEMP, "Auto (NVIDIA NVML / DRM)", st->cfg.gpu_sensor);
    g_signal_connect(st->row_gpu_sensor, "notify::selected", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_sensors, GTK_WIDGET(st->row_gpu_sensor));

    st->row_fan_sensor = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_fan_sensor), "Fan / Pump Sensor");
    populate_sensor_combo(st->row_fan_sensor, st->fan_paths, &st->hwmon, SENSOR_KIND_FAN, "Auto-detect", st->cfg.fan_sensor);
    g_signal_connect(st->row_fan_sensor, "notify::selected", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_sensors, GTK_WIDGET(st->row_fan_sensor));

    /* ---- Background & Startup Group ---- */
    AdwPreferencesGroup *grp_bg = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(grp_bg, "Background & Startup");
    gtk_box_append(root_box, GTK_WIDGET(grp_bg));

    st->row_background = ADW_SWITCH_ROW(adw_switch_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_background), "Keep Running When Closed");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(st->row_background), "Re-open anytime from your Applications launcher");
    adw_switch_row_set_active(st->row_background, st->cfg.run_in_background);
    g_signal_connect(st->row_background, "notify::active", G_CALLBACK(on_settings_changed), st);
    adw_preferences_group_add(grp_bg, GTK_WIDGET(st->row_background));

    st->row_autostart = ADW_SWITCH_ROW(adw_switch_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(st->row_autostart), "Start Automatically at Login");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(st->row_autostart), "Starts minimized in the background on desktop login");
    adw_switch_row_set_active(st->row_autostart, st->cfg.autostart);
    g_signal_connect(st->row_autostart, "notify::active", G_CALLBACK(on_autostart_changed), st);
    adw_preferences_group_add(grp_bg, GTK_WIDGET(st->row_autostart));

    st->updating_ui = false;
}

static void on_activate(GtkApplication *app, gpointer user_data) {
    (void)app;
    AppState *st = (AppState *)user_data;

    if (!st->window) {
        build_window(st);
        on_tick(st);
        st->timer_id = g_timeout_add_seconds(1, on_tick, st);

        if (st->start_hidden) {
            st->start_hidden = false;
            if (!st->holding_app) {
                g_application_hold(G_APPLICATION(st->app));
                st->holding_app = true;
            }
            return;
        }
    }

    gtk_widget_set_visible(GTK_WIDGET(st->window), TRUE);
    gtk_window_present(GTK_WINDOW(st->window));
}

/* -------------------------------------------------------------------------
 * Headless CLI / Daemon modes
 * ------------------------------------------------------------------------- */

static volatile sig_atomic_t g_daemon_stop = 0;

static void on_daemon_sig(int sig) {
    (void)sig;
    g_daemon_stop = 1;
}

static int run_list_sensors(void) {
    char hid_path[128];
    printf("USB HID AIO Display (2e3c:0a12): %s\n\n",
           hid_find_device(hid_path, sizeof(hid_path)) ? hid_path : "NOT FOUND");

    SensorList list = sensors_scan_hwmon();
    printf("Detected hwmon sensors (%zu):\n", list.count);
    for (size_t i = 0; i < list.count; i++) {
        const HwmonSensor *s = &list.items[i];
        if (s->kind == SENSOR_KIND_TEMP) {
            double c = 0;
            if (sensors_read_temp_c(s->path, &c)) {
                printf("  [temp] %-14s | %-14s | %6.1f C | %s\n", s->chip, s->label, c, s->path);
            }
        } else {
            int rpm = 0;
            if (sensors_read_rpm(s->path, &rpm)) {
                printf("  [fan ] %-14s | %-14s | %4d RPM | %s\n", s->chip, s->label, rpm, s->path);
            }
        }
    }
    sensors_list_free(&list);

    NvmlContext nvml;
    nvml_ctx_init(&nvml, 0);
    if (nvml.available) {
        double gc = 0;
        if (nvml_ctx_read_temp_c(&nvml, &gc)) {
            printf("\nNVIDIA NVML GPU #0: %.0f C\n", gc);
        }
        nvml_ctx_close(&nvml);
    }
    return 0;
}

static int run_headless_daemon(void) {
    signal(SIGINT, on_daemon_sig);
    signal(SIGTERM, on_daemon_sig);

    AppState st;
    memset(&st, 0, sizeof(st));
    config_load(&st.cfg);
    hid_display_init(&st.hid);
    nvml_ctx_init(&st.nvml, 0);
    st.hwmon = sensors_scan_hwmon();
    sensors_detect_cpu_path(&st.hwmon, st.auto_cpu_path, sizeof(st.auto_cpu_path));
    sensors_detect_drm_gpu_path(st.auto_drm_path, sizeof(st.auto_drm_path));
    sensors_detect_fan_path(&st.hwmon, st.auto_fan_path, sizeof(st.auto_fan_path));
    st.start_us = g_get_monotonic_time();

    while (!g_daemon_stop) {
        refresh_sensors(&st);
        st.active_metric = pick_active_metric(&st);
        if (st.cfg.enabled && st.active_metric != METRIC_NONE) {
            if (st.hid.fd < 0) {
                hid_display_open(&st.hid);
            }
            if (st.hid.fd >= 0) {
                bool ok = true;
                if (st.active_metric == METRIC_GPU && st.has_gpu) {
                    ok = hid_display_send_gpu(&st.hid, format_temp(&st.cfg, st.gpu_c));
                } else if (st.active_metric == METRIC_CPU && st.has_cpu) {
                    ok = hid_display_send_cpu(&st.hid, format_temp(&st.cfg, st.cpu_c));
                } else if (st.active_metric == METRIC_RPM && st.has_rpm) {
                    ok = hid_display_send_rpm(&st.hid, st.rpm_val);
                }
                if (!ok) {
                    hid_display_close(&st.hid);
                }
            }
        }
        sleep(1);
    }

    hid_display_close(&st.hid);
    nvml_ctx_close(&st.nvml);
    sensors_list_free(&st.hwmon);
    return 0;
}

static void print_help(const char *prog) {
    printf(
        "%s %s — Linux AIO Pump Display Controller (by %s)\n\n"
        "Usage: %s [OPTION]\n\n"
        "Options:\n"
        "  (none)           Launch the GTK4 desktop application\n"
        "  --background     Start the app minimized in the background\n"
        "  --daemon         Run headless without GUI (reads saved config)\n"
        "  --list-sensors   Print detected USB display and hardware sensors\n"
        "  --version        Print version and exit\n"
        "  --help           Show this help\n",
        APP_NAME, APP_VERSION, APP_DEV, prog
    );
}

int main(int argc, char **argv) {
    bool start_hidden = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_help(argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-V") == 0) {
            printf("%s %s\n", APP_NAME, APP_VERSION);
            return 0;
        }
        if (strcmp(argv[i], "--list-sensors") == 0) {
            return run_list_sensors();
        }
        if (strcmp(argv[i], "--daemon") == 0) {
            return run_headless_daemon();
        }
        if (strcmp(argv[i], "--background") == 0) {
            start_hidden = true;
        }
    }

    AppState st;
    memset(&st, 0, sizeof(st));
    st.start_hidden = start_hidden;
    st.start_us = g_get_monotonic_time();
    detect_self_exec(st.self_exec, sizeof(st.self_exec));

    config_load(&st.cfg);
    hid_display_init(&st.hid);
    nvml_ctx_init(&st.nvml, 0);
    st.hwmon = sensors_scan_hwmon();
    sensors_detect_cpu_path(&st.hwmon, st.auto_cpu_path, sizeof(st.auto_cpu_path));
    sensors_detect_drm_gpu_path(st.auto_drm_path, sizeof(st.auto_drm_path));
    sensors_detect_fan_path(&st.hwmon, st.auto_fan_path, sizeof(st.auto_fan_path));

    st.app = adw_application_new(APP_ID, G_APPLICATION_DEFAULT_FLAGS);

    static const GActionEntry actions[] = {
        { "about", action_about, NULL, NULL, NULL, {0} },
        { "quit",  action_quit,  NULL, NULL, NULL, {0} },
    };
    g_action_map_add_action_entries(G_ACTION_MAP(st.app), actions, G_N_ELEMENTS(actions), &st);
    g_signal_connect(st.app, "activate", G_CALLBACK(on_activate), &st);

    char *gtk_argv[] = { argv[0], NULL };
    int status = g_application_run(G_APPLICATION(st.app), 1, gtk_argv);

    if (st.timer_id) g_source_remove(st.timer_id);
    if (st.cpu_paths) g_ptr_array_unref(st.cpu_paths);
    if (st.gpu_paths) g_ptr_array_unref(st.gpu_paths);
    if (st.fan_paths) g_ptr_array_unref(st.fan_paths);
    hid_display_close(&st.hid);
    nvml_ctx_close(&st.nvml);
    sensors_list_free(&st.hwmon);
    g_object_unref(st.app);

    return status;
}
