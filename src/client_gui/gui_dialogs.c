#include <stdio.h>
#include <string.h>

#include "client/gui.h"

enum { SEARCH_COL_PATH = 0, SEARCH_COL_SIZE_STR, SEARCH_COL_OWNER, SEARCH_NUM_COLS };
enum { SHARE_COL_USER = 0, SHARE_COL_MASK_STR, SHARE_NUM_COLS };

static void perm_format_mask(uint8_t mask, char *out, size_t out_size) {
    snprintf(out, out_size, "%c%c%c", (mask & FSP_ACCESS_READ) ? 'r' : '-',
             (mask & FSP_ACCESS_WRITE) ? 'w' : '-', (mask & FSP_ACCESS_SHARE) ? 's' : '-');
}

static void perm_set_busy(fsp_gui_app_t *app, bool busy) {
    if (!app)
        return;
    gboolean owner_sens = (!busy && app->perm_can_edit_owner) ? TRUE : FALSE;
    gboolean share_sens = (!busy && app->perm_can_share) ? TRUE : FALSE;
    if (app->perm_btn_save)
        gtk_widget_set_sensitive(app->perm_btn_save, owner_sens);
    if (app->perm_btn_add)
        gtk_widget_set_sensitive(app->perm_btn_add, share_sens);
    if (app->perm_btn_remove)
        gtk_widget_set_sensitive(app->perm_btn_remove, share_sens);
    if (app->perm_entry_user)
        gtk_widget_set_sensitive(app->perm_entry_user, share_sens);
    if (app->perm_chk_share_r)
        gtk_widget_set_sensitive(app->perm_chk_share_r, share_sens);
    if (app->perm_chk_share_w)
        gtk_widget_set_sensitive(app->perm_chk_share_w, share_sens);
    if (app->perm_chk_share_s)
        gtk_widget_set_sensitive(app->perm_chk_share_s, share_sens);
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
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_w)), app->perm_orig_ow_s,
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

    uint8_t mask = 0;
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_share_r)))
        mask |= FSP_ACCESS_READ;
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_share_w)))
        mask |= FSP_ACCESS_WRITE;
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_share_s)))
        mask |= FSP_ACCESS_SHARE;

    if (mask == 0) {
        gui_dialog_show_error(GTK_WINDOW(app->perm_dialog),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_MISSING_MASK_TITLE),
                              fsp_i18n_tr(app->lang, FSP_MSG_PERM_MISSING_MASK));
        return;
    }

    bool recursive = app->perm_target_is_dir &&
                     gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_chk_recursive));
    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GRANT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", app->perm_target_path);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "%s", clean_user);
    if (app->perm_can_edit_owner && app->perm_initial_level != FSP_LEVEL_SHARED)
        snprintf(cmd.arg3, sizeof(cmd.arg3), "SHARED");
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

static bool perm_actor_is_owner_or_admin(const fsp_gui_app_t *app, const fsp_perm_info_t *info) {
    if (!app || !info)
        return false;
    if (app->current_user_id != 0u)
        return app->current_user_id == 1u || app->current_user_id == info->owner_id;
    return info->owner[0] != '\0' && strcmp(app->current_user, info->owner) == 0;
}

