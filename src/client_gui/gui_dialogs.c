#include <stdio.h>
#include <string.h>

#include "client/gui.h"

enum { SEARCH_COL_PATH = 0, SEARCH_COL_SIZE_STR, SEARCH_COL_OWNER, SEARCH_NUM_COLS };
enum { SHARE_COL_USER = 0, SHARE_COL_MASK_STR, SHARE_NUM_COLS };

static void perm_format_role(fsp_lang_t lang, uint8_t mask, char *out, size_t out_size) {
    fsp_msg_id_t id = FSP_MSG_PERM_ROLE_VIEWER;
    if (mask & FSP_ACCESS_SHARE)
        id = FSP_MSG_PERM_ROLE_MANAGER;
    else if (mask & FSP_ACCESS_WRITE)
        id = FSP_MSG_PERM_ROLE_EDITOR;
    snprintf(out, out_size, "%s", fsp_i18n_tr(lang, id));
}

static uint16_t perm_compute_owner_only_bits(const fsp_gui_app_t *app) {
    bool read_only = app && app->perm_chk_readonly &&
                     gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_readonly));
    bool ow_s = app && (app->perm_orig_ow_s || app->perm_target_is_dir);
    return gui_perm_bits_from_flags(true, !read_only, ow_s, false, false, false, false, false,
                                    false);
}

static void perm_set_busy(fsp_gui_app_t *app, bool busy) {
    if (!app)
        return;
    gboolean owner_sens = (!busy && app->perm_can_edit_owner) ? TRUE : FALSE;
    gboolean share_sens = (!busy && app->perm_can_share) ? TRUE : FALSE;
    if (app->perm_chk_readonly)
        gtk_widget_set_sensitive(app->perm_chk_readonly, owner_sens);
    if (app->perm_rb_private)
        gtk_widget_set_sensitive(app->perm_rb_private, owner_sens);
    if (app->perm_rb_shared)
        gtk_widget_set_sensitive(app->perm_rb_shared, owner_sens);
    if (app->perm_rb_public)
        gtk_widget_set_sensitive(app->perm_rb_public, owner_sens);
    if (app->perm_btn_save)
        gtk_widget_set_sensitive(app->perm_btn_save, owner_sens);
    if (app->perm_btn_add)
        gtk_widget_set_sensitive(app->perm_btn_add, share_sens);
    if (app->perm_btn_remove)
        gtk_widget_set_sensitive(app->perm_btn_remove, share_sens);
    if (app->perm_entry_user)
        gtk_widget_set_sensitive(app->perm_entry_user, share_sens);
    if (app->perm_combo_role)
        gtk_widget_set_sensitive(app->perm_combo_role, share_sens);
    if (app->perm_chk_recursive)
        gtk_widget_set_sensitive(app->perm_chk_recursive, share_sens);
}

void gui_dialog_show_error(GtkWindow *parent, const char *title, const char *msg) {
    GtkWidget *dlg = gtk_message_dialog_new(
        parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_ERROR,
        GTK_BUTTONS_OK, "%s", msg ? msg : fsp_i18n_tr(FSP_LANG_EN, FSP_MSG_DLG_ERROR_TITLE));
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
        app->perm_share_tree = NULL;
        app->perm_share_store = NULL;
    }
    app->perm_get_req_id = 0;
    app->perm_set_req_id = 0;
    app->perm_pending_user[0] = '\0';
    app->perm_pending_mask = 0;

    if (app->search_dialog) {
        gtk_widget_destroy(app->search_dialog);
        app->search_dialog = NULL;
    }
    app->search_req_id = 0;

    if (app->picker_dialog) {
        gtk_widget_destroy(app->picker_dialog);
        app->picker_dialog = NULL;
        app->picker_tree = NULL;
        app->picker_store = NULL;
    }
    app->picker_list_req_id = 0;
    app->picker_mkdir_req_id = 0;
    app->picker_op_req_id = 0;
}

/* ============================================================================
 * Hộp thoại Phân quyền (M4.6 - UC13 - SRS §6.3)
 * ========================================================================== */

static void on_perm_save_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->perm_set_req_id != 0)
        return;

    uint16_t bits = perm_compute_owner_only_bits(app);

    int level = FSP_LEVEL_PRIVATE;
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_rb_shared))) {
        level = FSP_LEVEL_SHARED;
    } else if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_rb_public))) {
        level = FSP_LEVEL_PUBLIC;
    }

    bool recursive = app->perm_target_is_dir &&
                     gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_recursive));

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
        perm_set_busy(app, true);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_SEND_SAVE_ERR));
    }
}

static void on_perm_share_add_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->perm_set_req_id != 0)
        return;

    const char *raw_user = gtk_entry_get_text(GTK_ENTRY(app->perm_entry_user));
    char clean_user[64] = {0};
    if (raw_user) {
        while (*raw_user == ' ' || *raw_user == '\t' || *raw_user == '\r' || *raw_user == '\n')
            ++raw_user;
        size_t ulen = strlen(raw_user);
        while (ulen > 0 && (raw_user[ulen - 1] == ' ' || raw_user[ulen - 1] == '\t' ||
                            raw_user[ulen - 1] == '\r' || raw_user[ulen - 1] == '\n')) {
            --ulen;
        }
        if (ulen >= sizeof(clean_user))
            ulen = sizeof(clean_user) - 1;
        if (ulen > 0) {
            memcpy(clean_user, raw_user, ulen);
            clean_user[ulen] = '\0';
        }
    }
    if (clean_user[0] == '\0') {
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_MISSING_INFO_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_MISSING_USER));
        return;
    }

    int role_idx =
        app->perm_combo_role ? gtk_combo_box_get_active(GTK_COMBO_BOX(app->perm_combo_role)) : 0;
    uint8_t mask =
        (role_idx == 1) ? (uint8_t)(FSP_ACCESS_READ | FSP_ACCESS_WRITE) : (uint8_t)FSP_ACCESS_READ;

    bool recursive = app->perm_target_is_dir &&
                     gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_recursive));
    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GRANT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", app->perm_target_path);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "%s", clean_user);
    if (app->perm_can_edit_owner) {
        snprintf(cmd.arg3, sizeof(cmd.arg3), "SHARED");
        cmd.set_perm_bits = true;
        cmd.perm_bits = perm_compute_owner_only_bits(app);
    }
    cmd.perm_mask = mask;
    cmd.recursive = recursive;

    snprintf(app->perm_pending_user, sizeof(app->perm_pending_user), "%s", clean_user);
    app->perm_pending_mask = mask;

    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->perm_set_req_id = id;
        perm_set_busy(app, true);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_SEND_ADD_ERR));
    }
}

