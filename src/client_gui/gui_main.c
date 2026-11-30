#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "client/gui.h"

typedef struct {
    fsp_gui_app_t *app;
    client_net_event_t *ev;
} gui_idle_payload_t;

static gboolean gui_on_net_event_idle(gpointer user_data) {
    gui_idle_payload_t *payload = (gui_idle_payload_t *)user_data;
    if (payload) {
        if (payload->app && !payload->app->closing && payload->ev) {
            gui_login_on_net_event(payload->app, payload->ev);
            gui_main_on_net_event(payload->app, payload->ev);
        }
        client_net_event_free(payload->ev);
        free(payload);
    }
    return G_SOURCE_REMOVE;
}

static void gui_net_dispatch(client_net_event_t *ev, void *ui_ctx) {
    fsp_gui_app_t *app = (fsp_gui_app_t *)ui_ctx;
    if (!app || app->closing) {
        client_net_event_free(ev);
        return;
    }

    gui_idle_payload_t *payload = malloc(sizeof(*payload));
    if (!payload) {
        client_net_event_free(ev);
        return;
    }
    payload->app = app;
    payload->ev = ev;

    if (g_idle_add(gui_on_net_event_idle, payload) == 0) {
        client_net_event_free(ev);
        free(payload);
    }
}

static void on_logout_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->logout_req_id != 0)
        return;

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGOUT;
    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->logout_req_id = id;
        gtk_widget_set_sensitive(app->btn_logout, FALSE);
    }
}

static gboolean on_main_delete_event(GtkWidget *widget, GdkEvent *event, gpointer user_data) {
    (void)widget;
    (void)event;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app) {
        app->closing = true;
    }
    gtk_main_quit();
    return TRUE;
}

void gui_main_create(fsp_gui_app_t *app) {
    if (!app)
        return;

    app->main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app->main_window), "FSP Client");
    gtk_window_set_default_size(GTK_WINDOW(app->main_window), 640, 300);
    gtk_window_set_position(GTK_WINDOW(app->main_window), GTK_WIN_POS_CENTER);
    gtk_container_set_border_width(GTK_CONTAINER(app->main_window), 12);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_add(GTK_CONTAINER(app->main_window), vbox);

    GtkWidget *top_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->lbl_conn_info = gtk_label_new("Chưa kết nối");
    gtk_widget_set_halign(app->lbl_conn_info, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(top_bar), app->lbl_conn_info, TRUE, TRUE, 0);

    app->btn_logout = gtk_button_new_with_label("Đăng xuất");
    gtk_box_pack_end(GTK_BOX(top_bar), app->btn_logout, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), top_bar, FALSE, FALSE, 0);

    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(vbox), sep, FALSE, FALSE, 0);

    GtkWidget *lbl_body = gtk_label_new(
        "Đã đăng nhập thành công.\n"
        "Khung quản lý tệp 2 ngăn (Local / Remote) sẽ được hoàn thiện ở WBS M4.4.");
    gtk_label_set_justify(GTK_LABEL(lbl_body), GTK_JUSTIFY_CENTER);
    gtk_box_pack_start(GTK_BOX(vbox), lbl_body, TRUE, TRUE, 0);

    g_signal_connect(app->btn_logout, "clicked", G_CALLBACK(on_logout_clicked), app);
    g_signal_connect(app->main_window, "delete-event", G_CALLBACK(on_main_delete_event), app);
}

void gui_main_show_session(fsp_gui_app_t *app, const char *username, const char *host,
                           uint16_t port, const char *cwd) {
    if (!app || !app->main_window)
        return;

    snprintf(app->current_user, sizeof(app->current_user), "%s", username ? username : "");
    snprintf(app->connected_host, sizeof(app->connected_host), "%s", host ? host : "");
    app->connected_port = port;
    snprintf(app->remote_cwd, sizeof(app->remote_cwd), "%s", (cwd && cwd[0]) ? cwd : "/");
    app->logout_req_id = 0;

    char header[sizeof(app->current_user) + sizeof(app->connected_host) + sizeof(app->remote_cwd) +
                64];
    snprintf(header, sizeof(header), "Đã kết nối: %s@%s:%u  (Thư mục: %s)", app->current_user,
             app->connected_host, app->connected_port, app->remote_cwd);
    gtk_label_set_text(GTK_LABEL(app->lbl_conn_info), header);
    gtk_widget_set_sensitive(app->btn_logout, TRUE);

    gtk_widget_show_all(app->main_window);
    gtk_window_present(GTK_WINDOW(app->main_window));
}

void gui_main_on_net_event(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev || ev->ev_type != CLIENT_EV_RESULT)
        return;

    if (ev->cmd_type == CMD_LOGOUT && app->logout_req_id != 0 && ev->req_id == app->logout_req_id) {
        app->logout_req_id = 0;
        gtk_widget_set_sensitive(app->btn_logout, TRUE);

        client_cmd_t disc;
        memset(&disc, 0, sizeof(disc));
        disc.type = CMD_DISCONNECT;
        client_net_post(app->net, &disc);

        gtk_widget_hide(app->main_window);
        gui_login_show(app, "Đã đăng xuất.", GUI_STATUS_INFO);
    }
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);

    fsp_gui_app_t app;
    memset(&app, 0, sizeof(app));

    app.net = client_net_start(gui_net_dispatch, &app);
    if (!app.net) {
        fprintf(stderr, "Khong the khoi dong luong mang FSP client.\n");
        return 1;
    }

    gui_login_create(&app);
    gui_main_create(&app);
    gui_login_show(&app, NULL, GUI_STATUS_INFO);

    gtk_main();

    app.closing = true;
    client_net_stop(app.net);
    while (g_main_context_iteration(NULL, FALSE)) {
    }

    if (app.main_window)
        gtk_widget_destroy(app.main_window);
    if (app.login_window)
        gtk_widget_destroy(app.login_window);
    return 0;
}
