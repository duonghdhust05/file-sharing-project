#include <gdk/gdkkeysyms.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "client/gui.h"

#define LOCAL_MAX_ENTRIES 1024

enum { LOCAL_COL_NAME = 0, LOCAL_COL_DISPLAY, LOCAL_COL_SIZE, LOCAL_COL_IS_DIR, LOCAL_NUM_COLS };

enum {
    REM_COL_NAME = 0,
    REM_COL_DISPLAY,
    REM_COL_SIZE,
    REM_COL_PERM,
    REM_COL_LEVEL,
    REM_COL_IS_DIR,
    REM_NUM_COLS
};

enum {
    QUEUE_COL_DIR = 0,
    QUEUE_COL_NAME,
    QUEUE_COL_PERCENT,
    QUEUE_COL_STATUS,
    QUEUE_COL_REQ_ID,
    QUEUE_NUM_COLS
};

typedef struct {
    fsp_gui_app_t *app;
    client_net_event_t *ev;
} gui_idle_payload_t;

/* ---- Tiện ích hộp thoại, hàng đợi truyền & nhật ký cục bộ ---- */

static void rebuild_queue_store(fsp_gui_app_t *app) {
    if (!app || !app->store_queue)
        return;
    gtk_list_store_clear(app->store_queue);
    for (size_t i = 0; i < app->transfer_queue.count; ++i) {
        const gui_transfer_item_t *it = &app->transfer_queue.items[i];
        GtkTreeIter iter;
        gtk_list_store_append(app->store_queue, &iter);
        gtk_list_store_set(
            app->store_queue, &iter, QUEUE_COL_DIR,
            fsp_i18n_tr(app->lang, it->is_upload ? FSP_MSG_DIR_UP : FSP_MSG_DIR_DOWN),
            QUEUE_COL_NAME, it->name, QUEUE_COL_PERCENT, it->percent, QUEUE_COL_STATUS,
            it->status_text, QUEUE_COL_REQ_ID, (guint64)it->req_id, -1);
    }
}

static void update_queue_row(fsp_gui_app_t *app, uint64_t req_id, const gui_transfer_item_t *it) {
    if (!app || !app->store_queue || !it || req_id == 0)
        return;

    GtkTreeModel *model = GTK_TREE_MODEL(app->store_queue);
    GtkTreeIter iter;
    gboolean valid = gtk_tree_model_get_iter_first(model, &iter);
    while (valid) {
        guint64 row_id = 0;
        gtk_tree_model_get(model, &iter, QUEUE_COL_REQ_ID, &row_id, -1);
        if (row_id == (guint64)req_id) {
            gtk_list_store_set(app->store_queue, &iter, QUEUE_COL_PERCENT, it->percent,
                               QUEUE_COL_STATUS, it->status_text, -1);
            return;
        }
        valid = gtk_tree_model_iter_next(model, &iter);
    }
}

static void handle_session_expired(fsp_gui_app_t *app, const char *err_msg) {
    if (!app)
        return;
    gui_dialogs_close_all(app);
    gui_main_state_reset_pending(&app->main_state);
    app->current_user[0] = '\0';
    client_cmd_t disc;
    memset(&disc, 0, sizeof(disc));
    disc.type = CMD_DISCONNECT;
    client_net_post(app->net, &disc);
    gtk_widget_hide(app->main_window);
    gui_login_show(app, err_msg, GUI_STATUS_ERROR);
}

static bool prompt_text_dialog(fsp_gui_app_t *app, GtkWindow *parent, const char *title,
                               const char *label_text, const char *initial, char *out,
                               size_t out_size) {
    if (!out || out_size == 0)
        return false;
    out[0] = '\0';
    fsp_lang_t lang = app ? app->lang : FSP_LANG_EN;

    GtkWidget *dlg =
        gtk_dialog_new_with_buttons(title ? title : fsp_i18n_tr(lang, FSP_MSG_DLG_NOTICE_TITLE),
                                    parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                    fsp_i18n_tr(lang, FSP_MSG_PERM_BTN_CANCEL), GTK_RESPONSE_CANCEL,
                                    fsp_i18n_tr(lang, FSP_MSG_BTN_OK), GTK_RESPONSE_OK, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_container_add(GTK_CONTAINER(content), box);

    GtkWidget *lbl = gtk_label_new(label_text ? label_text : "");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);

    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    if (initial)
        gtk_entry_set_text(GTK_ENTRY(entry), initial);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);

    gtk_widget_show_all(dlg);
    gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
    bool accepted = false;
    if (resp == GTK_RESPONSE_OK) {
        const char *txt = gtk_entry_get_text(GTK_ENTRY(entry));
        if (txt && txt[0] != '\0') {
            snprintf(out, out_size, "%s", txt);
            accepted = true;
        }
    }
    gtk_widget_destroy(dlg);
    return accepted;
}

static bool confirm_dialog(GtkWindow *parent, const char *title, const char *msg) {
    GtkWidget *dlg = gtk_message_dialog_new(
        parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_YES_NO, "%s", msg ? msg : "Confirm?");
    if (title)
        gtk_window_set_title(GTK_WINDOW(dlg), title);
    gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    return resp == GTK_RESPONSE_YES;
}

static void append_log(fsp_gui_app_t *app, const char *line) {
    if (!app || !app->txt_log || !line || line[0] == '\0')
        return;

    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->txt_log));
    GtkTextIter end_iter;
    gtk_text_buffer_get_end_iter(buf, &end_iter);
    if (gtk_text_buffer_get_char_count(buf) > 0) {
        gtk_text_buffer_insert(buf, &end_iter, "\n", 1);
    }
    gtk_text_buffer_insert(buf, &end_iter, line, -1);

    GtkTextMark *mark = gtk_text_buffer_get_insert(buf);
    gtk_text_buffer_place_cursor(buf, &end_iter);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(app->txt_log), mark);
}

static void update_header_label(fsp_gui_app_t *app) {
    if (!app || !app->lbl_conn_info)
        return;
    if (app->current_user[0] == '\0') {
        gtk_label_set_text(GTK_LABEL(app->lbl_conn_info),
                           fsp_i18n_tr(app->lang, FSP_MSG_NOT_CONNECTED));
        return;
    }
    char header[GUI_USER_MAX + GUI_HOST_MAX + GUI_PATH_MAX + 96];
    snprintf(header, sizeof(header), fsp_i18n_tr(app->lang, FSP_MSG_CONNECTED_HEADER_FMT),
             app->current_user, app->connected_host, app->connected_port,
             app->main_state.remote_cwd);
    gtk_label_set_text(GTK_LABEL(app->lbl_conn_info), header);
}

static bool tree_has_selection(GtkWidget *tree) {
    if (!tree)
        return false;
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    return sel && gtk_tree_selection_get_selected(sel, NULL, NULL);
}

static void sync_buttons_sensitivity(fsp_gui_app_t *app) {
    if (!app)
        return;
    gboolean nav_en = !app->main_state.nav_busy && app->logout_req_id == 0;
    gboolean op_en = !app->main_state.op_busy && app->logout_req_id == 0;
    gboolean local_sel = tree_has_selection(app->tree_local);
    gboolean remote_sel = tree_has_selection(app->tree_remote);

    if (app->btn_refresh)
        gtk_widget_set_sensitive(app->btn_refresh, nav_en);
    if (app->btn_remote_up)
        gtk_widget_set_sensitive(app->btn_remote_up, nav_en);
    if (app->btn_remote_home)
        gtk_widget_set_sensitive(app->btn_remote_home, nav_en);
    if (app->entry_remote_path)
        gtk_widget_set_sensitive(app->entry_remote_path, nav_en);

    if (app->btn_upload)
        gtk_widget_set_sensitive(app->btn_upload, op_en && local_sel);
    if (app->btn_download)
        gtk_widget_set_sensitive(app->btn_download, op_en && remote_sel);
    if (app->btn_mkdir)
        gtk_widget_set_sensitive(app->btn_mkdir, op_en);
    if (app->btn_rename)
        gtk_widget_set_sensitive(app->btn_rename, op_en && remote_sel);
    if (app->btn_copy)
        gtk_widget_set_sensitive(app->btn_copy, op_en && remote_sel);
    if (app->btn_move)
        gtk_widget_set_sensitive(app->btn_move, op_en && remote_sel);
    if (app->btn_delete)
        gtk_widget_set_sensitive(app->btn_delete, op_en && remote_sel);
    if (app->btn_perm)
        gtk_widget_set_sensitive(app->btn_perm, op_en && app->perm_get_req_id == 0 && remote_sel);
    if (app->btn_search)
        gtk_widget_set_sensitive(app->btn_search, app->logout_req_id == 0);
}