static void on_perm_share_remove_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->perm_set_req_id != 0 || !app->perm_share_tree)
        return;

    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->perm_share_tree));
    GtkTreeModel *model = NULL;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) {
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_NO_SEL_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_NO_SEL_REMOVE));
        return;
    }

    gchar *target_user = NULL;
    gtk_tree_model_get(model, &iter, SHARE_COL_USER, &target_user, -1);
    if (!target_user)
        return;

    bool recursive = app->perm_target_is_dir &&
                     gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_recursive));
    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_REVOKE;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", app->perm_target_path);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "%s", target_user);
    cmd.recursive = recursive;

    snprintf(app->perm_pending_user, sizeof(app->perm_pending_user), "%s", target_user);
    app->perm_pending_mask = 0;
    g_free(target_user);

    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->perm_set_req_id = id;
        perm_set_busy(app, true);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_SEND_REMOVE_ERR));
    }
}

static void on_perm_cancel_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app && app->perm_dialog) {
        gtk_widget_destroy(app->perm_dialog);
        app->perm_dialog = NULL;
        app->perm_share_tree = NULL;
        app->perm_share_store = NULL;
        app->perm_set_req_id = 0;
    }
}

static gboolean on_perm_delete_event(GtkWidget *w, GdkEvent *e, gpointer user_data) {
    (void)w;
    (void)e;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app) {
        app->perm_dialog = NULL;
        app->perm_share_tree = NULL;
        app->perm_share_store = NULL;
        app->perm_set_req_id = 0;
    }
    return FALSE;
}

static bool perm_actor_is_owner(const fsp_gui_app_t *app, const fsp_perm_info_t *info) {
    if (!app || !info || info->owner_id == 0u)
        return false;
    if (app->current_user_id != 0u)
        return app->current_user_id == info->owner_id;
    return info->owner[0] != '\0' && strcmp(app->current_user, info->owner) == 0;
}

static void sync_perm_level_ui(fsp_gui_app_t *app) {
    if (!app || !app->perm_dialog)
        return;
    bool is_shared =
        app->perm_rb_shared && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_rb_shared));
    bool is_public =
        app->perm_rb_public && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_rb_public));

    if (app->perm_share_box)
        gtk_widget_set_visible(app->perm_share_box, is_shared);
    if (app->perm_chk_recursive)
        gtk_widget_set_visible(app->perm_chk_recursive, app->perm_target_is_dir);
    if (app->perm_lbl_level_desc) {
        fsp_msg_id_t desc_id = FSP_MSG_PERM_DESC_PRIVATE;
        if (is_shared)
            desc_id = FSP_MSG_PERM_DESC_SHARED;
        else if (is_public)
            desc_id = FSP_MSG_PERM_DESC_PUBLIC;
        gtk_label_set_text(GTK_LABEL(app->perm_lbl_level_desc), fsp_i18n_tr(app->lang, desc_id));
    }
}

static void on_perm_level_toggled(GtkToggleButton *btn, gpointer user_data) {
    if (!gtk_toggle_button_get_active(btn))
        return;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app && app->perm_target_is_dir && app->perm_initial_level != FSP_LEVEL_PRIVATE &&
        GTK_WIDGET(btn) == app->perm_rb_private && app->perm_chk_recursive) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_recursive), TRUE);
    }
    sync_perm_level_ui(app);
}

