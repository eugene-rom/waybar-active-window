#include "waybar_cffi_module.h"

extern "C" {
#include <gio/gdesktopappinfo.h>
#include <gtk/gtk.h>
#include <wayland-client.h>
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
}

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string trim_ws(std::string s) {
    const size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

std::string unquote_json_string(const char* raw) {
    if (!raw) return {};
    std::string s = trim_ws(raw);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        std::string out;
        out.reserve(s.size() - 2);
        for (size_t i = 1; i + 1 < s.size(); ++i) {
            if (s[i] == '\\' && i + 2 < s.size()) {
                ++i;
            }
            out.push_back(s[i]);
        }
        return out;
    }
    return s;
}

int parse_json_int(const char* raw, int fallback) {
    if (!raw) return fallback;
    try {
        return std::stoi(unquote_json_string(raw));
    } catch (...) {
        return fallback;
    }
}

bool parse_json_bool(const char* raw, bool fallback) {
    if (!raw) return fallback;
    std::string s = to_lower(unquote_json_string(raw));
    if (s == "true" || s == "1" || s == "yes") return true;
    if (s == "false" || s == "0" || s == "no") return false;
    return fallback;
}

struct Instance;

struct WlOutput {
    Instance* inst = nullptr;
    uint32_t global_id = 0;
    wl_output* wl_out = nullptr;
    std::string name;

    ~WlOutput() {
        if (wl_out) {
            wl_output_destroy(wl_out);
            wl_out = nullptr;
        }
    }
};

struct Toplevel {
    Instance* inst = nullptr;
    zwlr_foreign_toplevel_handle_v1* handle = nullptr;

    std::string title;
    std::string app_id;
    std::vector<wl_output*> outputs;
    bool activated = false;
    bool maximized = false;
    bool minimized = false;
    bool fullscreen = false;
    uint64_t last_active_seq = 0;

    std::string pending_title;
    std::string pending_app_id;
    bool pending_activated = false;
    bool pending_maximized = false;
    bool pending_minimized = false;
    bool pending_fullscreen = false;
    bool has_pending_title = false;
    bool has_pending_app_id = false;
    bool has_pending_state = false;

    bool is_on_output(const wl_output* out) const {
        return std::find(outputs.begin(), outputs.end(), out) != outputs.end();
    }

    ~Toplevel() {
        if (handle) {
            zwlr_foreign_toplevel_handle_v1_destroy(handle);
            handle = nullptr;
        }
    }
};

struct WlEventSource {
    GSource base;
    GPollFD pfd;
    wl_display* display;
    bool error;
};