static gboolean on_tree_button_press(GtkWidget *widget, GdkEventButton *event, gpointer user_data) {
    (void)user_data;
    if (!widget || !event || event->type != GDK_BUTTON_PRESS || event->button != 1)
        return FALSE;
    GtkTreePath *path = NULL;
    if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(widget), (gint)event->x, (gint)event->y, &path,
                                       NULL, NULL, NULL)) {
        GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(widget));
        if (sel)
            gtk_tree_selection_unselect_all(sel);
        return FALSE;
    }
    gtk_tree_path_free(path);
    return FALSE;
}

static gboolean on_tree_key_press(GtkWidget *widget, GdkEventKey *event, gpointer user_data) {
    (void)user_data;
    if (!widget || !event || event->keyval != GDK_KEY_Escape)
        return FALSE;
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(widget));
    if (sel)
        gtk_tree_selection_unselect_all(sel);
    return TRUE;
}

static void on_tree_selection_changed(GtkTreeSelection *sel, gpointer user_data) {
    (void)sel;
    sync_buttons_sensitivity((fsp_gui_app_t *)user_data);
}

static void refresh_local_pane(fsp_gui_app_t *app) {
    if (!app || !app->store_local)
        return;

    gui_local_entry_t *entries = calloc(LOCAL_MAX_ENTRIES, sizeof(*entries));
    if (!entries)
        return;

    size_t count = 0;
    if (gui_local_list_dir(app->main_state.local_cwd, entries, LOCAL_MAX_ENTRIES, &count) != 0) {
        free(entries);
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_LOCAL_DIR_ERR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_LOCAL_DIR_ERR));
        return;
    }

    gtk_list_store_clear(app->store_local);
    for (size_t i = 0; i < count; ++i) {
        char display[GUI_NAME_MAX + 4];
        if (entries[i].is_dir) {
            snprintf(display, sizeof(display), "%s/", entries[i].name);
        } else {
            snprintf(display, sizeof(display), "%s", entries[i].name);
        }
        char size_str[32];
        gui_format_size(entries[i].is_dir, entries[i].size, size_str, sizeof(size_str));

        GtkTreeIter iter;
        gtk_list_store_append(app->store_local, &iter);
        gtk_list_store_set(app->store_local, &iter, LOCAL_COL_NAME, entries[i].name,
                           LOCAL_COL_DISPLAY, display, LOCAL_COL_SIZE, size_str, LOCAL_COL_IS_DIR,
                           entries[i].is_dir ? TRUE : FALSE, -1);
    }

    if (app->entry_local_path) {
        gtk_entry_set_text(GTK_ENTRY(app->entry_local_path), app->main_state.local_cwd);
    }
    free(entries);
}

static void request_remote_list(fsp_gui_app_t *app, const char *path) {
    if (!app || app->closing || app->main_state.nav_busy)
        return;

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LIST;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s",
             (path && path[0] != '\0') ? path : app->main_state.remote_cwd);

    uint64_t id = client_net_post(app->net, &cmd);
    if (gui_main_begin_nav(&app->main_state, CMD_LIST, id)) {
        sync_buttons_sensitivity(app);
    } else {
        char err[256], line[320];
        fsp_i18n_format_error(app->lang, FSP_ERR_CTX_GENERAL, -1, NULL, err, sizeof(err));
        snprintf(line, sizeof(line), fsp_i18n_tr(app->lang, FSP_MSG_LOG_ERR_FMT), "DIR_LIST", -1,
                 err);
        append_log(app, line);
    }
}

static void request_remote_cd(fsp_gui_app_t *app, const char *target_path) {
    if (!app || app->closing || !target_path || target_path[0] == '\0' || app->main_state.nav_busy)
        return;

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CD;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", target_path);

    uint64_t id = client_net_post(app->net, &cmd);
    if (gui_main_begin_nav(&app->main_state, CMD_CD, id)) {
        sync_buttons_sensitivity(app);
    } else {
        char err[256], line[320];
        fsp_i18n_format_error(app->lang, FSP_ERR_CTX_GENERAL, -1, NULL, err, sizeof(err));
        snprintf(line, sizeof(line), fsp_i18n_tr(app->lang, FSP_MSG_LOG_ERR_FMT), "CD", -1, err);
        append_log(app, line);
    }
}

/* ---- Callbacks cầu nối g_idle_add (NFR-F1) ---- */

static gboolean gui_on_net_event_idle(gpointer user_data) {
    gui_idle_payload_t *payload = (gui_idle_payload_t *)user_data;
    if (payload) {
        if (payload->app && !atomic_load(&payload->app->closing) && payload->ev) {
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
    if (!app || atomic_load(&app->closing)) {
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

void gui_main_request_remote_list(fsp_gui_app_t *app) {
    if (!app)
        return;
    request_remote_list(app, app->main_state.remote_cwd);
}

void gui_main_start_download(fsp_gui_app_t *app, const char *remote_path, bool is_dir) {
    if (!app || app->closing || !remote_path || remote_path[0] == '\0')
        return;
    if (app->main_state.op_busy) {
        GtkWindow *parent =
            app->search_dialog ? GTK_WINDOW(app->search_dialog) : GTK_WINDOW(app->main_window);
        gui_dialog_show_error(parent, fsp_i18n_tr(app->lang, FSP_MSG_DLG_BUSY_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_BUSY_TRANSFER));
        return;
    }

    char base[GUI_NAME_MAX];
    gui_path_basename(remote_path, base, sizeof(base));
    if (base[0] == '\0' || strcmp(base, "/") == 0)
        return;

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = is_dir ? CMD_DOWNLOAD_DIR : CMD_DOWNLOAD;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", remote_path);
    gui_path_join(app->main_state.local_cwd, base, cmd.arg2, sizeof(cmd.arg2));

    uint64_t id = client_net_post(app->net, &cmd);
    if (gui_main_begin_op(&app->main_state, id)) {
        if (gui_transfer_queue_add_lang(&app->transfer_queue, id, false, is_dir, base, app->lang) >=
            0) {
            rebuild_queue_store(app);
        }
        char log_msg[GUI_PATH_MAX + 64];
        snprintf(log_msg, sizeof(log_msg), "> %s %s ...", is_dir ? "DOWNLOAD_DIR" : "DOWNLOAD",
                 cmd.arg1);
        append_log(app, log_msg);
        sync_buttons_sensitivity(app);
    } else {
        GtkWindow *parent =
            app->search_dialog ? GTK_WINDOW(app->search_dialog) : GTK_WINDOW(app->main_window);
        gui_dialog_show_error(parent, fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NET_DOWNLOAD_ERR));
    }
}

/* ---- Callbacks UI: Top Bar ---- */

static void on_search_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing)
        return;
    gui_dialog_search_open(app);
}

static void on_refresh_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing)
        return;
    refresh_local_pane(app);
    request_remote_list(app, app->main_state.remote_cwd);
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
        sync_buttons_sensitivity(app);
    }
}