void gui_dialog_perm_open(fsp_gui_app_t *app, const char *remote_path,
                          const fsp_perm_info_t *info) {
    if (!app || !remote_path || !info)
        return;

    if (app->perm_dialog) {
        gtk_widget_destroy(app->perm_dialog);
        app->perm_dialog = NULL;
        app->perm_share_tree = NULL;
        app->perm_share_store = NULL;
    }

    if (remote_path != app->perm_target_path) {
        size_t plen = strnlen(remote_path, sizeof(app->perm_target_path) - 1u);
        memmove(app->perm_target_path, remote_path, plen);
        app->perm_target_path[plen] = '\0';
    }
    app->perm_set_req_id = 0;

    app->perm_dialog = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app->perm_dialog), fsp_i18n_tr(app->lang, FSP_MSG_PERM_TITLE));
    gtk_window_set_transient_for(GTK_WINDOW(app->perm_dialog), GTK_WINDOW(app->main_window));
    gtk_window_set_modal(GTK_WINDOW(app->perm_dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(app->perm_dialog), 460, 460);
    gtk_container_set_border_width(GTK_CONTAINER(app->perm_dialog), 12);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_add(GTK_CONTAINER(app->perm_dialog), vbox);

    char header[GUI_PATH_MAX + 96];
    if (info->owner[0] != '\0') {
        snprintf(header, sizeof(header), fsp_i18n_tr(app->lang, FSP_MSG_PERM_HEADER_OWNER_FMT),
                 app->perm_target_path, info->owner);
    } else {
        snprintf(header, sizeof(header), fsp_i18n_tr(app->lang, FSP_MSG_PERM_HEADER_ID_FMT),
                 app->perm_target_path, info->owner_id);
    }
    app->perm_lbl_path = gtk_label_new(header);
    gtk_widget_set_halign(app->perm_lbl_path, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(vbox), app->perm_lbl_path, FALSE, FALSE, 0);

    bool ow_r, ow_w, ow_s, gr_r, gr_w, gr_s, ot_r, ot_w, ot_s;
    gui_perm_flags_from_bits(info->perm_bits, &ow_r, &ow_w, &ow_s, &gr_r, &gr_w, &gr_s, &ot_r,
                             &ot_w, &ot_s);

    GtkWidget *level_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(level_box),
                       gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PERM_LBL_LEVEL)), FALSE, FALSE,
                       0);
    app->perm_rb_private =
        gtk_radio_button_new_with_label(NULL, fsp_i18n_tr(app->lang, FSP_MSG_PERM_RB_PRIVATE));
    app->perm_rb_shared = gtk_radio_button_new_with_label_from_widget(
        GTK_RADIO_BUTTON(app->perm_rb_private), fsp_i18n_tr(app->lang, FSP_MSG_PERM_RB_SHARED));
    app->perm_rb_public = gtk_radio_button_new_with_label_from_widget(
        GTK_RADIO_BUTTON(app->perm_rb_private), fsp_i18n_tr(app->lang, FSP_MSG_PERM_RB_PUBLIC));
    gtk_box_pack_start(GTK_BOX(level_box), app->perm_rb_private, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(level_box), app->perm_rb_shared, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(level_box), app->perm_rb_public, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), level_box, FALSE, FALSE, 0);

    app->perm_lbl_level_desc = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(app->perm_lbl_level_desc), TRUE);
    gtk_widget_set_halign(app->perm_lbl_level_desc, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(vbox), app->perm_lbl_level_desc, FALSE, FALSE, 0);

    app->perm_chk_readonly =
        gtk_check_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_CHK_READONLY));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_readonly), !ow_w);
    gtk_box_pack_start(GTK_BOX(vbox), app->perm_chk_readonly, FALSE, FALSE, 0);

    if (info->sharing_level == FSP_LEVEL_SHARED) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_rb_shared), TRUE);
    } else if (info->sharing_level == FSP_LEVEL_PUBLIC) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_rb_public), TRUE);
    } else {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_rb_private), TRUE);
    }

    app->perm_share_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_pack_start(GTK_BOX(vbox), app->perm_share_box, TRUE, TRUE, 0);

    GtkWidget *lbl_share = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PERM_LBL_SHARE_LIST));
    gtk_widget_set_halign(lbl_share, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(app->perm_share_box), lbl_share, FALSE, FALSE, 0);

    app->perm_share_store = gtk_list_store_new(SHARE_NUM_COLS, G_TYPE_STRING, G_TYPE_STRING);
    app->perm_share_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->perm_share_store));
    g_object_unref(app->perm_share_store);

    GtkCellRenderer *sr0 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *sc0 = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_PERM_COL_USER), sr0, "text", SHARE_COL_USER, NULL);
    gtk_tree_view_column_set_expand(sc0, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->perm_share_tree), sc0);

    GtkCellRenderer *sr1 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *sc1 = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_PERM_COL_RIGHTS), sr1, "text", SHARE_COL_MASK_STR, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->perm_share_tree), sc1);

    for (size_t i = 0; i < info->share_count; ++i) {
        char role_str[64];
        perm_format_role(app->lang, info->share_list[i].mask, role_str, sizeof(role_str));
        GtkTreeIter siter;
        gtk_list_store_append(app->perm_share_store, &siter);
        gtk_list_store_set(app->perm_share_store, &siter, SHARE_COL_USER,
                           info->share_list[i].username, SHARE_COL_MASK_STR, role_str, -1);
    }

    GtkWidget *share_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(share_scroll), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(share_scroll, -1, 110);
    gtk_container_add(GTK_CONTAINER(share_scroll), app->perm_share_tree);
    gtk_box_pack_start(GTK_BOX(app->perm_share_box), share_scroll, TRUE, TRUE, 0);

    GtkWidget *share_ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    app->perm_entry_user = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->perm_entry_user), "username");
    app->perm_combo_role = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->perm_combo_role),
                                   fsp_i18n_tr(app->lang, FSP_MSG_PERM_ROLE_VIEWER));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->perm_combo_role),
                                   fsp_i18n_tr(app->lang, FSP_MSG_PERM_ROLE_EDITOR));
    gtk_combo_box_set_active(GTK_COMBO_BOX(app->perm_combo_role), 0);
    app->perm_btn_add = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_ADD));
    app->perm_btn_remove =
        gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_REMOVE));
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_entry_user, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_combo_role, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_btn_add, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_btn_remove, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app->perm_share_box), share_ctrl, FALSE, FALSE, 0);

    app->perm_chk_recursive =
        gtk_check_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_CHK_RECURSIVE));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_recursive),
                                 app->perm_target_is_dir ? TRUE : FALSE);
    gtk_box_pack_start(GTK_BOX(vbox), app->perm_chk_recursive, FALSE, FALSE, 0);

    GtkWidget *btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btn_box, GTK_ALIGN_END);
    app->perm_btn_save = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_SAVE));
    GtkWidget *btn_cancel =
        gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_CANCEL));
    gtk_box_pack_start(GTK_BOX(btn_box), app->perm_btn_save, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btn_box), btn_cancel, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(vbox), btn_box, FALSE, FALSE, 0);

    g_signal_connect(app->perm_rb_private, "toggled", G_CALLBACK(on_perm_level_toggled), app);
    g_signal_connect(app->perm_rb_shared, "toggled", G_CALLBACK(on_perm_level_toggled), app);
    g_signal_connect(app->perm_rb_public, "toggled", G_CALLBACK(on_perm_level_toggled), app);
    g_signal_connect(app->perm_btn_add, "clicked", G_CALLBACK(on_perm_share_add_clicked), app);
    g_signal_connect(app->perm_btn_remove, "clicked", G_CALLBACK(on_perm_share_remove_clicked),
                     app);
    g_signal_connect(app->perm_btn_save, "clicked", G_CALLBACK(on_perm_save_clicked), app);
    g_signal_connect(btn_cancel, "clicked", G_CALLBACK(on_perm_cancel_clicked), app);
    g_signal_connect(app->perm_dialog, "delete-event", G_CALLBACK(on_perm_delete_event), app);

    app->perm_orig_ow_s = ow_s;
    app->perm_initial_level = info->sharing_level;
    app->perm_can_edit_owner = perm_actor_is_owner(app, info);
    app->perm_can_share = app->perm_can_edit_owner;

    perm_set_busy(app, false);
    gtk_widget_show_all(app->perm_dialog);
    sync_perm_level_ui(app);
}

