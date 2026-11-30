#include <stdio.h>
#include <string.h>

#include "client/gui.h"

static void submit_auth_action(fsp_gui_app_t *app, gui_auth_action_t action) {
    if (!app || app->closing || app->login_state.busy)
        return;

    const char *host = gtk_entry_get_text(GTK_ENTRY(app->entry_host));
    const char *port_str = gtk_entry_get_text(GTK_ENTRY(app->entry_port));
    const char *username = gtk_entry_get_text(GTK_ENTRY(app->entry_user));
    const char *password = gtk_entry_get_text(GTK_ENTRY(app->entry_pass));

    uint16_t port = 0;
    char err_msg[GUI_MSG_MAX];
    if (!gui_login_validate_input(action, host, port_str, username, password, &port, err_msg,
                                  sizeof(err_msg))) {
        gui_login_set_status(app, err_msg, GUI_STATUS_ERROR);
        return;
    }

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    while (*host == ' ' || *host == '\t' || *host == '\r' || *host == '\n') {
        ++host;
    }
    size_t hlen = strlen(host);
    while (hlen > 0 && (host[hlen - 1] == ' ' || host[hlen - 1] == '\t' || host[hlen - 1] == '\r' ||
                        host[hlen - 1] == '\n')) {
        --hlen;
    }
    if (hlen >= sizeof(cmd.arg1))
        hlen = sizeof(cmd.arg1) - 1;
    memcpy(cmd.arg1, host, hlen);
    cmd.arg1[hlen] = '\0';
    cmd.port = port;

    uint64_t req_id = client_net_post(app->net, &cmd);
    if (req_id == 0 || !gui_login_begin_request(&app->login_state, action, host, port, username,
                                                password, req_id)) {
        gui_login_set_status(app, "Không thể gửi yêu cầu kết nối tới luồng mạng.",
                             GUI_STATUS_ERROR);
        return;
    }

    gui_login_set_busy(app, true);
    char info[GUI_MSG_MAX + 64];
    snprintf(info, sizeof(info), "Đang kết nối tới %s:%u...", app->login_state.host,
             app->login_state.port);
    gui_login_set_status(app, info, GUI_STATUS_INFO);
}

static void on_login_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    submit_auth_action((fsp_gui_app_t *)user_data, GUI_AUTH_LOGIN);
}

static void on_register_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    submit_auth_action((fsp_gui_app_t *)user_data, GUI_AUTH_REGISTER);
}

static void on_entry_activate(GtkEntry *entry, gpointer user_data) {
    (void)entry;
    submit_auth_action((fsp_gui_app_t *)user_data, GUI_AUTH_LOGIN);
}

static gboolean on_login_delete_event(GtkWidget *widget, GdkEvent *event, gpointer user_data) {
    (void)widget;
    (void)event;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app) {
        app->closing = true;
    }
    gtk_main_quit();
    return TRUE;
}

void gui_login_set_busy(fsp_gui_app_t *app, bool busy) {
    if (!app)
        return;
    gboolean sensitive = busy ? FALSE : TRUE;
    gtk_widget_set_sensitive(app->entry_host, sensitive);
    gtk_widget_set_sensitive(app->entry_port, sensitive);
    gtk_widget_set_sensitive(app->entry_user, sensitive);
    gtk_widget_set_sensitive(app->entry_pass, sensitive);
    gtk_widget_set_sensitive(app->btn_login, sensitive);
    gtk_widget_set_sensitive(app->btn_register, sensitive);
}

void gui_login_set_status(fsp_gui_app_t *app, const char *msg, gui_status_kind_t kind) {
    if (!app || !app->lbl_login_status)
        return;
    if (!msg || msg[0] == '\0') {
        gtk_label_set_text(GTK_LABEL(app->lbl_login_status), "");
        return;
    }

    const char *color = "#455a64";
    if (kind == GUI_STATUS_ERROR) {
        color = "#c62828";
    } else if (kind == GUI_STATUS_SUCCESS) {
        color = "#2e7d32";
    }

    gchar *markup = g_markup_printf_escaped("<span foreground=\"%s\">%s</span>", color, msg);
    if (markup) {
        gtk_label_set_markup(GTK_LABEL(app->lbl_login_status), markup);
        g_free(markup);
    } else {
        gtk_label_set_text(GTK_LABEL(app->lbl_login_status), msg);
    }
}