/* ---- Callbacks UI: Ngăn Local ---- */

static bool try_change_local_dir(fsp_gui_app_t *app, const char *target_dir) {
    gui_local_entry_t dummy[1];
    size_t cnt = 0;
    if (gui_local_list_dir(target_dir, dummy, 1, &cnt) != 0) {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_LOCAL_DIR_ERR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_LOCAL_DIR_ERR));
        return false;
    }
    snprintf(app->main_state.local_cwd, sizeof(app->main_state.local_cwd), "%s", target_dir);
    refresh_local_pane(app);
    return true;
}

static void on_local_path_activate(GtkEntry *entry, gpointer user_data) {
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app)
        return;
    const char *txt = gtk_entry_get_text(entry);
    if (!txt || txt[0] == '\0')
        return;

    if (!try_change_local_dir(app, txt)) {
        gtk_entry_set_text(entry, app->main_state.local_cwd);
    }
}

static void on_local_up_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app)
        return;
    char parent[GUI_PATH_MAX];
    gui_path_parent(app->main_state.local_cwd, parent, sizeof(parent));
    (void)try_change_local_dir(app, parent);
}

static void on_local_row_activated(GtkTreeView *tree, GtkTreePath *path, GtkTreeViewColumn *col,
                                   gpointer user_data) {
    (void)col;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app)
        return;

    GtkTreeModel *model = gtk_tree_view_get_model(tree);
    GtkTreeIter iter;
    if (!gtk_tree_model_get_iter(model, &iter, path))
        return;

    gchar *name = NULL;
    gboolean is_dir = FALSE;
    gtk_tree_model_get(model, &iter, LOCAL_COL_NAME, &name, LOCAL_COL_IS_DIR, &is_dir, -1);
    if (is_dir && name && name[0] != '\0') {
        char next_dir[GUI_PATH_MAX];
        gui_path_join(app->main_state.local_cwd, name, next_dir, sizeof(next_dir));
        (void)try_change_local_dir(app, next_dir);
    }
    g_free(name);
}

static void on_upload_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->main_state.op_busy)
        return;

    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->tree_local));
    GtkTreeModel *model = NULL;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_SELECT_UPLOAD));
        return;
    }

    gchar *name = NULL;
    gboolean is_dir = FALSE;
    gtk_tree_model_get(model, &iter, LOCAL_COL_NAME, &name, LOCAL_COL_IS_DIR, &is_dir, -1);
    if (!name || name[0] == '\0') {
        g_free(name);
        return;
    }

    char item_name[GUI_NAME_MAX];
    snprintf(item_name, sizeof(item_name), "%s", name);
    g_free(name);

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = is_dir ? CMD_UPLOAD_DIR : CMD_UPLOAD;
    gui_path_join(app->main_state.local_cwd, item_name, cmd.arg1, sizeof(cmd.arg1));
    gui_path_join(app->main_state.remote_cwd, item_name, cmd.arg2, sizeof(cmd.arg2));

    uint64_t id = client_net_post(app->net, &cmd);
    if (gui_main_begin_op(&app->main_state, id)) {
        if (gui_transfer_queue_add_lang(&app->transfer_queue, id, true, is_dir != FALSE, item_name,
                                        app->lang) >= 0) {
            rebuild_queue_store(app);
        }
        char log_msg[GUI_PATH_MAX + 64];
        snprintf(log_msg, sizeof(log_msg), "> %s %s ...", is_dir ? "UPLOAD_DIR" : "UPLOAD",
                 cmd.arg2);
        append_log(app, log_msg);
        sync_buttons_sensitivity(app);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NET_UPLOAD_ERR));
    }
}

/* ---- Callbacks UI: Ngăn Remote ---- */

static bool get_selected_remote(fsp_gui_app_t *app, char *out_name, size_t out_size,
                                bool *out_is_dir) {
    if (!app || !app->tree_remote)
        return false;
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->tree_remote));
    GtkTreeModel *model = NULL;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter))
        return false;

    gchar *name = NULL;
    gboolean is_dir = FALSE;
    gtk_tree_model_get(model, &iter, REM_COL_NAME, &name, REM_COL_IS_DIR, &is_dir, -1);
    if (!name || name[0] == '\0') {
        g_free(name);
        return false;
    }
    snprintf(out_name, out_size, "%s", name);
    if (out_is_dir)
        *out_is_dir = (is_dir != FALSE);
    g_free(name);
    return true;
}

static void on_remote_path_activate(GtkEntry *entry, gpointer user_data) {
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app)
        return;
    const char *txt = gtk_entry_get_text(entry);
    if (!txt || txt[0] == '\0')
        return;
    request_remote_cd(app, txt);
}

static void on_remote_up_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app)
        return;
    char parent[GUI_PATH_MAX];
    gui_path_parent(app->main_state.remote_cwd, parent, sizeof(parent));
    request_remote_cd(app, parent);
}

static void on_remote_home_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->main_state.remote_home[0] == '\0')
        return;
    request_remote_cd(app, app->main_state.remote_home);
}

static void on_remote_row_activated(GtkTreeView *tree, GtkTreePath *path, GtkTreeViewColumn *col,
                                    gpointer user_data) {
    (void)col;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->main_state.nav_busy)
        return;

    GtkTreeModel *model = gtk_tree_view_get_model(tree);
    GtkTreeIter iter;
    if (!gtk_tree_model_get_iter(model, &iter, path))
        return;

    gchar *name = NULL;
    gboolean is_dir = FALSE;
    gtk_tree_model_get(model, &iter, REM_COL_NAME, &name, REM_COL_IS_DIR, &is_dir, -1);
    if (is_dir && name && name[0] != '\0') {
        char next_dir[GUI_PATH_MAX];
        gui_path_join(app->main_state.remote_cwd, name, next_dir, sizeof(next_dir));
        request_remote_cd(app, next_dir);
    }
    g_free(name);
}

static void on_download_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->main_state.op_busy)
        return;

    char name[GUI_NAME_MAX];
    bool is_dir = false;
    if (!get_selected_remote(app, name, sizeof(name), &is_dir)) {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_SELECT_DOWNLOAD));
        return;
    }

    char remote_path[GUI_PATH_MAX];
    gui_path_join(app->main_state.remote_cwd, name, remote_path, sizeof(remote_path));
    gui_main_start_download(app, remote_path, is_dir);
}

static void on_mkdir_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->main_state.op_busy)
        return;

    char folder_name[GUI_NAME_MAX];
    if (!prompt_text_dialog(app, GTK_WINDOW(app->main_window),
                            fsp_i18n_tr(app->lang, FSP_MSG_DLG_MKDIR_TITLE),
                            fsp_i18n_tr(app->lang, FSP_MSG_DLG_MKDIR_PROMPT), NULL, folder_name,
                            sizeof(folder_name))) {
        return;
    }

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_MKDIR;
    gui_path_join(app->main_state.remote_cwd, folder_name, cmd.arg1, sizeof(cmd.arg1));

    uint64_t id = client_net_post(app->net, &cmd);
    if (gui_main_begin_op(&app->main_state, id)) {
        sync_buttons_sensitivity(app);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NET_MKDIR_ERR));
    }
}

static void on_rename_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->main_state.op_busy)
        return;

    char old_name[GUI_NAME_MAX];
    bool is_dir = false;
    if (!get_selected_remote(app, old_name, sizeof(old_name), &is_dir)) {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_SELECT_RENAME));
        return;
    }

    char new_name[GUI_NAME_MAX];
    if (!prompt_text_dialog(app, GTK_WINDOW(app->main_window),
                            fsp_i18n_tr(app->lang, FSP_MSG_DLG_RENAME_TITLE),
                            fsp_i18n_tr(app->lang, FSP_MSG_DLG_RENAME_PROMPT), old_name, new_name,
                            sizeof(new_name))) {
        return;
    }
    if (strcmp(old_name, new_name) == 0)
        return;

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_RENAME;
    gui_path_join(app->main_state.remote_cwd, old_name, cmd.arg1, sizeof(cmd.arg1));
    snprintf(cmd.arg2, sizeof(cmd.arg2), "%s", new_name);

    uint64_t id = client_net_post(app->net, &cmd);
    if (gui_main_begin_op(&app->main_state, id)) {
        sync_buttons_sensitivity(app);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NET_RENAME_ERR));
    }
}