void gui_dialog_perm_on_result(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev || !app->perm_dialog || ev->req_id != app->perm_set_req_id)
        return;

    app->perm_set_req_id = 0;
    perm_set_busy(app, false);

    if (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED ||
        ev->status == 0) {
        if (ev->cmd_type == CMD_PERM_GRANT && app->perm_share_store) {
            char role_str[64];
            perm_format_role(app->lang, app->perm_pending_mask, role_str, sizeof(role_str));

            GtkTreeIter iter;
            gboolean valid =
                gtk_tree_model_get_iter_first(GTK_TREE_MODEL(app->perm_share_store), &iter);
            bool updated = false;
            while (valid) {
                gchar *u = NULL;
                gtk_tree_model_get(GTK_TREE_MODEL(app->perm_share_store), &iter, SHARE_COL_USER, &u,
                                   -1);
                if (u && strcmp(u, app->perm_pending_user) == 0) {
                    gtk_list_store_set(app->perm_share_store, &iter, SHARE_COL_MASK_STR, role_str,
                                       -1);
                    updated = true;
                    g_free(u);
                    break;
                }
                g_free(u);
                valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(app->perm_share_store), &iter);
            }
            if (!updated) {
                gtk_list_store_append(app->perm_share_store, &iter);
                gtk_list_store_set(app->perm_share_store, &iter, SHARE_COL_USER,
                                   app->perm_pending_user, SHARE_COL_MASK_STR, role_str, -1);
            }
            if (app->perm_entry_user)
                gtk_entry_set_text(GTK_ENTRY(app->perm_entry_user), "");
            if (app->perm_can_edit_owner)
                app->perm_initial_level = FSP_LEVEL_SHARED;
        } else if (ev->cmd_type == CMD_PERM_REVOKE && app->perm_share_store) {
            GtkTreeIter iter;
            gboolean valid =
                gtk_tree_model_get_iter_first(GTK_TREE_MODEL(app->perm_share_store), &iter);
            while (valid) {
                gchar *u = NULL;
                gtk_tree_model_get(GTK_TREE_MODEL(app->perm_share_store), &iter, SHARE_COL_USER, &u,
                                   -1);
                if (u && strcmp(u, app->perm_pending_user) == 0) {
                    g_free(u);
                    gtk_list_store_remove(app->perm_share_store, &iter);
                    break;
                }
                g_free(u);
                valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(app->perm_share_store), &iter);
            }
        } else {
            gtk_widget_destroy(app->perm_dialog);
            app->perm_dialog = NULL;
            app->perm_share_tree = NULL;
            app->perm_share_store = NULL;
            gui_main_request_remote_list(app);
        }
    } else {
        char err[256];
        gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err, sizeof(err),
                                   app->lang);
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_ERR_TITLE), err);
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
        gui_dialog_show_error(GTK_WINDOW(app->search_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_MISSING_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_MISSING_INPUT));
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
        gui_dialog_show_error(GTK_WINDOW(app->search_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_SEND_ERR));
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
        gui_dialog_show_error(GTK_WINDOW(app->search_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_NO_SEL));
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
    gtk_window_set_title(GTK_WINDOW(app->search_dialog),
                         fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_TITLE));
    gtk_window_set_transient_for(GTK_WINDOW(app->search_dialog), GTK_WINDOW(app->main_window));
    gtk_window_set_default_size(GTK_WINDOW(app->search_dialog), 560, 380);
    gtk_container_set_border_width(GTK_CONTAINER(app->search_dialog), 12);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(app->search_dialog), vbox);

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(top), gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_LBL_KW)),
                       FALSE, FALSE, 0);
    app->search_entry_kw = gtk_entry_new();
    gtk_box_pack_start(GTK_BOX(top), app->search_entry_kw, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(top), gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_LBL_EXT)),
                       FALSE, FALSE, 0);
    app->search_entry_ext = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(app->search_entry_ext), 8);
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->search_entry_ext), ".pdf");
    gtk_box_pack_start(GTK_BOX(top), app->search_entry_ext, FALSE, FALSE, 0);
    app->search_btn_find =
        gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_BTN_FIND));
    gtk_box_pack_start(GTK_BOX(top), app->search_btn_find, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), top, FALSE, FALSE, 0);

    app->search_store =
        gtk_list_store_new(SEARCH_NUM_COLS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    app->search_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->search_store));
    g_object_unref(app->search_store);

    GtkCellRenderer *r0 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c0 = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_COL_PATH), r0, "text", SEARCH_COL_PATH, NULL);
    gtk_tree_view_column_set_expand(c0, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->search_tree), c0);

    GtkCellRenderer *r1 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c1 = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_COL_SIZE), r1, "text", SEARCH_COL_SIZE_STR, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->search_tree), c1);

    GtkCellRenderer *r2 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c2 = gtk_tree_view_column_new_with_attributes(
        fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_COL_OWNER), r2, "text", SEARCH_COL_OWNER, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->search_tree), c2);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(scroll), app->search_tree);
    gtk_box_pack_start(GTK_BOX(vbox), scroll, TRUE, TRUE, 0);

    app->search_btn_download =
        gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_BTN_DOWNLOAD));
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
        gui_main_format_error_lang(CMD_SEARCH, ev->status, ev->message, err, sizeof(err),
                                   app->lang);
        gui_dialog_show_error(GTK_WINDOW(app->search_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_SEARCH_ERR_TITLE), err);
    }
}

