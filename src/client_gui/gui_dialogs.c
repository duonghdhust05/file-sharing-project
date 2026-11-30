#include <stdio.h>
#include <string.h>

#include "client/gui.h"

enum { SEARCH_COL_PATH = 0, SEARCH_COL_SIZE_STR, SEARCH_COL_OWNER, SEARCH_NUM_COLS };

void gui_dialog_show_error(GtkWindow *parent, const char *title, const char *msg) {
    GtkWidget *dlg = gtk_message_dialog_new(
        parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_ERROR,
        GTK_BUTTONS_OK, "%s", msg ? msg : "Đã xảy ra lỗi.");
    if (title)
        gtk_window_set_title(GTK_WINDOW(dlg), title);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

void gui_dialogs_close_all(fsp_gui_app_t *app) {
    if (!app)
        return;
    if (app->perm_dialog) {
        gtk_widget_destroy(app->perm_dialog);
        app->perm_dialog = NULL;
    }
    app->perm_get_req_id = 0;
    app->perm_set_req_id = 0;

    if (app->search_dialog) {
        gtk_widget_destroy(app->search_dialog);
        app->search_dialog = NULL;
    }
    app->search_req_id = 0;
}

/* ============================================================================
 * Hộp thoại Phân quyền (M4.6 - UC13 - SRS §6.3)
 * ========================================================================== */

static void on_perm_save_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->perm_set_req_id != 0)
        return;

    uint16_t bits = gui_perm_bits_from_flags(
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_r)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_w)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_s)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_r)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_w)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_s)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_r)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_w)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_s)));

    int level = FSP_LEVEL_PRIVATE;
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_rb_shared))) {
        level = FSP_LEVEL_SHARED;
    } else if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_rb_public))) {
        level = FSP_LEVEL_PUBLIC;
    }

    bool recursive = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_recursive));

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_SET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", app->perm_target_path);
    gui_perm_format_octal(bits, cmd.arg2);
    snprintf(cmd.arg3, sizeof(cmd.arg3), "%s", gui_perm_level_to_str(level));
    cmd.recursive = recursive;

    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->perm_set_req_id = id;
        gtk_widget_set_sensitive(app->perm_btn_save, FALSE);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog), "Lỗi",
                              "Không thể gửi yêu cầu cập nhật phân quyền.");
    }
}

static void on_perm_cancel_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app && app->perm_dialog) {
        gtk_widget_destroy(app->perm_dialog);
        app->perm_dialog = NULL;
        app->perm_set_req_id = 0;
    }
}

static gboolean on_perm_delete_event(GtkWidget *w, GdkEvent *e, gpointer user_data) {
    (void)w;
    (void)e;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app) {
        app->perm_dialog = NULL;
        app->perm_set_req_id = 0;
    }
    return FALSE;
}