static void on_copy_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->main_state.op_busy)
        return;

    char name[GUI_NAME_MAX];
    bool is_dir = false;
    if (!get_selected_remote(app, name, sizeof(name), &is_dir)) {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_SELECT_COPY));
        return;
    }

    char src_path[GUI_PATH_MAX];
    gui_path_join(app->main_state.remote_cwd, name, src_path, sizeof(src_path));
    gui_dialog_picker_open(app, false, src_path, name, is_dir);
}

static void on_move_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->main_state.op_busy)
        return;

    char name[GUI_NAME_MAX];
    bool is_dir = false;
    if (!get_selected_remote(app, name, sizeof(name), &is_dir)) {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_SELECT_MOVE));
        return;
    }

    char src_path[GUI_PATH_MAX];
    gui_path_join(app->main_state.remote_cwd, name, src_path, sizeof(src_path));
    gui_dialog_picker_open(app, true, src_path, name, is_dir);
}

static void on_delete_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->main_state.op_busy)
        return;

    char name[GUI_NAME_MAX];
    bool is_dir = false;
    if (!get_selected_remote(app, name, sizeof(name), &is_dir)) {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_SELECT_DELETE));
        return;
    }

    char question[GUI_NAME_MAX + 64];
    snprintf(question, sizeof(question), fsp_i18n_tr(app->lang, FSP_MSG_DLG_DELETE_CONFIRM_FMT),
             name);
    if (!confirm_dialog(GTK_WINDOW(app->main_window),
                        fsp_i18n_tr(app->lang, FSP_MSG_DLG_DELETE_TITLE), question))
        return;

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DELETE;
    gui_path_join(app->main_state.remote_cwd, name, cmd.arg1, sizeof(cmd.arg1));

    uint64_t id = client_net_post(app->net, &cmd);
    if (gui_main_begin_op(&app->main_state, id)) {
        sync_buttons_sensitivity(app);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NET_DELETE_ERR));
    }
}

static void on_perm_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->perm_get_req_id != 0)
        return;

    char name[GUI_NAME_MAX];
    bool is_dir = false;
    if (!get_selected_remote(app, name, sizeof(name), &is_dir)) {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_SELECT_PERM));
        return;
    }

    char target[GUI_PATH_MAX];
    gui_path_join(app->main_state.remote_cwd, name, target, sizeof(target));

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", target);

    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->perm_get_req_id = id;
        app->perm_target_is_dir = is_dir;
        snprintf(app->perm_target_path, sizeof(app->perm_target_path), "%s", target);
        sync_buttons_sensitivity(app);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->main_window),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NET_PERM_GET_ERR));
    }
}

static gboolean on_main_delete_event(GtkWidget *widget, GdkEvent *event, gpointer user_data) {
    (void)widget;
    (void)event;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app) {
        atomic_store(&app->closing, true);
    }
    gtk_main_quit();
    return TRUE;
}

/* ---- Dựng giao diện cửa sổ chính 2 ngăn (SRS §6.2) ---- */

static GtkWidget *create_local_pane(fsp_gui_app_t *app) {
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 4);

    GtkWidget *addr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    app->lbl_local = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_LBL_LOCAL));
    gtk_box_pack_start(GTK_BOX(addr), app->lbl_local, FALSE, FALSE, 0);
    app->entry_local_path = gtk_entry_new();
    gtk_box_pack_start(GTK_BOX(addr), app->entry_local_path, TRUE, TRUE, 0);
    app->btn_local_up = gtk_button_new_with_label("↑");
    gtk_box_pack_start(GTK_BOX(addr), app->btn_local_up, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), addr, FALSE, FALSE, 0);

    app->store_local = gtk_list_store_new(LOCAL_NUM_COLS, G_TYPE_STRING, G_TYPE_STRING,
                                          G_TYPE_STRING, G_TYPE_BOOLEAN);
    app->tree_local = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->store_local));
    g_object_unref(app->store_local);

    GtkCellRenderer *r0 = gtk_cell_renderer_text_new();
    app->local_col_name = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_NAME), r0, "text", LOCAL_COL_DISPLAY, NULL);
    gtk_tree_view_column_set_expand(app->local_col_name, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_local), app->local_col_name);

    GtkCellRenderer *r1 = gtk_cell_renderer_text_new();
    app->local_col_size = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_SIZE), r1, "text", LOCAL_COL_SIZE, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_local), app->local_col_size);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), app->tree_local);
    gtk_box_pack_start(GTK_BOX(vbox), scroll, TRUE, TRUE, 0);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    app->btn_upload = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_UPLOAD));
    gtk_box_pack_end(GTK_BOX(bar), app->btn_upload, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);

    g_signal_connect(app->entry_local_path, "activate", G_CALLBACK(on_local_path_activate), app);
    g_signal_connect(app->btn_local_up, "clicked", G_CALLBACK(on_local_up_clicked), app);
    g_signal_connect(app->tree_local, "row-activated", G_CALLBACK(on_local_row_activated), app);
    g_signal_connect(app->tree_local, "button-press-event", G_CALLBACK(on_tree_button_press), app);
    g_signal_connect(app->tree_local, "key-press-event", G_CALLBACK(on_tree_key_press), app);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(app->tree_local)), "changed",
                     G_CALLBACK(on_tree_selection_changed), app);
    g_signal_connect(app->btn_upload, "clicked", G_CALLBACK(on_upload_clicked), app);

    return vbox;
}