/* ============================================================================
 * Hộp thoại Cây thư mục Đích (Copy / Move + New Folder + Duplicate Conflict)
 * ========================================================================== */

enum {
    PICKER_COL_LABEL = 0,
    PICKER_COL_PATH,
    PICKER_COL_LOADED,
    PICKER_COL_PLACEHOLDER,
    PICKER_NUM_COLS
};

static void picker_set_busy(fsp_gui_app_t *app, bool busy) {
    if (!app)
        return;
    gboolean en = busy ? FALSE : TRUE;
    if (app->picker_btn_ok)
        gtk_widget_set_sensitive(app->picker_btn_ok, en);
    if (app->picker_btn_mkdir)
        gtk_widget_set_sensitive(app->picker_btn_mkdir, en);
    if (app->picker_entry_name)
        gtk_widget_set_sensitive(app->picker_entry_name, en);
}

static void picker_update_dest_label(fsp_gui_app_t *app) {
    if (!app || !app->picker_lbl_dest)
        return;
    gtk_label_set_text(GTK_LABEL(app->picker_lbl_dest), app->picker_dest_dir);
}

static void picker_add_loading_child(fsp_gui_app_t *app, GtkTreeIter *parent) {
    GtkTreeIter child;
    gtk_tree_store_append(app->picker_store, &child, parent);
    gtk_tree_store_set(app->picker_store, &child, PICKER_COL_LABEL,
                       fsp_i18n_tr(app->lang, FSP_MSG_PICKER_LOADING), PICKER_COL_PATH, "",
                       PICKER_COL_LOADED, TRUE, PICKER_COL_PLACEHOLDER, TRUE, -1);
}

static void picker_request_list_node(fsp_gui_app_t *app, const char *tree_path_str,
                                     const char *dir_vpath) {
    if (!app || app->closing || app->picker_list_req_id != 0 || !tree_path_str || !dir_vpath ||
        dir_vpath[0] == '\0')
        return;

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LIST;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", dir_vpath);

    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->picker_list_req_id = id;
        snprintf(app->picker_list_path, sizeof(app->picker_list_path), "%s", dir_vpath);
        snprintf(app->picker_list_tree_path, sizeof(app->picker_list_tree_path), "%s",
                 tree_path_str);
    }
}

static void on_picker_row_expanded(GtkTreeView *tree, GtkTreeIter *iter, GtkTreePath *path,
                                   gpointer user_data) {
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || !app->picker_store)
        return;

    gboolean loaded = FALSE;
    gboolean is_ph = FALSE;
    gchar *vpath = NULL;
    gtk_tree_model_get(GTK_TREE_MODEL(app->picker_store), iter, PICKER_COL_PATH, &vpath,
                       PICKER_COL_LOADED, &loaded, PICKER_COL_PLACEHOLDER, &is_ph, -1);
    if (!loaded && !is_ph && vpath && vpath[0] != '\0') {
        if (app->picker_list_req_id != 0) {
            gtk_tree_view_collapse_row(tree, path);
        } else {
            gchar *tp = gtk_tree_path_to_string(path);
            if (tp) {
                picker_request_list_node(app, tp, vpath);
                g_free(tp);
            }
        }
    }
    g_free(vpath);
}

static void on_picker_selection_changed(GtkTreeSelection *sel, gpointer user_data) {
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || !sel)
        return;
    GtkTreeModel *model = NULL;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter))
        return;
    gboolean is_ph = FALSE;
    gchar *vpath = NULL;
    gtk_tree_model_get(model, &iter, PICKER_COL_PATH, &vpath, PICKER_COL_PLACEHOLDER, &is_ph, -1);
    if (!is_ph && vpath && vpath[0] != '\0') {
        snprintf(app->picker_dest_dir, sizeof(app->picker_dest_dir), "%s", vpath);
        picker_update_dest_label(app);
    }
    g_free(vpath);
}

static void picker_send_op(fsp_gui_app_t *app, fsp_conflict_mode_t conflict) {
    if (!app || app->closing || app->picker_op_req_id != 0)
        return;

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = app->picker_is_move ? CMD_MOVE : CMD_COPY;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", app->picker_src_path);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "%s", app->picker_pending_dest);
    cmd.conflict_mode = conflict;

    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->picker_op_req_id = id;
        picker_set_busy(app, true);
    } else {
        gui_dialog_show_error(
            GTK_WINDOW(app->picker_dialog), fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
            fsp_i18n_tr(app->lang,
                        app->picker_is_move ? FSP_MSG_DLG_NET_MOVE_ERR : FSP_MSG_DLG_NET_COPY_ERR));
    }
}