static void sync_perm_level_ui(fsp_gui_app_t *app) {
    if (!app || !app->perm_dialog)
        return;
    bool is_private = app->perm_rb_private &&
                      gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_rb_private));
    bool is_shared =
        app->perm_rb_shared && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->perm_rb_shared));

    if (app->perm_share_box)
        gtk_widget_set_visible(app->perm_share_box, is_shared);
    if (app->perm_chk_recursive)
        gtk_widget_set_visible(app->perm_chk_recursive, app->perm_target_is_dir);

    bool group_en = app->perm_can_edit_owner && !is_private;
    if (app->perm_chk_gr_r)
        gtk_widget_set_sensitive(app->perm_chk_gr_r, group_en);
    if (app->perm_chk_gr_w)
        gtk_widget_set_sensitive(app->perm_chk_gr_w, group_en);
    if (app->perm_chk_gr_s)
        gtk_widget_set_sensitive(app->perm_chk_gr_s, group_en);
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

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    gtk_box_pack_start(GTK_BOX(vbox), grid, FALSE, FALSE, 0);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PERM_COL_READ)), 1,
                    0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PERM_COL_WRITE)),
                    2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PERM_COL_SHARE)),
                    3, 0, 1, 1);

    GtkWidget *lbl_ow = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PERM_ROW_OWNER));
    GtkWidget *lbl_gr = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PERM_ROW_GROUP));
    GtkWidget *lbl_ot = gtk_label_new(fsp_i18n_tr(app->lang, FSP_MSG_PERM_ROW_OTHERS));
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
    /* Owner always has Read & Share (SRS FR-6 Step 2); lock those two checkboxes */
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_r), TRUE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_w), ow_w);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ow_s), TRUE);
    gtk_widget_set_sensitive(app->perm_chk_ow_r, FALSE);
    gtk_widget_set_sensitive(app->perm_chk_ow_s, FALSE);

    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_r), gr_r);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_w), gr_w);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_gr_s), gr_s);

    /* Others bits are not used by can_access (SRS FR-6); keep read-only with hint */
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_r), ot_r);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_w), ot_w);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_ot_s), ot_s);
    gtk_widget_set_sensitive(app->perm_chk_ot_r, FALSE);
    gtk_widget_set_sensitive(app->perm_chk_ot_w, FALSE);
    gtk_widget_set_sensitive(app->perm_chk_ot_s, FALSE);

    gtk_widget_set_tooltip_text(lbl_ow, fsp_i18n_tr(app->lang, FSP_MSG_PERM_HINT_OWNER));
    gtk_widget_set_tooltip_text(lbl_gr, fsp_i18n_tr(app->lang, FSP_MSG_PERM_HINT_GROUP));
    gtk_widget_set_tooltip_text(lbl_ot, fsp_i18n_tr(app->lang, FSP_MSG_PERM_HINT_OTHERS));

    char hint_buf[512];
    snprintf(hint_buf, sizeof(hint_buf), "• %s\n• %s",
             fsp_i18n_tr(app->lang, FSP_MSG_PERM_HINT_GROUP),
             fsp_i18n_tr(app->lang, FSP_MSG_PERM_HINT_OTHERS));
    GtkWidget *lbl_hint = gtk_label_new(hint_buf);
    gtk_label_set_line_wrap(GTK_LABEL(lbl_hint), TRUE);
    gtk_widget_set_halign(lbl_hint, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(vbox), lbl_hint, FALSE, FALSE, 0);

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
        char mask_str[8];
        perm_format_mask(info->share_list[i].mask, mask_str, sizeof(mask_str));
        GtkTreeIter siter;
        gtk_list_store_append(app->perm_share_store, &siter);
        gtk_list_store_set(app->perm_share_store, &siter, SHARE_COL_USER,
                           info->share_list[i].username, SHARE_COL_MASK_STR, mask_str, -1);
    }

    GtkWidget *share_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(share_scroll), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(share_scroll, -1, 100);
    gtk_container_add(GTK_CONTAINER(share_scroll), app->perm_share_tree);
    gtk_box_pack_start(GTK_BOX(app->perm_share_box), share_scroll, TRUE, TRUE, 0);

    GtkWidget *share_ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    app->perm_entry_user = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->perm_entry_user), "username");
    app->perm_chk_share_r = gtk_check_button_new_with_label("r");
    app->perm_chk_share_w = gtk_check_button_new_with_label("w");
    app->perm_chk_share_s = gtk_check_button_new_with_label("s");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->perm_chk_share_r), TRUE);
    app->perm_btn_add = gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_ADD));
    app->perm_btn_remove =
        gtk_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_BTN_REMOVE));
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_entry_user, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_chk_share_r, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_chk_share_w, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_chk_share_s, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_btn_add, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(share_ctrl), app->perm_btn_remove, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app->perm_share_box), share_ctrl, FALSE, FALSE, 0);

    app->perm_chk_recursive =
        gtk_check_button_new_with_label(fsp_i18n_tr(app->lang, FSP_MSG_PERM_CHK_RECURSIVE));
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
    app->perm_can_edit_owner = perm_actor_is_owner_or_admin(app, info);
    app->perm_can_share = info->can_share || app->perm_can_edit_owner;

    gtk_widget_set_sensitive(app->perm_chk_ow_w, app->perm_can_edit_owner);
    gtk_widget_set_sensitive(app->perm_rb_private, app->perm_can_edit_owner);
    gtk_widget_set_sensitive(app->perm_rb_shared, app->perm_can_edit_owner);
    gtk_widget_set_sensitive(app->perm_rb_public, app->perm_can_edit_owner);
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
            char mask_str[8];
            perm_format_mask(app->perm_pending_mask, mask_str, sizeof(mask_str));

            GtkTreeIter iter;
            gboolean valid =
                gtk_tree_model_get_iter_first(GTK_TREE_MODEL(app->perm_share_store), &iter);
            bool updated = false;
            while (valid) {
                gchar *u = NULL;
                gtk_tree_model_get(GTK_TREE_MODEL(app->perm_share_store), &iter, SHARE_COL_USER, &u,
                                   -1);
                if (u && strcmp(u, app->perm_pending_user) == 0) {
                    gtk_list_store_set(app->perm_share_store, &iter, SHARE_COL_MASK_STR, mask_str,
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
                                   app->perm_pending_user, SHARE_COL_MASK_STR, mask_str, -1);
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