static GtkWidget *create_remote_pane(fsp_gui_app_t *app) {
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 4);

    GtkWidget *addr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    app->lbl_remote = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_LBL_REMOTE));
    gtk_box_pack_start(GTK_BOX(addr), app->lbl_remote, FALSE, FALSE, 0);
    app->entry_remote_path = gtk_entry_new();
    gtk_box_pack_start(GTK_BOX(addr), app->entry_remote_path, TRUE, TRUE, 0);
    app->btn_remote_up = gtk_button_new_with_label("↑");
    gtk_box_pack_start(GTK_BOX(addr), app->btn_remote_up, FALSE, FALSE, 0);
    app->btn_remote_home = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_HOME));
    gtk_box_pack_start(GTK_BOX(addr), app->btn_remote_home, FALSE, FALSE, 0);
    app->btn_remote_group = NULL;
    gtk_box_pack_start(GTK_BOX(vbox), addr, FALSE, FALSE, 0);

    app->store_remote =
        gtk_list_store_new(REM_NUM_COLS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                           G_TYPE_STRING, G_TYPE_BOOLEAN);
    app->tree_remote = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->store_remote));
    g_object_unref(app->store_remote);

    GtkCellRenderer *r0 = gtk_cell_renderer_text_new();
    app->remote_col_name = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_NAME), r0, "text", REM_COL_DISPLAY, NULL);
    gtk_tree_view_column_set_expand(app->remote_col_name, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_remote), app->remote_col_name);

    GtkCellRenderer *r1 = gtk_cell_renderer_text_new();
    app->remote_col_size = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_SIZE), r1, "text", REM_COL_SIZE, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_remote), app->remote_col_size);

    GtkCellRenderer *r2 = gtk_cell_renderer_text_new();
    app->remote_col_perm = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_PERM), r2, "text", REM_COL_PERM, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_remote), app->remote_col_perm);

    GtkCellRenderer *r3 = gtk_cell_renderer_text_new();
    app->remote_col_level = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_LEVEL), r3, "text", REM_COL_LEVEL, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_remote), app->remote_col_level);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), app->tree_remote);
    gtk_box_pack_start(GTK_BOX(vbox), scroll, TRUE, TRUE, 0);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    app->btn_download = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_DOWNLOAD));
    app->btn_mkdir = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_MKDIR));
    app->btn_rename = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_RENAME));
    app->btn_copy = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_COPY));
    app->btn_move = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_MOVE));
    app->btn_delete = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_DELETE));
    app->btn_perm = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_PERM));

    gtk_box_pack_start(GTK_BOX(bar), app->btn_download, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), app->btn_mkdir, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), app->btn_rename, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), app->btn_copy, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), app->btn_move, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), app->btn_delete, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), app->btn_perm, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);

    g_signal_connect(app->entry_remote_path, "activate", G_CALLBACK(on_remote_path_activate), app);
    g_signal_connect(app->btn_remote_up, "clicked", G_CALLBACK(on_remote_up_clicked), app);
    g_signal_connect(app->btn_remote_home, "clicked", G_CALLBACK(on_remote_home_clicked), app);
    g_signal_connect(app->tree_remote, "row-activated", G_CALLBACK(on_remote_row_activated), app);
    g_signal_connect(app->tree_remote, "button-press-event", G_CALLBACK(on_tree_button_press), app);
    g_signal_connect(app->tree_remote, "key-press-event", G_CALLBACK(on_tree_key_press), app);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(app->tree_remote)), "changed",
                     G_CALLBACK(on_tree_selection_changed), app);
    g_signal_connect(app->btn_download, "clicked", G_CALLBACK(on_download_clicked), app);
    g_signal_connect(app->btn_mkdir, "clicked", G_CALLBACK(on_mkdir_clicked), app);
    g_signal_connect(app->btn_rename, "clicked", G_CALLBACK(on_rename_clicked), app);
    g_signal_connect(app->btn_copy, "clicked", G_CALLBACK(on_copy_clicked), app);
    g_signal_connect(app->btn_move, "clicked", G_CALLBACK(on_move_clicked), app);
    g_signal_connect(app->btn_delete, "clicked", G_CALLBACK(on_delete_clicked), app);
    g_signal_connect(app->btn_perm, "clicked", G_CALLBACK(on_perm_clicked), app);

    return vbox;
}

static void on_main_lang_changed(GtkComboBox *combo, gpointer user_data) {
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->syncing_lang_ui)
        return;
    int idx = gtk_combo_box_get_active(combo);
    gui_apply_language(app, (idx == 1) ? FSP_LANG_VI : FSP_LANG_EN);
}

void gui_main_create(fsp_gui_app_t *app) {
    if (!app)
        return;

    app->main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app->main_window),
                         fsp_i18n_tr(app->lang, FSP_MSG_MAIN_WIN_TITLE));
    gtk_window_set_default_size(GTK_WINDOW(app->main_window), 1020, 680);
    gtk_window_set_position(GTK_WINDOW(app->main_window), GTK_WIN_POS_CENTER);
    gtk_container_set_border_width(GTK_CONTAINER(app->main_window), 8);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(app->main_window), vbox);

    /* Thanh trên cùng */
    GtkWidget *top_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->lbl_conn_info = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_NOT_CONNECTED));
    gtk_widget_set_halign(app->lbl_conn_info, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(top_bar), app->lbl_conn_info, TRUE, TRUE, 0);

    app->main_lbl_lang = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_LANG_LABEL));
    app->main_combo_lang = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->main_combo_lang),
                                   fsp_i18n_tr(FSP_LANG_EN, FSP_MSG_LANG_EN));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->main_combo_lang),
                                   fsp_i18n_tr(FSP_LANG_VI, FSP_MSG_LANG_VI));
    gtk_combo_box_set_active(GTK_COMBO_BOX(app->main_combo_lang),
                             (app->lang == FSP_LANG_VI) ? 1 : 0);

    app->btn_search = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_SEARCH));
    app->btn_refresh = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_REFRESH));
    app->btn_logout = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_BTN_LOGOUT));

    gtk_box_pack_end(GTK_BOX(top_bar), app->btn_logout, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(top_bar), app->btn_refresh, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(top_bar), app->btn_search, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(top_bar), app->main_combo_lang, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(top_bar), app->main_lbl_lang, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), top_bar, FALSE, FALSE, 0);

    /* Vùng nhật ký kiểu FileZilla (NFR-F4) */
    app->log_frame = gtk_frame_new(fsp_i18n_tr(app->lang, FSP_MSG_FRAME_LOG));
    app->txt_log = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app->txt_log), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(app->txt_log), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(app->txt_log), TRUE);

    GtkWidget *log_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(log_scroll, -1, 100);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(log_scroll), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(log_scroll), app->txt_log);
    gtk_container_add(GTK_CONTAINER(app->log_frame), log_scroll);
    gtk_box_pack_start(GTK_BOX(vbox), app->log_frame, FALSE, FALSE, 0);

    /* Hai ngăn Local / Remote */
    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_pack1(GTK_PANED(paned), create_local_pane(app), TRUE, FALSE);
    gtk_paned_pack2(GTK_PANED(paned), create_remote_pane(app), TRUE, FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 460);
    gtk_box_pack_start(GTK_BOX(vbox), paned, TRUE, TRUE, 0);

    /* Bảng Hàng đợi truyền tải (M4.5 - NFR-F4) */
    app->queue_frame = gtk_frame_new(fsp_i18n_tr(app->lang, FSP_MSG_FRAME_QUEUE));
    app->store_queue = gtk_list_store_new(QUEUE_NUM_COLS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT,
                                          G_TYPE_STRING, G_TYPE_UINT64);
    app->tree_queue = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->store_queue));
    g_object_unref(app->store_queue);

    GtkCellRenderer *qr0 = gtk_cell_renderer_text_new();
    app->queue_col_dir = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_DIR), qr0, "text", QUEUE_COL_DIR, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_queue), app->queue_col_dir);

    GtkCellRenderer *qr1 = gtk_cell_renderer_text_new();
    app->queue_col_name = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_NAME), qr1, "text", QUEUE_COL_NAME, NULL);
    gtk_tree_view_column_set_expand(app->queue_col_name, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_queue), app->queue_col_name);

    GtkCellRenderer *qr2 = gtk_cell_renderer_progress_new();
    app->queue_col_progress = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_PROGRESS), qr2, "value", QUEUE_COL_PERCENT, NULL);
    gtk_tree_view_column_set_min_width(app->queue_col_progress, 180);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_queue), app->queue_col_progress);

    GtkCellRenderer *qr3 = gtk_cell_renderer_text_new();
    app->queue_col_status = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_COL_STATUS), qr3, "text", QUEUE_COL_STATUS, NULL);
    gtk_tree_view_column_set_expand(app->queue_col_status, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_queue), app->queue_col_status);

    GtkWidget *queue_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(queue_scroll, -1, 120);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(queue_scroll), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(queue_scroll), app->tree_queue);
    gtk_container_add(GTK_CONTAINER(app->queue_frame), queue_scroll);
    gtk_box_pack_start(GTK_BOX(vbox), app->queue_frame, FALSE, FALSE, 0);

    g_signal_connect(app->main_combo_lang, "changed", G_CALLBACK(on_main_lang_changed), app);
    g_signal_connect(app->btn_search, "clicked", G_CALLBACK(on_search_clicked), app);
    g_signal_connect(app->btn_refresh, "clicked", G_CALLBACK(on_refresh_clicked), app);
    g_signal_connect(app->btn_logout, "clicked", G_CALLBACK(on_logout_clicked), app);
    g_signal_connect(app->main_window, "delete-event", G_CALLBACK(on_main_delete_event), app);
}