static void on_picker_new_folder_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->picker_mkdir_req_id != 0 || app->picker_op_req_id != 0)
        return;

    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        fsp_i18n_tr(app->lang, FSP_MSG_DLG_MKDIR_TITLE), GTK_WINDOW(app->picker_dialog),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_CANCEL), GTK_RESPONSE_CANCEL,
        fsp_i18n_tr(app->lang, FSP_MSG_BTN_OK), GTK_RESPONSE_OK, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_container_add(GTK_CONTAINER(content), box);

    GtkWidget *lbl = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_DLG_MKDIR_PROMPT));
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);

    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);

    gtk_widget_show_all(dlg);
    gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
    char folder_name[GUI_NAME_MAX] = {0};
    if (resp == GTK_RESPONSE_OK) {
        const char *txt = gtk_entry_get_text(GTK_ENTRY(entry));
        if (txt && txt[0] != '\0')
            snprintf(folder_name, sizeof(folder_name), "%s", txt);
    }
    gtk_widget_destroy(dlg);
    if (folder_name[0] == '\0')
        return;

    /* Capture selected tree node path so we can refresh & expand it after mkdir succeeds */
    app->picker_mkdir_parent_tree_path[0] = '\0';
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->picker_tree));
    GtkTreeModel *model = NULL;
    GtkTreeIter iter;
    if (sel && gtk_tree_selection_get_selected(sel, &model, &iter)) {
        GtkTreePath *tp = gtk_tree_model_get_path(model, &iter);
        if (tp) {
            gchar *s = gtk_tree_path_to_string(tp);
            if (s) {
                snprintf(app->picker_mkdir_parent_tree_path,
                         sizeof(app->picker_mkdir_parent_tree_path), "%s", s);
                g_free(s);
            }
            gtk_tree_path_free(tp);
        }
    }
    snprintf(app->picker_mkdir_parent_dir, sizeof(app->picker_mkdir_parent_dir), "%s",
             app->picker_dest_dir);

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_MKDIR;
    gui_path_join(app->picker_dest_dir, folder_name, cmd.arg1, sizeof(cmd.arg1));

    uint64_t id = client_net_post(app->net, &cmd);
    if (id != 0) {
        app->picker_mkdir_req_id = id;
        picker_set_busy(app, true);
    } else {
        gui_dialog_show_error(GTK_WINDOW(app->picker_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_ERROR_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NET_MKDIR_ERR));
    }
}

static void on_picker_confirm_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (!app || app->closing || app->picker_op_req_id != 0 || app->picker_mkdir_req_id != 0)
        return;

    const char *dest_name =
        app->picker_entry_name ? gtk_entry_get_text(GTK_ENTRY(app->picker_entry_name)) : "";
    bool same_path = false;
    gui_picker_check_t chk =
        gui_picker_validate_dest(app->picker_src_path, app->picker_src_is_dir, app->picker_dest_dir,
                                 dest_name, app->picker_is_move, app->picker_pending_dest,
                                 sizeof(app->picker_pending_dest), &same_path);

    if (chk != GUI_PICKER_OK) {
        fsp_msg_id_t msg_id = FSP_MSG_PICKER_ERR_NAME;
        if (chk == GUI_PICKER_ERR_SELF_SUBTREE)
            msg_id = FSP_MSG_PICKER_ERR_SUBTREE;
        else if (chk == GUI_PICKER_ERR_SAME_LOCATION)
            msg_id = FSP_MSG_PICKER_ERR_SAME_LOC;
        gui_dialog_show_error(GTK_WINDOW(app->picker_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_NOTICE_TITLE),
                              fsp_i18n_tr(app->lang, msg_id));
        return;
    }

    app->picker_pending_same_path = same_path;
    picker_send_op(app, FSP_CONFLICT_FAIL);
}

static void on_picker_cancel_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app && app->picker_dialog) {
        gtk_widget_destroy(app->picker_dialog);
        app->picker_dialog = NULL;
        app->picker_tree = NULL;
        app->picker_store = NULL;
        app->picker_list_req_id = 0;
        app->picker_mkdir_req_id = 0;
        app->picker_op_req_id = 0;
    }
}

static gboolean on_picker_delete_event(GtkWidget *w, GdkEvent *e, gpointer user_data) {
    (void)w;
    (void)e;
    fsp_gui_app_t *app = (fsp_gui_app_t *)user_data;
    if (app) {
        app->picker_dialog = NULL;
        app->picker_tree = NULL;
        app->picker_store = NULL;
        app->picker_list_req_id = 0;
        app->picker_mkdir_req_id = 0;
        app->picker_op_req_id = 0;
    }
    return FALSE;
}