void gui_dialog_perm_open(fsp_gui_app_t *app, const char *remote_path,
                          const fsp_perm_info_t *info) {
    if (!app || !remote_path || !info)
        return;

    if (app->perm_dialog) {
        gtk_widget_destroy(app->perm_dialog);
        app->perm_dialog = NULL;
    }

    snprintf(app->perm_target_path, sizeof(app->perm_target_path), "%s", remote_path);
    app->perm_set_req_id = 0;

    app->perm_dialog = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app->perm_dialog), "Phân quyền & Chia sẻ");
    gtk_window_set_transient_for(GTK_WINDOW(app->perm_dialog), GTK_WINDOW(app->main_window));
    gtk_window_set_modal(GTK_WINDOW(app->perm_dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(app->perm_dialog), 420, 320);
    gtk_container_set_border_width(GTK_CONTAINER(app->perm_dialog), 12);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_add(GTK_CONTAINER(app->perm_dialog), vbox);

    char header[GUI_PATH_MAX + 64];
    snprintf(header, sizeof(header), "Đường dẫn: %s   (Owner ID: %u)", remote_path, info->owner_id);
    app->perm_lbl_path = gtk_label_new(header);
    gtk_widget_set_halign(app->perm_lbl_path, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(vbox), app->perm_lbl_path, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    gtk_box_pack_start(GTK_BOX(vbox), grid, FALSE, FALSE, 0);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Đọc (r)"), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Ghi (w)"), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Chia sẻ (s)"), 3, 0, 1, 1);

    GtkWidget *lbl_ow = gtk_label_new("Chủ sở hữu");
    GtkWidget *lbl_gr = gtk_label_new("Nhóm");
    GtkWidget *lbl_ot = gtk_label_new("Người khác");
    gtk_widget_set_halign(lbl_ow, GTK_ALIGN_START);
    gtk_widget_set_halign(lbl_gr, GTK_ALIGN_START);
    gtk_widget_set_halign(lbl_ot, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), lbl_ow, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), lbl_gr, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), lbl_ot, 0, 3, 1, 1);

    app->perm_chk_ow_r = gtk_check_button_new();
    app->perm_chk_ow_w = gtk_check_button_new();
    app->perm_chk_ow_s = gtk_check_button_new();
    app->perm_chk_gr_r = gtk_check_button_new();
    app->perm_chk_gr_w = gtk_check_button_new();
    app->perm_chk_gr_s = gtk_check_button_new();
    app->perm_chk_ot_r = gtk_check_button_new();
    app->perm_chk_ot_w = gtk_check_button_new();
    app->perm_chk_ot_s = gtk_check_button_new();

    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_ow_r, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_ow_w, 2, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_ow_s, 3, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_gr_r, 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_gr_w, 2, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_gr_s, 3, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_ot_r, 1, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_ot_w, 2, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->perm_chk_ot_s, 3, 3, 1, 1);

    bool ow_r, ow_w, ow_s, gr_r, gr_w, gr_s, ot_r, ot_w, ot_s;
    gui_perm_flags_from_bits(info->perm_bits, &ow_r, &ow_w, &ow_s, &gr_r, &gr_w, &gr_s, &ot_r,
                             &ot_w, &ot_s);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_r), ow_r);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_w), ow_w);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_s), ow_s);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_r), gr_r);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_w), gr_w);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_s), gr_s);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_r), ot_r);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_w), ot_w);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_s), ot_s);

    GtkWidget *level_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(level_box), gtk_label_new("Mức chia sẻ:"), FALSE, FALSE, 0);
    app->perm_rb_private = gtk_radio_button_new_with_label(NULL, "Riêng tư");
    app->perm_rb_shared = gtk_radio_button_new_with_label_from_widget(
        GTK_RADIO_BUTTON(app->perm_rb_private), "Chia sẻ");
    app->perm_rb_public = gtk_radio_button_new_with_label_from_widget(
        GTK_RADIO_BUTTON(app->perm_rb_private), "Công khai");
    gtk_box_pack_start(GTK_BOX(level_box), app->perm_rb_private, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(level_box), app->perm_rb_shared, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(level_box), app->perm_rb_public, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), level_box, FALSE, FALSE, 0);

    if (info->sharing_level == FSP_LEVEL_SHARED) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_rb_shared), TRUE);
    } else if (info->sharing_level == FSP_LEVEL_PUBLIC) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_rb_public), TRUE);
    } else {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_rb_private), TRUE);
    }

    app->perm_chk_recursive =
        gtk_check_button_new_with_label("Áp dụng cho toàn bộ bên trong thư mục");
    gtk_box_pack_start(GTK_BOX(vbox), app->perm_chk_recursive, FALSE, FALSE, 0);

    GtkWidget *btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btn_box, GTK_ALIGN_END);
    app->perm_btn_save = gtk_button_new_with_label("Lưu");
    GtkWidget *btn_cancel = gtk_button_new_with_label("Hủy");
    gtk_box_pack_start(GTK_BOX(btn_box), app->perm_btn_save, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btn_box), btn_cancel, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(vbox), btn_box, FALSE, FALSE, 0);

    g_signal_connect(app->perm_btn_save, "clicked", G_CALLBACK(on_perm_save_clicked), app);
    g_signal_connect(btn_cancel, "clicked", G_CALLBACK(on_perm_cancel_clicked), app);
    g_signal_connect(app->perm_dialog, "delete-event", G_CALLBACK(on_perm_delete_event), app);

    gtk_widget_show_all(app->perm_dialog);
}

void gui_dialog_perm_on_result(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev || !app->perm_dialog || ev->req_id != app->perm_set_req_id)
        return;

    app->perm_set_req_id = 0;
    if (app->perm_btn_save)
        gtk_widget_set_sensitive(app->perm_btn_save, TRUE);

    if (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED ||
        ev->status == 0) {
        gtk_widget_destroy(app->perm_dialog);
        app->perm_dialog = NULL;
        gui_main_request_remote_list(app);
    } else {
        char err[256];
        gui_main_format_error(CMD_PERM_SET, ev->status, ev->message, err, sizeof(err));
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog), "Lỗi phân quyền", err);
    }
}

/* ============================================================================
 * Hộp thoại Tìm kiếm (M4.6 - UC12 - SRS §6.4)
 * ========================================================================== */

static void on_search_find_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->search_req_id != 0)
        return;

    const char *raw_kw = gtk_entry_get_text(GTK_ENTRY(app->search_entry_kw));
    const char *raw_ext = gtk_entry_get_text(GTK_ENTRY(app->search_entry_ext));

    char kw[512];
    char ext[64];
    if (!gui_search_normalize_input(raw_kw, raw_ext, kw, sizeof(kw), ext, sizeof(ext))) {
        gui_dialog_show_error(GTK_WINDOW(app->search_dialog), "Thiếu điều kiện",
                              "Vui lòng nhập từ khóa hoặc đuôi tệp cần tìm.");
        return;
    }

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_SEARCH;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", kw);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "%s", ext);

    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->search_req_id = id;
        gtk_widget_set_sensitive(app->search_btn_find, FALSE);
        gtk_list_store_clear(app->search_store);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->search_dialog), "Lỗi",
                              "Không thể gửi yêu cầu tìm kiếm tới luồng mạng.");
    }
}