void gui_apply_language(fsp_gui_app_t *app, fsp_lang_t lang) {
    if (!app)
        return;

    app->lang = lang;
    app->syncing_lang_ui = true;
    int active_idx = (lang == FSP_LANG_VI) ? 1 : 0;

    if (app->login_window) {
        gtk_window_set_title(GTK_WINDOW(app->login_window),
                             fsp_i18n_tr(lang, FSP_MSG_LOGIN_WIN_TITLE));
    }
    if (app->login_lbl_title) {
        gchar *markup =
            g_markup_printf_escaped("<b>%s</b>", fsp_i18n_tr(lang, FSP_MSG_LOGIN_HEADER));
        if (markup) {
            gtk_label_set_markup(GTK_LABEL(app->login_lbl_title), markup);
            g_free(markup);
        }
    }
    if (app->login_lbl_host)
        gtk_label_set_text(GTK_LABEL(app->login_lbl_host), fsp_i18n_tr(lang, FSP_MSG_LBL_SERVER));
    if (app->login_lbl_port)
        gtk_label_set_text(GTK_LABEL(app->login_lbl_port), fsp_i18n_tr(lang, FSP_MSG_LBL_PORT));
    if (app->login_lbl_user)
        gtk_label_set_text(GTK_LABEL(app->login_lbl_user), fsp_i18n_tr(lang, FSP_MSG_LBL_USERNAME));
    if (app->login_lbl_pass)
        gtk_label_set_text(GTK_LABEL(app->login_lbl_pass), fsp_i18n_tr(lang, FSP_MSG_LBL_PASSWORD));
    if (app->login_lbl_lang)
        gtk_label_set_text(GTK_LABEL(app->login_lbl_lang), fsp_i18n_tr(lang, FSP_MSG_LANG_LABEL));
    if (app->login_combo_lang)
        gtk_combo_box_set_active(GTK_COMBO_BOX(app->login_combo_lang), active_idx);
    if (app->btn_login)
        gtk_button_set_label(GTK_BUTTON(app->btn_login), fsp_i18n_tr(lang, FSP_MSG_BTN_LOGIN));
    if (app->btn_register)
        gtk_button_set_label(GTK_BUTTON(app->btn_register),
                             fsp_i18n_tr(lang, FSP_MSG_BTN_REGISTER));

    if (app->main_window) {
        gtk_window_set_title(GTK_WINDOW(app->main_window),
                             fsp_i18n_tr(lang, FSP_MSG_MAIN_WIN_TITLE));
    }
    update_header_label(app);
    if (app->main_lbl_lang)
        gtk_label_set_text(GTK_LABEL(app->main_lbl_lang), fsp_i18n_tr(lang, FSP_MSG_LANG_LABEL));
    if (app->main_combo_lang)
        gtk_combo_box_set_active(GTK_COMBO_BOX(app->main_combo_lang), active_idx);
    if (app->btn_search)
        gtk_button_set_label(GTK_BUTTON(app->btn_search), fsp_i18n_tr(lang, FSP_MSG_BTN_SEARCH));
    if (app->btn_refresh)
        gtk_button_set_label(GTK_BUTTON(app->btn_refresh), fsp_i18n_tr(lang, FSP_MSG_BTN_REFRESH));
    if (app->btn_logout)
        gtk_button_set_label(GTK_BUTTON(app->btn_logout), fsp_i18n_tr(lang, FSP_MSG_BTN_LOGOUT));
    if (app->log_frame)
        gtk_frame_set_label(GTK_FRAME(app->log_frame), fsp_i18n_tr(lang, FSP_MSG_FRAME_LOG));

    if (app->lbl_local)
        gtk_label_set_text(GTK_LABEL(app->lbl_local), fsp_i18n_tr(lang, FSP_MSG_LBL_LOCAL));
    if (app->local_col_name)
        gtk_tree_view_column_set_title(app->local_col_name, fsp_i18n_tr(lang, FSP_MSG_COL_NAME));
    if (app->local_col_size)
        gtk_tree_view_column_set_title(app->local_col_size, fsp_i18n_tr(lang, FSP_MSG_COL_SIZE));
    if (app->btn_upload)
        gtk_button_set_label(GTK_BUTTON(app->btn_upload), fsp_i18n_tr(lang, FSP_MSG_BTN_UPLOAD));

    if (app->lbl_remote)
        gtk_label_set_text(GTK_LABEL(app->lbl_remote), fsp_i18n_tr(lang, FSP_MSG_LBL_REMOTE));
    if (app->btn_remote_home)
        gtk_button_set_label(GTK_BUTTON(app->btn_remote_home), fsp_i18n_tr(lang, FSP_MSG_BTN_HOME));
    if (app->btn_remote_group)
        gtk_button_set_label(GTK_BUTTON(app->btn_remote_group),
                             fsp_i18n_tr(lang, FSP_MSG_BTN_GROUP));
    if (app->remote_col_name)
        gtk_tree_view_column_set_title(app->remote_col_name, fsp_i18n_tr(lang, FSP_MSG_COL_NAME));
    if (app->remote_col_size)
        gtk_tree_view_column_set_title(app->remote_col_size, fsp_i18n_tr(lang, FSP_MSG_COL_SIZE));
    if (app->remote_col_perm)
        gtk_tree_view_column_set_title(app->remote_col_perm, fsp_i18n_tr(lang, FSP_MSG_COL_PERM));
    if (app->remote_col_level)
        gtk_tree_view_column_set_title(app->remote_col_level, fsp_i18n_tr(lang, FSP_MSG_COL_LEVEL));
    if (app->btn_download)
        gtk_button_set_label(GTK_BUTTON(app->btn_download),
                             fsp_i18n_tr(lang, FSP_MSG_BTN_DOWNLOAD));
    if (app->btn_mkdir)
        gtk_button_set_label(GTK_BUTTON(app->btn_mkdir), fsp_i18n_tr(lang, FSP_MSG_BTN_MKDIR));
    if (app->btn_rename)
        gtk_button_set_label(GTK_BUTTON(app->btn_rename), fsp_i18n_tr(lang, FSP_MSG_BTN_RENAME));
    if (app->btn_copy)
        gtk_button_set_label(GTK_BUTTON(app->btn_copy), fsp_i18n_tr(lang, FSP_MSG_BTN_COPY));
    if (app->btn_move)
        gtk_button_set_label(GTK_BUTTON(app->btn_move), fsp_i18n_tr(lang, FSP_MSG_BTN_MOVE));
    if (app->btn_delete)
        gtk_button_set_label(GTK_BUTTON(app->btn_delete), fsp_i18n_tr(lang, FSP_MSG_BTN_DELETE));
    if (app->btn_perm)
        gtk_button_set_label(GTK_BUTTON(app->btn_perm), fsp_i18n_tr(lang, FSP_MSG_BTN_PERM));

    if (app->queue_frame)
        gtk_frame_set_label(GTK_FRAME(app->queue_frame), fsp_i18n_tr(lang, FSP_MSG_FRAME_QUEUE));
    if (app->queue_col_dir)
        gtk_tree_view_column_set_title(app->queue_col_dir, fsp_i18n_tr(lang, FSP_MSG_COL_DIR));
    if (app->queue_col_name)
        gtk_tree_view_column_set_title(app->queue_col_name, fsp_i18n_tr(lang, FSP_MSG_COL_NAME));
    if (app->queue_col_progress)
        gtk_tree_view_column_set_title(app->queue_col_progress,
                                       fsp_i18n_tr(lang, FSP_MSG_COL_PROGRESS));
    if (app->queue_col_status)
        gtk_tree_view_column_set_title(app->queue_col_status,
                                       fsp_i18n_tr(lang, FSP_MSG_COL_STATUS));

    gui_transfer_queue_retranslate(&app->transfer_queue, lang);
    rebuild_queue_store(app);
    app->syncing_lang_ui = false;
}