void gui_dialog_picker_open(fsp_gui_app_t *app, bool is_move, const char *src_path,
                            const char *src_name, bool src_is_dir) {
    if (!app || !src_path || !src_name)
        return;

    if (app->picker_dialog) {
        gtk_widget_destroy(app->picker_dialog);
        app->picker_dialog = NULL;
        app->picker_tree = NULL;
        app->picker_store = NULL;
    }

    app->picker_is_move = is_move;
    app->picker_src_is_dir = src_is_dir;
    app->picker_pending_same_path = false;
    app->picker_list_req_id = 0;
    app->picker_mkdir_req_id = 0;
    app->picker_op_req_id = 0;
    snprintf(app->picker_src_path, sizeof(app->picker_src_path), "%s", src_path);
    snprintf(app->picker_src_name, sizeof(app->picker_src_name), "%s", src_name);
    snprintf(app->picker_dest_dir, sizeof(app->picker_dest_dir), "%s",
             app->main_state.remote_cwd[0] ? app->main_state.remote_cwd : "/");

    app->picker_dialog = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(
        GTK_WINDOW(app->picker_dialog),
        fsp_i18n_tr(app->lang, is_move ? FSP_MSG_PICKER_MOVE_TITLE : FSP_MSG_PICKER_COPY_TITLE));
    gtk_window_set_transient_for(GTK_WINDOW(app->picker_dialog), GTK_WINDOW(app->main_window));
    gtk_window_set_modal(GTK_WINDOW(app->picker_dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(app->picker_dialog), 500, 420);
    gtk_window_set_position(GTK_WINDOW(app->picker_dialog), GTK_WIN_POS_CENTER_ON_PARENT);
    gtk_container_set_border_width(GTK_CONTAINER(app->picker_dialog), 12);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(app->picker_dialog), vbox);

    char hdr_buf[GUI_PATH_MAX + 64];
    snprintf(hdr_buf, sizeof(hdr_buf), fsp_i18n_tr(app->lang, FSP_MSG_PICKER_HEADER_FMT), src_path);
    GtkWidget *lbl_hdr = gtk_label_new(hdr_buf);
    gtk_widget_set_halign(lbl_hdr, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(lbl_hdr), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_pack_start(GTK_BOX(vbox), lbl_hdr, FALSE, FALSE, 0);

    GtkWidget *lbl_tree = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PICKER_LBL_TREE));
    gtk_widget_set_halign(lbl_tree, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(vbox), lbl_tree, FALSE, FALSE, 0);

    app->picker_store = gtk_tree_store_new(PICKER_NUM_COLS, G_TYPE_STRING, G_TYPE_STRING,
                                           G_TYPE_BOOLEAN, G_TYPE_BOOLEAN);
    app->picker_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->picker_store));
    g_object_unref(app->picker_store);
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(app->picker_tree), FALSE);

    GtkCellRenderer *r0 = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c0 =
        gtk_tree_view_column_new_with_attributes("Folder", r0, "text", PICKER_COL_LABEL, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(app->picker_tree), c0);

    const char *home_dir =
        app->main_state.remote_home[0] ? app->main_state.remote_home : app->main_state.remote_cwd;
    if (home_dir[0] == '\0')
        home_dir = "/";

    /* Root 0: Home (/home/<user>) */
    char home_lbl[GUI_PATH_MAX + 64];
    snprintf(home_lbl, sizeof(home_lbl), fsp_i18n_tr(app->lang, FSP_MSG_PICKER_ROOT_HOME_FMT),
             home_dir);
    GtkTreeIter home_iter;
    gtk_tree_store_append(app->picker_store, &home_iter, NULL);
    gtk_tree_store_set(app->picker_store, &home_iter, PICKER_COL_LABEL, home_lbl, PICKER_COL_PATH,
                       home_dir, PICKER_COL_LOADED, FALSE, PICKER_COL_PLACEHOLDER, FALSE, -1);
    picker_add_loading_child(app, &home_iter);

    /* Root 1: Server Root (/) for browsing shared/public directories */
    if (strcmp(home_dir, "/") != 0) {
        GtkTreeIter root_iter;
        gtk_tree_store_append(app->picker_store, &root_iter, NULL);
        gtk_tree_store_set(app->picker_store, &root_iter, PICKER_COL_LABEL,
                           fsp_i18n_tr(app->lang, FSP_MSG_PICKER_ROOT_SERVER), PICKER_COL_PATH, "/",
                           PICKER_COL_LOADED, FALSE, PICKER_COL_PLACEHOLDER, FALSE, -1);
        picker_add_loading_child(app, &root_iter);
    }

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), app->picker_tree);
    gtk_box_pack_start(GTK_BOX(vbox), scroll, TRUE, TRUE, 0);

    /* Destination & Name grid */
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);

    GtkWidget *lbl_d = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PICKER_LBL_DEST));
    gtk_widget_set_halign(lbl_d, GTK_ALIGN_START);
    app->picker_lbl_dest = gtk_label_new(app->picker_dest_dir);
    gtk_widget_set_halign(app->picker_lbl_dest, GTK_ALIGN_START);
    gtk_widget_set_hexpand(app->picker_lbl_dest, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(app->picker_lbl_dest), PANGO_ELLIPSIZE_START);

    GtkWidget *lbl_n = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PICKER_LBL_NAME));
    gtk_widget_set_halign(lbl_n, GTK_ALIGN_START);
    app->picker_entry_name = gtk_entry_new();
    gtk_widget_set_hexpand(app->picker_entry_name, TRUE);
    gtk_entry_set_text(GTK_ENTRY(app->picker_entry_name), src_name);

    gtk_grid_attach(GTK_GRID(grid), lbl_d, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->picker_lbl_dest, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), lbl_n, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), app->picker_entry_name, 1, 1, 1, 1);
    gtk_box_pack_start(GTK_BOX(vbox), grid, FALSE, FALSE, 0);

    /* Bottom action bar: [+ New Folder]  ...  [Cancel] [Copy/Move Here] */
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    app->picker_btn_mkdir =
        gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PICKER_BTN_NEW_FOLDER));
    GtkWidget *btn_cancel =
        gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_CANCEL));
    app->picker_btn_ok = gtk_button_new_with_label(fsp_i18n_tr(
        app->lang, is_move ? FSP_MSG_PICKER_BTN_MOVE_HERE : FSP_MSG_PICKER_BTN_COPY_HERE));

    gtk_box_pack_start(GTK_BOX(bar), app->picker_btn_mkdir, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bar), app->picker_btn_ok, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bar), btn_cancel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);

    g_signal_connect(app->picker_tree, "row-expanded", G_CALLBACK(on_picker_row_expanded), app);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(app->picker_tree)), "changed",
                     G_CALLBACK(on_picker_selection_changed), app);
    g_signal_connect(app->picker_btn_mkdir, "clicked", G_CALLBACK(on_picker_new_folder_clicked),
                     app);
    g_signal_connect(app->picker_btn_ok, "clicked", G_CALLBACK(on_picker_confirm_clicked), app);
    g_signal_connect(app->picker_entry_name, "activate", G_CALLBACK(on_picker_confirm_clicked),
                     app);
    g_signal_connect(btn_cancel, "clicked", G_CALLBACK(on_picker_cancel_clicked), app);
    g_signal_connect(app->picker_dialog, "delete-event", G_CALLBACK(on_picker_delete_event), app);

    gtk_widget_show_all(app->picker_dialog);

    /* Auto-select & auto-expand Home root immediately */
    GtkTreePath *tp_home = gtk_tree_path_new_from_string("0");
    if (tp_home) {
        if (strcmp(app->picker_dest_dir, home_dir) == 0) {
            GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->picker_tree));
            if (sel)
                gtk_tree_selection_select_path(sel, tp_home);
        }
        gtk_tree_view_expand_row(GTK_TREE_VIEW(app->picker_tree), tp_home, FALSE);
        gtk_tree_path_free(tp_home);
    }
}