void gui_login_create(fsp_gui_app_t *app) {
    if (!app)
        return;
    gui_login_state_init(&app->login_state);

    app->login_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app->login_window), "FSP Client - Đăng nhập");
    gtk_window_set_position(GTK_WINDOW(app->login_window), GTK_WIN_POS_CENTER);
    gtk_window_set_resizable(GTK_WINDOW(app->login_window), FALSE);
    gtk_container_set_border_width(GTK_CONTAINER(app->login_window), 16);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_container_add(GTK_CONTAINER(app->login_window), grid);

    GtkWidget *lbl_title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(lbl_title), "<b>FILE SHARING CLIENT - Đăng nhập</b>");
    gtk_widget_set_halign(lbl_title, GTK_ALIGN_CENTER);
    gtk_grid_attach(GTK_GRID(grid), lbl_title, 0, 0, 4, 1);

    GtkWidget *lbl_host = gtk_label_new("Server:");
    gtk_widget_set_halign(lbl_host, GTK_ALIGN_START);
    app->entry_host = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(app->entry_host), "127.0.0.1");
    gtk_entry_set_width_chars(GTK_ENTRY(app->entry_host), 20);
    gtk_widget_set_hexpand(app->entry_host, TRUE);

    GtkWidget *lbl_port = gtk_label_new("Port:");
    gtk_widget_set_halign(lbl_port, GTK_ALIGN_START);
    app->entry_port = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(app->entry_port), "8088");
    gtk_entry_set_width_chars(GTK_ENTRY(app->entry_port), 6);

    gtk_grid_attach(GTK_GRID(grid), lbl_host, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->entry_host, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), lbl_port, 2, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->entry_port, 3, 1, 1, 1);

    GtkWidget *lbl_user = gtk_label_new("Username:");
    gtk_widget_set_halign(lbl_user, GTK_ALIGN_START);
    app->entry_user = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(app->entry_user), 63);
    gtk_widget_set_hexpand(app->entry_user, TRUE);

    gtk_grid_attach(GTK_GRID(grid), lbl_user, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->entry_user, 1, 2, 3, 1);

    GtkWidget *lbl_pass = gtk_label_new("Password:");
    gtk_widget_set_halign(lbl_pass, GTK_ALIGN_START);
    app->entry_pass = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(app->entry_pass), FALSE);
    gtk_entry_set_invisible_char(GTK_ENTRY(app->entry_pass), '*');
    gtk_entry_set_max_length(GTK_ENTRY(app->entry_pass), 127);
    gtk_widget_set_hexpand(app->entry_pass, TRUE);

    gtk_grid_attach(GTK_GRID(grid), lbl_pass, 0, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->entry_pass, 1, 3, 3, 1);

    GtkWidget *btn_box = gtk_button_box_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_button_box_set_layout(GTK_BUTTON_BOX(btn_box), GTK_BUTTONBOX_CENTER);
    gtk_box_set_spacing(GTK_BOX(btn_box), 12);
    app->btn_login = gtk_button_new_with_label("Đăng nhập");
    app->btn_register = gtk_button_new_with_label("Đăng ký");
    gtk_container_add(GTK_CONTAINER(btn_box), app->btn_login);
    gtk_container_add(GTK_CONTAINER(btn_box), app->btn_register);
    gtk_grid_attach(GTK_GRID(grid), btn_box, 0, 4, 4, 1);

    app->lbl_login_status = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(app->lbl_login_status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(app->lbl_login_status), 46);
    gtk_widget_set_halign(app->lbl_login_status, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), app->lbl_login_status, 0, 5, 4, 1);

    g_signal_connect(app->btn_login, "clicked", G_CALLBACK(on_login_clicked), app);
    g_signal_connect(app->btn_register, "clicked", G_CALLBACK(on_register_clicked), app);
    g_signal_connect(app->entry_user, "activate", G_CALLBACK(on_entry_activate), app);
    g_signal_connect(app->entry_pass, "activate", G_CALLBACK(on_entry_activate), app);
    g_signal_connect(app->login_window, "delete-event", G_CALLBACK(on_login_delete_event), app);
}

void gui_login_show(fsp_gui_app_t *app, const char *status_msg, gui_status_kind_t kind) {
    if (!app || !app->login_window)
        return;
    gui_login_state_init(&app->login_state);
    gui_login_set_busy(app, false);
    gui_login_set_status(app, status_msg, kind);
    gtk_widget_show_all(app->login_window);
    gtk_window_present(GTK_WINDOW(app->login_window));
    gtk_widget_grab_focus(app->entry_user);
}

void gui_login_on_net_event(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev)
        return;

    client_cmd_t next_cmd;
    char msg[GUI_MSG_MAX];
    gui_login_outcome_t outcome =
        gui_login_handle_event(&app->login_state, ev, &next_cmd, msg, sizeof(msg));

    switch (outcome) {
        case GUI_LOGIN_OUTCOME_IGNORE:
            return;

        case GUI_LOGIN_OUTCOME_SEND_AUTH: {
            uint64_t auth_id = client_net_post(app->net, &next_cmd);
            gui_login_set_auth_req_id(&app->login_state, auth_id);
            if (auth_id == 0) {
                gui_login_set_busy(app, false);
                gui_login_set_status(app, "Không thể gửi yêu cầu xác thực tới luồng mạng.",
                                     GUI_STATUS_ERROR);
                return;
            }
            gui_login_set_status(app, msg, GUI_STATUS_INFO);
            return;
        }

        case GUI_LOGIN_OUTCOME_REGISTER_OK:
            gui_login_set_busy(app, false);
            gui_login_set_status(app, msg, GUI_STATUS_SUCCESS);
            return;

        case GUI_LOGIN_OUTCOME_LOGIN_OK:
            gui_login_set_busy(app, false);
            gtk_entry_set_text(GTK_ENTRY(app->entry_pass), "");
            gtk_widget_hide(app->login_window);
            gui_main_show_session(app, app->login_state.username, app->login_state.host,
                                  app->login_state.port, ev->path[0] ? ev->path : "/");
            return;

        case GUI_LOGIN_OUTCOME_ERROR:
            gui_login_set_busy(app, false);
            gui_login_set_status(app, msg, GUI_STATUS_ERROR);
            return;
    }
}