gboolean wl_src_prepare(GSource* base, gint* timeout) {
    auto* src = reinterpret_cast<WlEventSource*>(base);
    *timeout = -1;
    if (!src->display || src->error) return FALSE;

    if (wl_display_prepare_read(src->display) != 0) {
        return TRUE; // events already queued
    }
    if (wl_display_flush(src->display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(src->display);
        src->error = true;
        return FALSE;
    }
    return FALSE;
}

gboolean wl_src_check(GSource* base) {
    auto* src = reinterpret_cast<WlEventSource*>(base);
    if (!src->display || src->error) return FALSE;

    if (src->pfd.revents & G_IO_IN) {
        if (wl_display_read_events(src->display) < 0) {
            src->error = true;
            return FALSE;
        }
        return TRUE;
    }

    wl_display_cancel_read(src->display);
    if (src->pfd.revents & (G_IO_ERR | G_IO_HUP)) {
        src->error = true;
    }
    return FALSE;
}

gboolean wl_src_dispatch(GSource* base, GSourceFunc, gpointer) {
    auto* src = reinterpret_cast<WlEventSource*>(base);
    if (!src->display || src->error) return G_SOURCE_REMOVE;
    if (wl_display_dispatch_pending(src->display) < 0) {
        src->error = true;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

GSourceFuncs kWlSourceFuncs = {
    .prepare = wl_src_prepare,
    .check = wl_src_check,
    .dispatch = wl_src_dispatch,
    .finalize = nullptr,
    .closure_callback = nullptr,
    .closure_marshal = nullptr,
};

struct Instance {
    wbcffi_module* wb_obj = nullptr;
    void (*queue_update)(wbcffi_module*) = nullptr;

    // Config
    int icon_size = 20;
    int max_width_chars = 45;
    bool show_icon = true;
    std::string buttons_mode = "always"; // "always" | "maximized" | "never"
    std::string icon_theme_override;
    std::string filter_output;           // empty = global active window, else output name (e.g. "DP-1")

    // GTK widgets
    GtkWidget* root_box = nullptr;
    GtkWidget* btn_box = nullptr;
    GtkWidget* btn_close = nullptr;
    GtkWidget* btn_min = nullptr;
    GtkWidget* btn_max = nullptr;
    GtkWidget* title_event_box = nullptr;
    GtkWidget* icon_image = nullptr;
    GtkWidget* title_label = nullptr;

    GtkIconTheme* custom_theme = nullptr;
    gulong theme_changed_handler = 0;
    std::unordered_map<std::string, GdkPixbuf*> icon_cache;

    // Wayland state
    wl_display* wl_disp = nullptr;
    wl_registry* wl_reg = nullptr;
    wl_seat* wl_seat_obj = nullptr;
    zwlr_foreign_toplevel_manager_v1* mgr = nullptr;
    GSource* wl_source = nullptr;

    std::vector<std::unique_ptr<WlOutput>> wl_outputs;
    std::vector<std::unique_ptr<Toplevel>> toplevels;
    uint64_t focus_seq = 0;
    Toplevel* active = nullptr;
    bool active_is_focused = false;
    Toplevel* menu_target = nullptr;
    GtkWidget* popup_menu = nullptr;

    bool toplevel_matches_output(const Toplevel& t) const {
        if (filter_output.empty()) return true;
        for (const auto& out : wl_outputs) {
            if (out->name == filter_output && t.is_on_output(out->wl_out)) {
                return true;
            }
        }
        return false;
    }

    GtkIconTheme* active_icon_theme() {
        if (custom_theme) return custom_theme;
        return gtk_icon_theme_get_default();
    }

    void clear_icon_cache() {
        for (auto& [k, pb] : icon_cache) {
            if (pb) g_object_unref(pb);
        }
        icon_cache.clear();
    }

    GdkPixbuf* load_pixbuf_from_gicon(GIcon* gicon, int scale) {
        if (!gicon) return nullptr;
        GtkIconTheme* theme = active_icon_theme();
        GtkIconInfo* info = gtk_icon_theme_lookup_by_gicon_for_scale(
            theme, gicon, icon_size, scale,
            static_cast<GtkIconLookupFlags>(GTK_ICON_LOOKUP_FORCE_SIZE));
        if (!info) return nullptr;
        GdkPixbuf* pb = gtk_icon_info_load_icon(info, nullptr);
        g_object_unref(info);
        return pb;
    }

    GdkPixbuf* load_pixbuf_by_name(const std::string& name, int scale) {
        if (name.empty()) return nullptr;
        GtkIconTheme* theme = active_icon_theme();
        return gtk_icon_theme_load_icon_for_scale(
            theme, name.c_str(), icon_size, scale,
            static_cast<GtkIconLookupFlags>(GTK_ICON_LOOKUP_FORCE_SIZE), nullptr);
    }

    GdkPixbuf* resolve_app_icon(const std::string& app_id) {
        if (app_id.empty()) return nullptr;
        if (auto it = icon_cache.find(app_id); it != icon_cache.end()) {
            return it->second;
        }

        const int scale = gtk_widget_get_scale_factor(root_box);
        const std::string low = to_lower(app_id);
        GdkPixbuf* pb = nullptr;

        // 1. Try direct .desktop lookup
        std::string desktop_id = app_id + ".desktop";
        if (GDesktopAppInfo* dinfo = g_desktop_app_info_new(desktop_id.c_str())) {
            pb = load_pixbuf_from_gicon(g_app_info_get_icon(G_APP_INFO(dinfo)), scale);
            g_object_unref(dinfo);
        }

        // 2. Scan installed .desktop files by desktop ID / StartupWMClass / executable
        if (!pb) {
            GList* apps = g_app_info_get_all();
            GAppInfo* best = nullptr;
            int best_score = 0;

            for (GList* l = apps; l != nullptr; l = l->next) {
                auto* ai = G_APP_INFO(l->data);
                if (!G_IS_DESKTOP_APP_INFO(ai)) continue;
                auto* dai = G_DESKTOP_APP_INFO(ai);

                int score = 0;
                if (const char* id = g_app_info_get_id(ai)) {
                    std::string id_str = to_lower(id);
                    if (id_str.ends_with(".desktop")) {
                        id_str.resize(id_str.size() - 8);
                    }
                    if (id_str == low) score = std::max(score, 100);
                }
                if (const char* wm = g_desktop_app_info_get_startup_wm_class(dai)) {
                    if (to_lower(wm) == low) score = std::max(score, 90);
                }
                if (const char* exe = g_app_info_get_executable(ai)) {
                    const char* slash = std::strrchr(exe, '/');
                    std::string base = to_lower(slash ? slash + 1 : exe);
                    if (base == low) score = std::max(score, 70);
                }

                if (score > best_score) {
                    best_score = score;
                    best = ai;
                    if (score >= 100) break;
                }
            }

            if (best) {
                pb = load_pixbuf_from_gicon(g_app_info_get_icon(best), scale);
            }
            g_list_free_full(apps, g_object_unref);
        }

        // 3. Fallback: icon name directly in current theme
        if (!pb) pb = load_pixbuf_by_name(app_id, scale);
        if (!pb && low != app_id) pb = load_pixbuf_by_name(low, scale);

        // 4. Fallback: last segment of reverse-DNS app_id (e.g. org.gnome.Terminal -> terminal)
        if (!pb) {
            if (size_t dot = low.rfind('.'); dot != std::string::npos && dot + 1 < low.size()) {
                pb = load_pixbuf_by_name(low.substr(dot + 1), scale);
            }
        }

        icon_cache[app_id] = pb; // caches nullptr too to avoid repeated scans
        return pb;
    }

    void refresh_ui() {
        Toplevel* act = nullptr;
        bool focused = false;

        if (filter_output.empty()) {
            for (auto& t : toplevels) {
                if (t->activated && !t->minimized) {
                    act = t.get();
                    focused = true;
                    break;
                }
            }
        } else {
            // 1. Prefer the currently focused non-minimized window on this output
            for (auto& t : toplevels) {
                if (t->activated && !t->minimized && toplevel_matches_output(*t)) {
                    act = t.get();
                    focused = true;
                    break;
                }
            }
            // 2. Fallback: most recently active non-minimized window on this output
            //    (preferring maximized windows when focus_seq is tied at startup)
            if (!act) {
                for (auto& t : toplevels) {
                    if (t->minimized || !toplevel_matches_output(*t)) continue;
                    if (!act ||
                        t->last_active_seq > act->last_active_seq ||
                        (t->last_active_seq == act->last_active_seq && t->maximized && !act->maximized)) {
                        act = t.get();
                    }
                }
            }
        }

        active = act;
        active_is_focused = focused;

        if (!active) {
            gtk_widget_hide(root_box);
            return;
        }

        gtk_widget_show(root_box);

        GtkStyleContext* root_ctx = gtk_widget_get_style_context(root_box);
        if (active_is_focused) {
            gtk_style_context_remove_class(root_ctx, "inactive");
        } else {
            gtk_style_context_add_class(root_ctx, "inactive");
        }

        // Update buttons visibility & maximize state
        bool show_btns = (buttons_mode == "always") ||
                         (buttons_mode == "maximized" && active->maximized);
        if (show_btns) {
            gtk_widget_show(btn_box);
        } else {
            gtk_widget_hide(btn_box);
        }

        gtk_button_set_label(GTK_BUTTON(btn_max), active->maximized ? "❐" : "□");
        gtk_widget_set_tooltip_text(btn_max, active->maximized ? "Restore" : "Maximize");

        GtkStyleContext* max_ctx = gtk_widget_get_style_context(btn_max);
        if (active->maximized) {
            gtk_style_context_add_class(max_ctx, "maximized");
        } else {
            gtk_style_context_remove_class(max_ctx, "maximized");
        }

        // Update title & tooltip
        const std::string& label_text = !active->title.empty() ? active->title : active->app_id;
        gtk_label_set_text(GTK_LABEL(title_label), label_text.c_str());
        gtk_widget_set_tooltip_text(title_event_box, label_text.c_str());

        // Update icon
        if (show_icon) {
            GdkPixbuf* pb = resolve_app_icon(active->app_id);
            if (pb) {
                int scale = gtk_widget_get_scale_factor(root_box);
                cairo_surface_t* surf = gdk_cairo_surface_create_from_pixbuf(pb, scale, nullptr);
                gtk_image_set_from_surface(GTK_IMAGE(icon_image), surf);
                cairo_surface_destroy(surf);
                gtk_widget_show(icon_image);
            } else {
                gtk_widget_hide(icon_image);
            }
        } else {
            gtk_widget_hide(icon_image);
        }
    }

    void action_activate(Toplevel* target = nullptr) {
        Toplevel* t = target ? target : active;
        if (t && t->handle && wl_seat_obj) {
            zwlr_foreign_toplevel_handle_v1_activate(t->handle, wl_seat_obj);
            wl_display_flush(wl_disp);
        }
    }

    void action_close(Toplevel* target = nullptr) {
        Toplevel* t = target ? target : active;
        if (t && t->handle) {
            zwlr_foreign_toplevel_handle_v1_close(t->handle);
            wl_display_flush(wl_disp);
        }
    }

    void action_minimize(Toplevel* target = nullptr) {
        Toplevel* t = target ? target : active;
        if (t && t->handle) {
            zwlr_foreign_toplevel_handle_v1_set_minimized(t->handle);
            wl_display_flush(wl_disp);
        }
    }

    void action_toggle_maximize(Toplevel* target = nullptr) {
        Toplevel* t = target ? target : active;
        if (t && t->handle) {
            if (t->maximized) {
                zwlr_foreign_toplevel_handle_v1_unset_maximized(t->handle);
            } else {
                zwlr_foreign_toplevel_handle_v1_set_maximized(t->handle);
            }
            wl_display_flush(wl_disp);
        }
    }

    void action_toggle_fullscreen(Toplevel* target = nullptr) {
        Toplevel* t = target ? target : active;
        if (t && t->handle) {
            if (t->fullscreen) {
                zwlr_foreign_toplevel_handle_v1_unset_fullscreen(t->handle);
            } else {
                zwlr_foreign_toplevel_handle_v1_set_fullscreen(t->handle, nullptr);
            }
            wl_display_flush(wl_disp);
        }
    }

    void show_context_menu(GdkEventButton* event) {
        if (!active) return;

        if (popup_menu) {
            gtk_widget_destroy(popup_menu);
            popup_menu = nullptr;
        }
        menu_target = active;

        GtkWidget* menu = gtk_menu_new();
        gtk_widget_set_name(menu, "active-window-menu");
        popup_menu = menu;

        auto add_item = [&](const char* label, GCallback cb) {
            GtkWidget* item = gtk_menu_item_new_with_label(label);
            g_signal_connect_swapped(item, "activate", cb, this);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
        };

        add_item("Minimize", G_CALLBACK(+[](Instance* self) {
            self->action_minimize(self->menu_target);
        }));
        add_item(menu_target->maximized ? "Restore" : "Maximize",
                 G_CALLBACK(+[](Instance* self) {
            self->action_toggle_maximize(self->menu_target);
        }));
        add_item(menu_target->fullscreen ? "Exit Fullscreen" : "Fullscreen",
                 G_CALLBACK(+[](Instance* self) {
            self->action_toggle_fullscreen(self->menu_target);
        }));

        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        add_item("Close", G_CALLBACK(+[](Instance* self) {
            self->action_close(self->menu_target);
        }));

        gtk_widget_show_all(menu);
        gtk_menu_popup_at_pointer(GTK_MENU(menu), reinterpret_cast<GdkEvent*>(event));
    }

    ~Instance() {
        if (popup_menu) {
            gtk_widget_destroy(popup_menu);
            popup_menu = nullptr;
        }
        menu_target = nullptr;
        if (theme_changed_handler) {
            g_signal_handler_disconnect(active_icon_theme(), theme_changed_handler);
            theme_changed_handler = 0;
        }
        clear_icon_cache();
        if (custom_theme) {
            g_object_unref(custom_theme);
            custom_theme = nullptr;
        }
        if (wl_source) {
            g_source_destroy(wl_source);
            g_source_unref(wl_source);
            wl_source = nullptr;
        }
        toplevels.clear();
        wl_outputs.clear();
        if (mgr) {
            zwlr_foreign_toplevel_manager_v1_stop(mgr);
            zwlr_foreign_toplevel_manager_v1_destroy(mgr);
            mgr = nullptr;
        }
        if (wl_seat_obj) {
            wl_seat_destroy(wl_seat_obj);
            wl_seat_obj = nullptr;
        }
        if (wl_reg) {
            wl_registry_destroy(wl_reg);
            wl_reg = nullptr;
        }
        if (wl_disp) {
            wl_display_disconnect(wl_disp);
            wl_disp = nullptr;
        }
    }
};

// --- Wayland toplevel listeners ---

void handle_title(void* data, zwlr_foreign_toplevel_handle_v1*, const char* title) {
    auto* t = static_cast<Toplevel*>(data);
    t->pending_title = title ? title : "";
    t->has_pending_title = true;
}

void handle_app_id(void* data, zwlr_foreign_toplevel_handle_v1*, const char* app_id) {
    auto* t = static_cast<Toplevel*>(data);
    t->pending_app_id = app_id ? app_id : "";
    t->has_pending_app_id = true;
}

void handle_output_enter(void* data, zwlr_foreign_toplevel_handle_v1*, wl_output* output) {
    auto* t = static_cast<Toplevel*>(data);
    if (output && !t->is_on_output(output)) {
        t->outputs.push_back(output);
    }
}

void handle_output_leave(void* data, zwlr_foreign_toplevel_handle_v1*, wl_output* output) {
    auto* t = static_cast<Toplevel*>(data);
    t->outputs.erase(std::remove(t->outputs.begin(), t->outputs.end(), output), t->outputs.end());
}

void handle_state(void* data, zwlr_foreign_toplevel_handle_v1*, wl_array* states) {
    auto* t = static_cast<Toplevel*>(data);
    t->pending_activated = false;
    t->pending_maximized = false;
    t->pending_minimized = false;
    t->pending_fullscreen = false;

    const auto* entries = static_cast<const uint32_t*>(states->data);
    const size_t count = states->size / sizeof(uint32_t);
    for (size_t i = 0; i < count; ++i) {
        switch (entries[i]) {
            case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED:
                t->pending_maximized = true;
                break;
            case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED:
                t->pending_minimized = true;
                break;
            case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED:
                t->pending_activated = true;
                break;
            case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN:
                t->pending_fullscreen = true;
                break;
            default:
                break;
        }
    }
    t->has_pending_state = true;
}

void handle_done(void* data, zwlr_foreign_toplevel_handle_v1*) {
    auto* t = static_cast<Toplevel*>(data);
    if (t->has_pending_title) {
        t->title = std::move(t->pending_title);
        t->has_pending_title = false;
    }
    if (t->has_pending_app_id) {
        t->app_id = std::move(t->pending_app_id);
        t->has_pending_app_id = false;
    }
    if (t->has_pending_state) {
        t->activated = t->pending_activated;
        t->maximized = t->pending_maximized;
        t->minimized = t->pending_minimized;
        t->fullscreen = t->pending_fullscreen;
        if (t->activated) {
            t->last_active_seq = ++t->inst->focus_seq;
        }
        t->has_pending_state = false;
    }
    t->inst->refresh_ui();
}

void handle_closed(void* data, zwlr_foreign_toplevel_handle_v1*) {
    auto* t = static_cast<Toplevel*>(data);
    Instance* inst = t->inst;
    if (inst->menu_target == t) inst->menu_target = nullptr;
    if (inst->active == t) inst->active = nullptr;
    auto it = std::find_if(inst->toplevels.begin(), inst->toplevels.end(),
                           [t](const std::unique_ptr<Toplevel>& p) { return p.get() == t; });
    if (it != inst->toplevels.end()) {
        inst->toplevels.erase(it);
    }
    inst->refresh_ui();
}

void handle_parent(void*, zwlr_foreign_toplevel_handle_v1*, zwlr_foreign_toplevel_handle_v1*) {}

const zwlr_foreign_toplevel_handle_v1_listener kToplevelListener = {
    .title = handle_title,
    .app_id = handle_app_id,
    .output_enter = handle_output_enter,
    .output_leave = handle_output_leave,
    .state = handle_state,
    .done = handle_done,
    .closed = handle_closed,
    .parent = handle_parent,
};

void mgr_handle_toplevel(void* data, zwlr_foreign_toplevel_manager_v1*,
                         zwlr_foreign_toplevel_handle_v1* handle) {
    auto* inst = static_cast<Instance*>(data);
    auto t = std::make_unique<Toplevel>();
    t->inst = inst;
    t->handle = handle;
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &kToplevelListener, t.get());
    inst->toplevels.push_back(std::move(t));
}

void mgr_handle_finished(void* data, zwlr_foreign_toplevel_manager_v1*) {
    auto* inst = static_cast<Instance*>(data);
    inst->toplevels.clear();
    inst->refresh_ui();
}

const zwlr_foreign_toplevel_manager_v1_listener kManagerListener = {
    .toplevel = mgr_handle_toplevel,
    .finished = mgr_handle_finished,
};

void wl_output_geometry(void*, wl_output*, int32_t, int32_t, int32_t, int32_t,
                        int32_t, const char*, const char*, int32_t) {}
void wl_output_mode(void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {}
void wl_output_scale(void*, wl_output*, int32_t) {}
void wl_output_description(void*, wl_output*, const char*) {}

void wl_output_name(void* data, wl_output*, const char* name) {
    auto* out = static_cast<WlOutput*>(data);
    out->name = name ? name : "";
}

void wl_output_done(void* data, wl_output*) {
    auto* out = static_cast<WlOutput*>(data);
    out->inst->refresh_ui();
}

const wl_output_listener kWlOutputListener = {
    .geometry = wl_output_geometry,
    .mode = wl_output_mode,
    .done = wl_output_done,
    .scale = wl_output_scale,
    .name = wl_output_name,
    .description = wl_output_description,
};

void registry_global(void* data, wl_registry* reg, uint32_t id,
                     const char* interface, uint32_t version) {
    auto* inst = static_cast<Instance*>(data);
    if (std::strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
        uint32_t v = std::min<uint32_t>(version, 3);
        inst->mgr = static_cast<zwlr_foreign_toplevel_manager_v1*>(
            wl_registry_bind(reg, id, &zwlr_foreign_toplevel_manager_v1_interface, v));
        zwlr_foreign_toplevel_manager_v1_add_listener(inst->mgr, &kManagerListener, inst);
    } else if (std::strcmp(interface, wl_output_interface.name) == 0) {
        auto out = std::make_unique<WlOutput>();
        out->inst = inst;
        out->global_id = id;
        uint32_t v = std::min<uint32_t>(version, 4);
        out->wl_out = static_cast<wl_output*>(
            wl_registry_bind(reg, id, &wl_output_interface, v));
        wl_output_add_listener(out->wl_out, &kWlOutputListener, out.get());
        inst->wl_outputs.push_back(std::move(out));
    } else if (!inst->wl_seat_obj && std::strcmp(interface, wl_seat_interface.name) == 0) {
        uint32_t v = std::min<uint32_t>(version, 5);
        inst->wl_seat_obj = static_cast<wl_seat*>(
            wl_registry_bind(reg, id, &wl_seat_interface, v));
    }
}

void registry_global_remove(void* data, wl_registry*, uint32_t id) {
    auto* inst = static_cast<Instance*>(data);
    for (auto it = inst->wl_outputs.begin(); it != inst->wl_outputs.end(); ++it) {
        if ((*it)->global_id == id) {
            wl_output* removed = (*it)->wl_out;
            for (auto& t : inst->toplevels) {
                t->outputs.erase(std::remove(t->outputs.begin(), t->outputs.end(), removed),
                                 t->outputs.end());
            }
            inst->wl_outputs.erase(it);
            inst->refresh_ui();
            return;
        }
    }
}

const wl_registry_listener kRegistryListener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

// --- GTK callbacks ---

gboolean on_title_button_press(GtkWidget*, GdkEventButton* event, gpointer data) {
    auto* inst = static_cast<Instance*>(data);
    if (event->type == GDK_2BUTTON_PRESS && event->button == 1) {
        inst->action_toggle_maximize();
        return TRUE;
    }
    if (event->type == GDK_BUTTON_PRESS && event->button == 1) {
        if (!inst->active_is_focused) {
            inst->action_activate();
        }
        return TRUE;
    }
    if (event->type == GDK_BUTTON_PRESS && event->button == 2) {
        inst->action_close();
        return TRUE;
    }
    if (event->type == GDK_BUTTON_PRESS && event->button == 3) {
        inst->show_context_menu(event);
        return TRUE;
    }
    return FALSE;
}

void on_icon_theme_changed(GtkIconTheme*, gpointer data) {
    auto* inst = static_cast<Instance*>(data);
    inst->clear_icon_cache();
    inst->refresh_ui();
}

GtkWidget* make_win_button(const char* label, const char* css_name,
                           const char* css_class, const char* tooltip,
                           GCallback cb, Instance* inst) {
    GtkWidget* btn = gtk_button_new_with_label(label);
    gtk_widget_set_name(btn, css_name);
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(btn, FALSE);
    gtk_widget_set_tooltip_text(btn, tooltip);
    GtkStyleContext* ctx = gtk_widget_get_style_context(btn);
    gtk_style_context_add_class(ctx, "win-btn");
    gtk_style_context_add_class(ctx, css_class);
    g_signal_connect_swapped(btn, "clicked", cb, inst);
    return btn;
}

} // namespace

extern "C" {

const size_t wbcffi_version = 2;

void* wbcffi_init(const wbcffi_init_info* init_info,
                  const wbcffi_config_entry* config_entries,
                  size_t config_entries_len) {
    auto* inst = new Instance();
    inst->wb_obj = init_info->obj;
    inst->queue_update = init_info->queue_update;

    for (size_t i = 0; i < config_entries_len; ++i) {
        std::string key = config_entries[i].key ? config_entries[i].key : "";
        const char* val = config_entries[i].value;
        if (key == "icon-size" || key == "icon_size") {
            inst->icon_size = std::clamp(parse_json_int(val, 20), 12, 48);
        } else if (key == "max-length" || key == "max_length") {
            inst->max_width_chars = std::clamp(parse_json_int(val, 45), 10, 200);
        } else if (key == "show-icon" || key == "show_icon") {
            inst->show_icon = parse_json_bool(val, true);
        } else if (key == "buttons") {
            inst->buttons_mode = to_lower(unquote_json_string(val));
        } else if (key == "icon-theme" || key == "icon_theme") {
            inst->icon_theme_override = unquote_json_string(val);
        } else if (key == "output") {
            inst->filter_output = unquote_json_string(val);
        }
    }

    if (!inst->icon_theme_override.empty()) {
        inst->custom_theme = gtk_icon_theme_new();
        gtk_icon_theme_set_custom_theme(inst->custom_theme, inst->icon_theme_override.c_str());
    }
    inst->theme_changed_handler = g_signal_connect(
        inst->active_icon_theme(), "changed", G_CALLBACK(on_icon_theme_changed), inst);

    // Build GTK widget hierarchy
    GtkContainer* root = init_info->get_root_widget(init_info->obj);

    inst->root_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_name(inst->root_box, "active-window");

    // Window control buttons (close, minimize, maximize)
    inst->btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_name(inst->btn_box, "active-window-buttons");

    inst->btn_close = make_win_button(
        "×", "active-window-close", "close", "Close",
        G_CALLBACK(+[](Instance* s) { s->action_close(); }), inst);
    inst->btn_min = make_win_button(
        "–", "active-window-min", "min", "Minimize",
        G_CALLBACK(+[](Instance* s) { s->action_minimize(); }), inst);
    inst->btn_max = make_win_button(
        "□", "active-window-max", "max", "Maximize",
        G_CALLBACK(+[](Instance* s) { s->action_toggle_maximize(); }), inst);

    gtk_box_pack_start(GTK_BOX(inst->btn_box), inst->btn_close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(inst->btn_box), inst->btn_min, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(inst->btn_box), inst->btn_max, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(inst->root_box), inst->btn_box, FALSE, FALSE, 0);

    // Icon + Title inside an EventBox for double/middle/right clicks
    inst->title_event_box = gtk_event_box_new();
    gtk_widget_set_name(inst->title_event_box, "active-window-title-box");
    gtk_widget_add_events(inst->title_event_box, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(inst->title_event_box, "button-press-event",
                     G_CALLBACK(on_title_button_press), inst);

    GtkWidget* inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    inst->icon_image = gtk_image_new();
    gtk_widget_set_name(inst->icon_image, "active-window-icon");

    inst->title_label = gtk_label_new("");
    gtk_widget_set_name(inst->title_label, "active-window-title");
    gtk_label_set_ellipsize(GTK_LABEL(inst->title_label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(inst->title_label), inst->max_width_chars);
    gtk_label_set_xalign(GTK_LABEL(inst->title_label), 0.0f);

    gtk_box_pack_start(GTK_BOX(inner), inst->icon_image, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(inner), inst->title_label, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(inst->title_event_box), inner);
    gtk_box_pack_start(GTK_BOX(inst->root_box), inst->title_event_box, TRUE, TRUE, 0);

    gtk_container_add(root, inst->root_box);
    gtk_widget_show_all(inst->root_box);
    gtk_widget_hide(inst->root_box);

    // Connect to Wayland and attach to GLib main loop
    inst->wl_disp = wl_display_connect(nullptr);
    if (inst->wl_disp) {
        inst->wl_reg = wl_display_get_registry(inst->wl_disp);
        wl_registry_add_listener(inst->wl_reg, &kRegistryListener, inst);
        wl_display_roundtrip(inst->wl_disp);
        wl_display_roundtrip(inst->wl_disp);

        auto* src = reinterpret_cast<WlEventSource*>(
            g_source_new(&kWlSourceFuncs, sizeof(WlEventSource)));
        src->display = inst->wl_disp;
        src->error = false;
        src->pfd.fd = wl_display_get_fd(inst->wl_disp);
        src->pfd.events = static_cast<gushort>(G_IO_IN | G_IO_ERR | G_IO_HUP);
        src->pfd.revents = 0;
        g_source_add_poll(&src->base, &src->pfd);
        g_source_attach(&src->base, nullptr);
        inst->wl_source = &src->base;
    }

    return inst;
}

void wbcffi_deinit(void* instance) {
    delete static_cast<Instance*>(instance);
}

void wbcffi_update(void* instance) {
    if (auto* inst = static_cast<Instance*>(instance)) {
        inst->refresh_ui();
    }
}

void wbcffi_refresh(void*, int) {}
void wbcffi_doaction(void*, const char*) {}

} // extern "C"