void gui_main_show_session(fsp_gui_app_t *app, uint32_t user_id, const char *username,
                           const char *host, uint16_t port, const char *cwd,
                           const char *group_workspace) {
    if (!app || !app->main_window)
        return;

    gui_dialogs_close_all(app);
    app->current_user_id = user_id;
    snprintf(app->current_user, sizeof(app->current_user), "%s", username ? username : "");
    snprintf(app->connected_host, sizeof(app->connected_host), "%s", host ? host : "");
    app->connected_port = port;
    app->logout_req_id = 0;

    char initial_local[GUI_PATH_MAX];
    if (!getcwd(initial_local, sizeof(initial_local))) {
        snprintf(initial_local, sizeof(initial_local), "/");
    }
    const char *home_dir = (cwd && cwd[0]) ? cwd : "/";
    gui_main_state_init(&app->main_state, initial_local, home_dir);
    gui_main_state_set_workspaces(&app->main_state, home_dir, group_workspace);

    update_header_label(app);
    gtk_widget_set_sensitive(app->btn_logout, TRUE);
    sync_buttons_sensitivity(app);

    if (app->txt_log) {
        GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->txt_log));
        gtk_text_buffer_set_text(buf, "", 0);
    }

    char welcome[GUI_USER_MAX + GUI_HOST_MAX + 64];
    snprintf(welcome, sizeof(welcome), fsp_i18n_tr(app->lang, FSP_MSG_CONNECTED_LOG_FMT),
             app->current_user, app->connected_host, app->connected_port);
    append_log(app, welcome);

    refresh_local_pane(app);
    gtk_list_store_clear(app->store_remote);
    gui_transfer_queue_init(&app->transfer_queue);
    if (app->store_queue)
        gtk_list_store_clear(app->store_queue);
    gtk_entry_set_text(GTK_ENTRY(app->entry_remote_path), app->main_state.remote_cwd);

    gtk_widget_show_all(app->main_window);
    gtk_window_present(GTK_WINDOW(app->main_window));

    request_remote_list(app, app->main_state.remote_cwd);
}