void gui_dialog_picker_on_list_result(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev || !app->picker_dialog || !app->picker_store ||
        ev->req_id != app->picker_list_req_id)
        return;

    app->picker_list_req_id = 0;

    GtkTreeModel *model = GTK_TREE_MODEL(app->picker_store);
    GtkTreeIter parent;
    if (!gtk_tree_model_get_iter_from_string(model, &parent, app->picker_list_tree_path))
        return;

    /* Remove old children (Loading placeholder or stale entries) */
    GtkTreeIter child;
    while (gtk_tree_model_iter_children(model, &child, &parent)) {
        gtk_tree_store_remove(app->picker_store, &child);
    }

    if (ev->status == (int)FSP_STATUS_OK) {
        for (size_t i = 0; i < ev->dir_count; ++i) {
            const fsp_dir_entry_t *e = &ev->dir_entries[i];
            if (!e->is_dir)
                continue;
            char full[GUI_PATH_MAX];
            gui_path_join(app->picker_list_path, e->name, full, sizeof(full));
            char label[GUI_NAME_MAX + 8];
            snprintf(label, sizeof(label), "%s/", e->name);

            GtkTreeIter row;
            gtk_tree_store_append(app->picker_store, &row, &parent);
            gtk_tree_store_set(app->picker_store, &row, PICKER_COL_LABEL, label, PICKER_COL_PATH,
                               full, PICKER_COL_LOADED, FALSE, PICKER_COL_PLACEHOLDER, FALSE, -1);
            picker_add_loading_child(app, &row);
        }
        gtk_tree_store_set(app->picker_store, &parent, PICKER_COL_LOADED, TRUE, -1);
        GtkTreePath *tp = gtk_tree_model_get_path(model, &parent);
        if (tp) {
            gtk_tree_view_expand_row(GTK_TREE_VIEW(app->picker_tree), tp, FALSE);
            gtk_tree_path_free(tp);
        }
    } else {
        gtk_tree_store_set(app->picker_store, &parent, PICKER_COL_LOADED, FALSE, -1);
        picker_add_loading_child(app, &parent);
    }
}

void gui_dialog_picker_on_mkdir_result(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev || !app->picker_dialog || ev->req_id != app->picker_mkdir_req_id)
        return;

    app->picker_mkdir_req_id = 0;
    picker_set_busy(app, false);

    if (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED) {
        if (app->picker_mkdir_parent_tree_path[0] != '\0') {
            picker_request_list_node(app, app->picker_mkdir_parent_tree_path,
                                     app->picker_mkdir_parent_dir);
        }
        gui_main_request_remote_list(app);
    } else {
        char err[256];
        gui_main_format_error_lang(CMD_MKDIR, ev->status, ev->message, err, sizeof(err), app->lang);
        gui_dialog_show_error(GTK_WINDOW(app->picker_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_DLG_OP_FAILED_TITLE), err);
    }
}

void gui_dialog_picker_on_op_result(fsp_gui_app_t *app, const client_net_event_t *ev) {
    if (!app || !ev || !app->picker_dialog || ev->req_id != app->picker_op_req_id)
        return;

    app->picker_op_req_id = 0;
    picker_set_busy(app, false);

    if (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED) {
        gtk_widget_destroy(app->picker_dialog);
        app->picker_dialog = NULL;
        app->picker_tree = NULL;
        app->picker_store = NULL;
        gui_main_request_remote_list(app);
        return;
    }

    if (ev->status == (int)FSP_STATUS_CONFLICT) {
        char base_name[GUI_NAME_MAX], parent_dir[GUI_PATH_MAX], msg[GUI_PATH_MAX + 256];
        gui_path_basename(app->picker_pending_dest, base_name, sizeof(base_name));
        gui_path_parent(app->picker_pending_dest, parent_dir, sizeof(parent_dir));

        if (app->picker_pending_same_path) {
            snprintf(msg, sizeof(msg), fsp_i18n_tr(app->lang, FSP_MSG_CONFLICT_MSG_SAME_FMT),
                     base_name);
        } else {
            snprintf(msg, sizeof(msg), fsp_i18n_tr(app->lang, FSP_MSG_CONFLICT_MSG_FMT), base_name,
                     parent_dir);
        }

        GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(app->picker_dialog),
                                                GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", msg);
        gtk_window_set_title(GTK_WINDOW(dlg), fsp_i18n_tr(app->lang, FSP_MSG_CONFLICT_TITLE));
        gtk_dialog_add_button(GTK_DIALOG(dlg), fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_CANCEL),
                              GTK_RESPONSE_CANCEL);
        gtk_dialog_add_button(GTK_DIALOG(dlg), fsp_i18n_tr(app->lang, FSP_MSG_CONFLICT_BTN_RENAME),
                              GTK_RESPONSE_YES);
        if (!app->picker_pending_same_path) {
            gtk_dialog_add_button(GTK_DIALOG(dlg),
                                  fsp_i18n_tr(app->lang, FSP_MSG_CONFLICT_BTN_OVERWRITE),
                                  GTK_RESPONSE_APPLY);
        }
        gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_YES);

        gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);

        if (resp == GTK_RESPONSE_YES) {
            picker_send_op(app, FSP_CONFLICT_RENAME);
        } else if (resp == GTK_RESPONSE_APPLY && !app->picker_pending_same_path) {
            picker_send_op(app, FSP_CONFLICT_OVERWRITE);
        }
        return;
    }

    char err[256];
    gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err, sizeof(err), app->lang);
    gui_dialog_show_error(GTK_WINDOW(app->picker_dialog),
                          fsp_i18n_tr(app->lang, FSP_MSG_DLG_OP_FAILED_TITLE), err);
}