static void on_search_download_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || !app->search_tree)
        return;

    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->search_tree));
    GtkTreeModel *model = NULL;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) {
        gui_dialog_show_error(GTK_WINDOW(app->search_dialog), "Thông báo",
                              "Vui lòng chọn một tệp trong kết quả tìm kiếm.");
        return;
    }

    gchar *path = NULL;
    gtk_tree_model_get(model, &iter, SEARCH_COL_PATH, &path, -1);
    if (path && path[0] != '\0') {
        gui_main_start_download(app, path, false);
    }
    g_free(path);
}

static gboolean on_search_delete_event(GtkWidget *w, GdkEvent *e, gpointer user_data) {
    (void)w;
    (void)e;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app) {
        app->search_dialog = NULL;
        app->search_req_id = 0;
    }
    return FALSE;
}

void gui_dialog_search_open(fsp_gui_app_t *app) {
    if (!app)
        return;

    if (app->search_dialog) {
        gtk_window_present(GTK_WINDOW(app->search_dialog));
        return;
    }

    app->search_req_id = 0;
    app->search_dialog = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app->search_dialog), "Tìm kiếm tệp trên Server");
    gtk_window_set_transient_for(GTK_WINDOW(app->search_dialog), GTK_WINDOW(app->main_window));
    gtk_window_set_default_size(GTK_WINDOW(app->search_dialog), 560, 380);
    gtk_container_set_border_width(GTK_CONTAINER(app->search_dialog), 12);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(app->search_dialog), vbox);

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(top), gtk_label_new("Từ khóa:"), FALSE, FALSE, 0);
    app->search_entry_kw = gtk_entry_new();
    gtk_box_pack_start(GTK_BOX(top), app->search_entry_kw, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(top), gtk_label_new("Đuôi:"), FALSE, FALSE, 0);
    app->search_entry_ext = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(app->search_entry_ext), 8);
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->search_entry_ext), ".pdf");
    gtk_box_pack_start(GTK_BOX(top), app->search_entry_ext, FALSE, FALSE, 0);
    app->search_btn_find = gtk_button_new_with_label("Tìm");
    gtk_box_pack_start(GTK_BOX(top), app->search_btn_find, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), top, FALSE, FALSE, 0);

    app->search_store =
        gtk_list_store_new(SEARCH_NUM_COLS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    app->search_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->search_store));
    g_object_unref(app->search_store);

    GtkCellRenderer *r0 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c0 =
        gtk_tree_view_column_new_with_attributes("Đường dẫn", r0, "text", SEARCH_COL_PATH, NULL);
    gtk_tree_view_column_set_expand(c0, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->search_tree), c0);

    GtkCellRenderer *r1 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c1 = gtk_tree_view_column_new_with_attributes("Kích thước", r1, "text",
                                                                     SEARCH_COL_SIZE_STR, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->search_tree), c1);

    GtkCellRenderer *r2 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c2 =
        gtk_tree_view_column_new_with_attributes("Chủ sở hữu", r2, "text", SEARCH_COL_OWNER, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->search_tree), c2);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(scroll), app->search_tree);
    gtk_box_pack_start(GTK_BOX(vbox), scroll, TRUE, TRUE, 0);

    app->search_btn_download = gtk_button_new_with_label("Download mục đã chọn");
    gtk_widget_set_halign(app->search_btn_download, GTK_ALIGN_CENTER);
    gtk_box_pack_end(GTK_BOX(vbox), app->search_btn_download, FALSE, FALSE, 0);

    g_signal_connect(app->search_btn_find, "clicked", G_CALLBACK(on_search_find_clicked), app);
    g_signal_connect(app->search_entry_kw, "activate", G_CALLBACK(on_search_find_clicked), app);
    g_signal_connect(app->search_entry_ext, "activate", G_CALLBACK(on_search_find_clicked), app);
    g_signal_connect(app->search_btn_download, "clicked", G_CALLBACK(on_search_download_clicked),
                     app);
    g_signal_connect(app->search_dialog, "delete-event", G_CALLBACK(on_search_delete_event), app);

    gtk_widget_show_all(app->search_dialog);
}

void gui_dialog_search_on_result(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev || !app->search_dialog || ev->req_id != app->search_req_id)
        return;

    app->search_req_id = 0;
    if (app->search_btn_find)
        gtk_widget_set_sensitive(app->search_btn_find, TRUE);

    if (ev->status == (int)FSP_STATUS_OK) {
        gtk_list_store_clear(app->search_store);
        for (size_t i = 0; i < ev->search_count; ++i) {
            char size_str[32];
            gui_format_size(false, ev->search_entries[i].size, size_str, sizeof(size_str));
            GtkTreeIter iter;
            gtk_list_store_append(app->search_store, &iter);
            gtk_list_store_set(app->search_store, &iter, SEARCH_COL_PATH,
                               ev->search_entries[i].path, SEARCH_COL_SIZE_STR, size_str,
                               SEARCH_COL_OWNER, ev->search_entries[i].owner, -1);
        }
    } else {
        char err[256];
        gui_main_format_error(CMD_SEARCH, ev->status, ev->message, err, sizeof(err));
        gui_dialog_show_error(GTK_WINDOW(app->search_dialog), "Lỗi tìm kiếm", err);
    }
}