void gui_main_on_net_event(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev)
        return;

    if (ev->ev_type == CLIENT_EV_PROGRESS) {
        int qidx =
            gui_transfer_queue_on_progress_lang(&app->transfer_queue, ev->req_id, ev->percent,
                                                ev->bytes_done, ev->bytes_total, app->lang);
        if (qidx >= 0) {
            update_queue_row(app, ev->req_id, &app->transfer_queue.items[qidx]);
        }
        return;
    }

    if (ev->ev_type == CLIENT_EV_CONN_STATE) {
        char log_line[GUI_PATH_MAX + 320];
        gui_format_log_line_lang(ev, log_line, sizeof(log_line), app->lang);
        append_log(app, log_line);

        char status_msg[GUI_HOST_MAX + 256];
        gui_main_outcome_t outcome = gui_main_handle_event_lang(&app->main_state, ev, status_msg,
                                                                sizeof(status_msg), app->lang);
        if (outcome == GUI_MAIN_EV_RECONNECTING) {
            if (app->lbl_conn_info && status_msg[0] != '\0') {
                gtk_label_set_text(GTK_LABEL(app->lbl_conn_info), status_msg);
            }
        } else if (outcome == GUI_MAIN_EV_RECONNECTED) {
            if (ev->endpoint_host[0] != '\0') {
                size_t hlen = strnlen(ev->endpoint_host, sizeof(app->connected_host) - 1u);
                memcpy(app->connected_host, ev->endpoint_host, hlen);
                app->connected_host[hlen] = '\0';
            }
            if (ev->endpoint_port != 0)
                app->connected_port = ev->endpoint_port;
            if (app->entry_remote_path) {
                gtk_entry_set_text(GTK_ENTRY(app->entry_remote_path), app->main_state.remote_cwd);
            }
            update_header_label(app);
            sync_buttons_sensitivity(app);
            if (!app->main_state.nav_busy) {
                request_remote_list(app, app->main_state.remote_cwd);
            }
        } else if (outcome == GUI_MAIN_EV_CONN_LOST) {
            sync_buttons_sensitivity(app);
            handle_session_expired(app, status_msg);
        }
        return;
    }

    if (ev->ev_type != CLIENT_EV_RESULT)
        return;

    if (ev->cmd_type == CMD_LOGOUT && app->logout_req_id != 0 && ev->req_id == app->logout_req_id) {
        app->logout_req_id = 0;
        gtk_widget_set_sensitive(app->btn_logout, TRUE);
        gui_dialogs_close_all(app);
        gui_main_state_reset_pending(&app->main_state);
        app->current_user[0] = '\0';

        client_cmd_t disc;
        memset(&disc, 0, sizeof(disc));
        disc.type = CMD_DISCONNECT;
        client_net_post(app->net, &disc);

        gtk_widget_hide(app->main_window);
        gui_login_show(app, fsp_i18n_tr(app->lang, FSP_MSG_LOGGED_OUT), GUI_STATUS_INFO);
        return;
    }

    if (ev->cmd_type == CMD_PERM_GET && app->perm_get_req_id != 0 &&
        ev->req_id == app->perm_get_req_id) {
        app->perm_get_req_id = 0;
        sync_buttons_sensitivity(app);

        char log_line[GUI_PATH_MAX + 256];
        gui_format_log_line_lang(ev, log_line, sizeof(log_line), app->lang);
        append_log(app, log_line);

        if (ev->status == (int)FSP_STATUS_UNAUTHORIZED) {
            char err_msg[GUI_MSG_MAX];
            gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err_msg,
                                       sizeof(err_msg), app->lang);
            handle_session_expired(app, err_msg);
        } else if (ev->status == (int)FSP_STATUS_OK) {
            const char *target_path = (ev->path[0] != '\0') ? ev->path : app->perm_target_path;
            gui_dialog_perm_open(app, target_path, &ev->perm_info);
        } else {
            char err_msg[GUI_MSG_MAX];
            gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err_msg,
                                       sizeof(err_msg), app->lang);
            gui_dialog_show_error(GTK_WINDOW(app->main_window),
                                  fsp_i18n_tr(app->lang, FSP_MSG_DLG_PERM_GET_ERR_TITLE), err_msg);
        }
        return;
    }

    if ((ev->cmd_type == CMD_PERM_SET || ev->cmd_type == CMD_PERM_GRANT ||
         ev->cmd_type == CMD_PERM_REVOKE) &&
        app->perm_set_req_id != 0 && ev->req_id == app->perm_set_req_id) {
        char log_line[GUI_PATH_MAX + 256];
        gui_format_log_line_lang(ev, log_line, sizeof(log_line), app->lang);
        append_log(app, log_line);

        if (ev->status == (int)FSP_STATUS_UNAUTHORIZED) {
            char err_msg[GUI_MSG_MAX];
            gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err_msg,
                                       sizeof(err_msg), app->lang);
            handle_session_expired(app, err_msg);
        } else {
            gui_dialog_perm_on_result(app, ev);
        }
        return;
    }

    if (ev->cmd_type == CMD_SEARCH && app->search_req_id != 0 && ev->req_id == app->search_req_id) {
        char log_line[GUI_PATH_MAX + 256];
        gui_format_log_line_lang(ev, log_line, sizeof(log_line), app->lang);
        append_log(app, log_line);

        if (ev->status == (int)FSP_STATUS_UNAUTHORIZED) {
            char err_msg[GUI_MSG_MAX];
            gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err_msg,
                                       sizeof(err_msg), app->lang);
            handle_session_expired(app, err_msg);
        } else {
            gui_dialog_search_on_result(app, ev);
        }
        return;
    }

    if (ev->cmd_type == CMD_LIST && app->picker_list_req_id != 0 &&
        ev->req_id == app->picker_list_req_id) {
        if (ev->status == (int)FSP_STATUS_UNAUTHORIZED) {
            char err_msg[GUI_MSG_MAX];
            gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err_msg,
                                       sizeof(err_msg), app->lang);
            handle_session_expired(app, err_msg);
        } else {
            gui_dialog_picker_on_list_result(app, ev);
        }
        return;
    }

    if (ev->cmd_type == CMD_MKDIR && app->picker_mkdir_req_id != 0 &&
        ev->req_id == app->picker_mkdir_req_id) {
        char log_line[GUI_PATH_MAX + 256];
        gui_format_log_line_lang(ev, log_line, sizeof(log_line), app->lang);
        append_log(app, log_line);

        if (ev->status == (int)FSP_STATUS_UNAUTHORIZED) {
            char err_msg[GUI_MSG_MAX];
            gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err_msg,
                                       sizeof(err_msg), app->lang);
            handle_session_expired(app, err_msg);
        } else {
            gui_dialog_picker_on_mkdir_result(app, ev);
        }
        return;
    }

    if ((ev->cmd_type == CMD_COPY || ev->cmd_type == CMD_MOVE) && app->picker_op_req_id != 0 &&
        ev->req_id == app->picker_op_req_id) {
        if (ev->status != (int)FSP_STATUS_CONFLICT) {
            char log_line[GUI_PATH_MAX + 256];
            gui_format_log_line_lang(ev, log_line, sizeof(log_line), app->lang);
            append_log(app, log_line);
        }
        if (ev->status == (int)FSP_STATUS_UNAUTHORIZED) {
            char err_msg[GUI_MSG_MAX];
            gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err_msg,
                                       sizeof(err_msg), app->lang);
            handle_session_expired(app, err_msg);
        } else {
            gui_dialog_picker_on_op_result(app, ev);
        }
        return;
    }

    char err_msg[GUI_MSG_MAX];
    gui_main_outcome_t outcome =
        gui_main_handle_event_lang(&app->main_state, ev, err_msg, sizeof(err_msg), app->lang);
    if (outcome == GUI_MAIN_EV_NONE)
        return;

    if (ev->cmd_type == CMD_UPLOAD || ev->cmd_type == CMD_DOWNLOAD ||
        ev->cmd_type == CMD_UPLOAD_DIR || ev->cmd_type == CMD_DOWNLOAD_DIR) {
        int qidx = gui_transfer_queue_on_result_lang(&app->transfer_queue, ev->req_id, ev->status,
                                                     ev->message, ev->skipped, app->lang);
        if (qidx >= 0) {
            update_queue_row(app, ev->req_id, &app->transfer_queue.items[qidx]);
        }
    }

    char log_line[GUI_PATH_MAX + 256];
    gui_format_log_line_lang(ev, log_line, sizeof(log_line), app->lang);
    append_log(app, log_line);

    sync_buttons_sensitivity(app);

    switch (outcome) {
        case GUI_MAIN_EV_SESSION_EXPIRED:
            handle_session_expired(app, err_msg);
            break;

        case GUI_MAIN_EV_REMOTE_LIST_OK: {
            gtk_list_store_clear(app->store_remote);
            for (size_t i = 0; i < ev->dir_count; ++i) {
                const fsp_dir_entry_t *e = &ev->dir_entries[i];
                char display[GUI_NAME_MAX + 4];
                if (e->is_dir) {
                    snprintf(display, sizeof(display), "%s/", e->name);
                } else {
                    snprintf(display, sizeof(display), "%s", e->name);
                }
                char size_str[32];
                gui_format_size(e->is_dir, e->size, size_str, sizeof(size_str));
                char perm_str[10];
                gui_format_perm_str(e->perm_bits, perm_str);
                const char *lvl_str = gui_format_sharing_level(e->sharing_level);

                GtkTreeIter iter;
                gtk_list_store_append(app->store_remote, &iter);
                gtk_list_store_set(app->store_remote, &iter, REM_COL_NAME, e->name, REM_COL_DISPLAY,
                                   display, REM_COL_SIZE, size_str, REM_COL_PERM, perm_str,
                                   REM_COL_LEVEL, lvl_str, REM_COL_IS_DIR, e->is_dir ? TRUE : FALSE,
                                   -1);
            }
            gtk_entry_set_text(GTK_ENTRY(app->entry_remote_path), app->main_state.remote_cwd);
            update_header_label(app);
            break;
        }

        case GUI_MAIN_EV_REMOTE_CD_OK:
            gtk_entry_set_text(GTK_ENTRY(app->entry_remote_path), app->main_state.remote_cwd);
            update_header_label(app);
            request_remote_list(app, app->main_state.remote_cwd);
            break;

        case GUI_MAIN_EV_OP_OK_REFRESH_REMOTE:
            request_remote_list(app, app->main_state.remote_cwd);
            break;

        case GUI_MAIN_EV_OP_OK_REFRESH_LOCAL:
            refresh_local_pane(app);
            break;

        case GUI_MAIN_EV_ERROR:
            if (ev->cmd_type == CMD_CD && app->entry_remote_path) {
                gtk_entry_set_text(GTK_ENTRY(app->entry_remote_path), app->main_state.remote_cwd);
            }
            gui_dialog_show_error(GTK_WINDOW(app->main_window),
                                  fsp_i18n_tr(app->lang, FSP_MSG_DLG_OP_FAILED_TITLE), err_msg);
            break;

        case GUI_MAIN_EV_NONE:
        default:
            break;
    }
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);

    fsp_gui_app_t app;
    memset(&app, 0, sizeof(app));
    atomic_init(&app.closing, false);
    app.lang = FSP_LANG_EN;

    client_net_endpoint_t backup_eps[FSP_MAX_ENDPOINTS];
    size_t backup_count = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            fsp_lang_t parsed = FSP_LANG_EN;
            if (fsp_i18n_parse_lang(argv[++i], &parsed) == 0) {
                app.lang = parsed;
            } else {
                fprintf(stderr, "Unknown --lang value '%s', defaulting to 'en'.\n", argv[i]);
            }
        } else if (strncmp(argv[i], "--lang=", 7) == 0) {
            fsp_lang_t parsed = FSP_LANG_EN;
            if (fsp_i18n_parse_lang(argv[i] + 7, &parsed) == 0) {
                app.lang = parsed;
            } else {
                fprintf(stderr, "Unknown --lang value '%s', defaulting to 'en'.\n", argv[i] + 7);
            }
        } else if ((strcmp(argv[i], "--backup") == 0 && i + 1 < argc) ||
                   strncmp(argv[i], "--backup=", 9) == 0) {
            const char *spec = (argv[i][8] == '=') ? (argv[i] + 9) : argv[++i];
            client_net_endpoint_t ep;
            if (backup_count + 1u < FSP_MAX_ENDPOINTS &&
                client_net_parse_endpoint(spec, &ep) == 0) {
                backup_eps[backup_count++] = ep;
            } else {
                fprintf(stderr, fsp_i18n_tr(app.lang, FSP_MSG_CLI_BAD_BACKUP_FMT), spec);
            }
        }
    }

    app.net = client_net_start(gui_net_dispatch, &app);
    if (!app.net) {
        fprintf(stderr, "Failed to start FSP client network thread.\n");
        return 1;
    }
    if (backup_count > 0u) {
        (void)client_net_set_endpoints(app.net, backup_eps, backup_count);
    }

    gui_login_create(&app);
    gui_main_create(&app);
    gui_login_show(&app, NULL, GUI_STATUS_INFO);

    gtk_main();

    atomic_store(&app.closing, true);
    client_net_stop(app.net);
    while (g_main_context_iteration(NULL, FALSE)) {
    }

    gui_dialogs_close_all(&app);
    if (app.main_window)
        gtk_widget_destroy(app.main_window);
    if (app.login_window)
        gtk_widget_destroy(app.login_window);
    return 0;
}
