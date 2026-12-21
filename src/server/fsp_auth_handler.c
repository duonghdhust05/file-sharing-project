#include "server/fsp_auth_handler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/FSPProtocol.h"
#include "common/fsp_json.h"
#include "common/fsp_packet.h"
#include "server/fsp_perm.h"
#include "server/fsp_session.h"
#include "server/fsp_transfer.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"

static bool auth_payload_is_valid_json(const fsp_frame_t *req) {
    const char *json = (const char *)req->payload;
    if (!json || req->payload_len == 0 || req->payload_len > FSP_BUFFER_SIZE)
        return false;
    if (memchr(json, '\0', req->payload_len) != NULL || strchr(json, '\n') != NULL)
        return false;
    return fsp_json_validate(json) == 0;
}

static fsp_status_t auth_validate_session(client_ctx_t *ctx, const fsp_frame_t *req,
                                          bool require_user, bool bind_ctx, fsp_session_t *out_sess,
                                          char out_token[65]) {
    if (!req->payload || req->payload_len == 0)
        return FSP_STATUS_UNAUTHORIZED;
    if (!auth_payload_is_valid_json(req))
        return FSP_STATUS_BAD_REQUEST;

    char token[65] = {0};
    if (fsp_json_get_str((const char *)req->payload, "token", token, sizeof(token)) != 0 ||
        token[0] == '\0') {
        return FSP_STATUS_UNAUTHORIZED;
    }
    if (ctx->token[0] != '\0' && strcmp(ctx->token, token) != 0)
        return FSP_STATUS_UNAUTHORIZED;

    fsp_session_t sess;
    if (fsp_session_validate(token, &sess) != 0)
        return FSP_STATUS_UNAUTHORIZED;
    if (require_user && fsp_user_find_by_id(sess.user_id, NULL) != 0)
        return FSP_STATUS_UNAUTHORIZED;

    if (bind_ctx) {
        snprintf(ctx->token, sizeof(ctx->token), "%s", token);
        ctx->user_id = sess.user_id;
        snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", sess.cwd);
    }
    if (out_sess)
        *out_sess = sess;
    if (out_token)
        snprintf(out_token, 65, "%s", token);
    return FSP_STATUS_OK;
}

static fsp_status_t auth_extract_norm_path(const fsp_frame_t *req, const fsp_session_t *sess,
                                           char out_path[FSP_PATH_MAX], const char **out_msg) {
    char raw_path[FSP_PATH_MAX] = {0};
    if (fsp_json_get_str((const char *)req->payload, "path", raw_path, sizeof(raw_path)) != 0) {
        *out_msg = "Thieu path";
        return FSP_STATUS_BAD_REQUEST;
    }
    const char *cwd = (sess->cwd[0] == '/') ? sess->cwd : "/";
    fsp_status_t norm_st = fsp_vfs_normalize_virtual(cwd, raw_path, out_path);
    if (norm_st != FSP_STATUS_OK) {
        *out_msg = (norm_st == FSP_STATUS_FORBIDDEN) ? "Duong dan khong duoc phep"
                                                     : "Duong dan khong hop le";
    }
    return norm_st;
}

static int handle_auth_register(client_ctx_t *ctx, const fsp_frame_t *req) {
    if (!auth_payload_is_valid_json(req)) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                              "Payload JSON khong hop le");
    }

    char username[64] = {0}, password[129] = {0}, full_name[128] = {0};
    if (fsp_json_get_str((const char *)req->payload, "username", username, sizeof(username)) != 0 ||
        fsp_json_get_str((const char *)req->payload, "password", password, sizeof(password)) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                              "Thieu username hoac password");
    }

    fsp_json_get_str((const char *)req->payload, "full_name", full_name, sizeof(full_name));

    uint32_t user_id = 0;
    int rc = fsp_user_register(username, password, full_name[0] ? full_name : NULL, &user_id);
    if (rc != (int)FSP_STATUS_CREATED) {
        const char *msg =
            (rc == (int)FSP_STATUS_CONFLICT) ? "Ten nguoi dung da ton tai" : "Dang ky that bai";
        return fsp_send_error(ctx->fd, req->event, rc, msg);
    }

    /* Tạo thư mục home cá nhân mặc định /home/<username> */
    char home_path[FSP_PATH_MAX];
    rc = fsp_vfs_prepare_home(user_id, home_path);
    if (rc != FSP_STATUS_OK) {
        (void)fsp_user_remove(user_id);
        return fsp_send_error(ctx->fd, req->event, rc, "Khong the tao thu muc home");
    }

    char fields[128];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_int(&jf, "user_id", user_id);
    if (jf.overflow) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
                              "Loi dong goi JSON phan hoi");
    }

    return fsp_send_response(ctx->fd, req->event, (int)FSP_STATUS_CREATED, fields, NULL);
}

static int handle_auth_login(client_ctx_t *ctx, const fsp_frame_t *req) {
    if (!auth_payload_is_valid_json(req)) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                              "Payload JSON khong hop le");
    }

    char username[64] = {0}, password[129] = {0};
    if (fsp_json_get_str((const char *)req->payload, "username", username, sizeof(username)) != 0 ||
        fsp_json_get_str((const char *)req->payload, "password", password, sizeof(password)) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                              "Thieu username hoac password");
    }

    if (fsp_user_is_locked_out(username)) {
        return fsp_send_error(
            ctx->fd, req->event, (int)FSP_STATUS_UNAUTHORIZED,
            "Tai khoan bi tam khoa do dang nhap sai qua 5 lan. Thu lai sau 5 phut.");
    }

    fsp_user_t user;
    int rc = fsp_user_verify_login(username, password, &user);
    if (rc != (int)FSP_STATUS_OK) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_UNAUTHORIZED,
                              "Sai ten dang nhap hoac mat khau");
    }

    char home_path[FSP_PATH_MAX];
    rc = fsp_vfs_prepare_home(user.id, home_path);
    if (rc != FSP_STATUS_OK)
        return fsp_send_error(ctx->fd, req->event, rc, "Khong the chuan bi thu muc home");

    char group_path[FSP_PATH_MAX] = {0};
    rc = fsp_vfs_prepare_group_workspace(user.id, group_path);
    if (rc != FSP_STATUS_OK)
        return fsp_send_error(ctx->fd, req->event, rc, "Khong the chuan bi khong gian nhom");

    char token[65];
    int src = fsp_session_create(user.id, user.username, token, sizeof(token));
    if (src == FSP_SESSION_ERR_LIMIT && ctx->token[0] != '\0' && ctx->user_id == user.id) {
        if (fsp_transfer_abort(ctx) != 0) {
            return fsp_send_error(ctx->fd, req->event, FSP_STATUS_INTERNAL_SERVER_ERROR,
                                  "Khong the don dep upload cu");
        }
        (void)fsp_session_destroy(ctx->token);
        ctx->token[0] = '\0';
        ctx->user_id = 0;
        ctx->cwd[0] = '\0';
        src = fsp_session_create(user.id, user.username, token, sizeof(token));
    }
    if (src == FSP_SESSION_ERR_LIMIT) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_CONFLICT,
                              "Tai khoan da dat gioi han phien dang nhap dong thoi");
    }
    if (src != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
                              "Khong the khoi tao phien lam viec");
    }

    if (fsp_session_set_cwd(token, home_path) != 0) {
        fsp_session_destroy(token);
        return fsp_send_error(ctx->fd, req->event, FSP_STATUS_INTERNAL_SERVER_ERROR,
                              "Khong the dat thu muc hien tai");
    }
    char fields[FSP_PATH_MAX * 6 + 128];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_int(&jf, "user_id", user.id);
    fsp_jf_str(&jf, "token", token);
    fsp_jf_str(&jf, "home", home_path);
    if (group_path[0] != '\0')
        fsp_jf_str(&jf, "group_workspace", group_path);
    if (jf.overflow) {
        fsp_session_destroy(token);
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
                              "Loi dong goi JSON phan hoi");
    }

    if (fsp_transfer_abort(ctx) != 0) {
        fsp_session_destroy(token);
        return fsp_send_error(ctx->fd, req->event, FSP_STATUS_INTERNAL_SERVER_ERROR,
                              "Khong the don dep upload cu");
    }
    if (ctx->token[0])
        fsp_session_destroy(ctx->token);
    snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", home_path);
    snprintf(ctx->token, sizeof(ctx->token), "%s", token);
    ctx->user_id = user.id;

    return fsp_send_response(ctx->fd, req->event, (int)FSP_STATUS_OK, fields, NULL);
}

static int handle_auth_logout(client_ctx_t *ctx, const fsp_frame_t *req) {
    char token[65] = {0};
    fsp_status_t auth_st = auth_validate_session(ctx, req, false, false, NULL, token);
    if (auth_st != FSP_STATUS_OK) {
        const char *msg = (auth_st == FSP_STATUS_BAD_REQUEST)
                              ? "Payload JSON khong hop le"
                              : "Phien khong ton tai hoac da het han";
        return fsp_send_error(ctx->fd, req->event, (int)auth_st, msg);
    }

    if (fsp_transfer_abort(ctx) != 0)
        return fsp_send_error(ctx->fd, req->event, FSP_STATUS_INTERNAL_SERVER_ERROR,
                              "Khong the don dep upload");
    fsp_session_destroy(token);
    ctx->token[0] = '\0';
    ctx->user_id = 0;
    ctx->cwd[0] = '\0';

    return fsp_send_response(ctx->fd, req->event, (int)FSP_STATUS_OK, NULL, NULL);
}

static int handle_perm_get(client_ctx_t *ctx, const fsp_frame_t *req) {
    fsp_session_t sess;
    fsp_status_t auth_st = auth_validate_session(ctx, req, true, true, &sess, NULL);
    if (auth_st != FSP_STATUS_OK) {
        const char *msg = (auth_st == FSP_STATUS_BAD_REQUEST) ? "Payload JSON khong hop le"
                                                              : "Token khong hop le";
        return fsp_send_error(ctx->fd, req->event, (int)auth_st, msg);
    }

    char path[FSP_PATH_MAX] = {0};
    const char *path_err = NULL;
    fsp_status_t path_st = auth_extract_norm_path(req, &sess, path, &path_err);
    if (path_st != FSP_STATUS_OK) {
        return fsp_send_error(ctx->fd, req->event, (int)path_st, path_err);
    }

    fsp_path_meta_t meta;
    if (fsp_perm_get_meta(path, &meta) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_NOT_FOUND,
                              "Khong tim thay duong dan");
    }

    bool can_read = fsp_can_access(sess.user_id, path, FSP_ACCESS_READ);
    bool can_share = fsp_can_access(sess.user_id, path, FSP_ACCESS_SHARE);
    if (!can_read && !can_share) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_FORBIDDEN,
                              "Tu choi truy cap (Khong co quyen xem)");
    }

    fsp_user_t owner_u;
    const char *owner_name = "unknown";
    if (meta.owner_id == FSP_SYSTEM_OWNER_ID) {
        owner_name = "system";
    } else if (fsp_user_find_by_id(meta.owner_id, &owner_u) == 0) {
        owner_name = owner_u.username;
    }
    char perm_octal[8];
    snprintf(perm_octal, sizeof(perm_octal), "%04o", (unsigned int)meta.perm_bits);

    char fields[512];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_int(&jf, "owner_id", meta.owner_id);
    fsp_jf_str(&jf, "owner", owner_name);
    fsp_jf_int(&jf, "group_id", meta.group_id);
    fsp_jf_int(&jf, "perm_bits", meta.perm_bits);
    fsp_jf_str(&jf, "perm", perm_octal);
    fsp_jf_int(&jf, "sharing_level", meta.sharing_level);
    fsp_jf_bool(&jf, "can_share", can_share);
    if (jf.overflow) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
                              "Loi dong goi JSON phan hoi");
    }

    char lines[FSP_MAX_ACL_ENTRIES * 80];
    lines[0] = '\0';
    size_t used = 0;
    for (size_t i = 0; i < meta.acl_count; ++i) {
        fsp_user_t acl_u;
        if (fsp_user_find_by_id(meta.acl[i].user_id, &acl_u) != 0)
            continue;
        int wn = snprintf(lines + used, sizeof(lines) - used, "%s\t%u\n", acl_u.username,
                          (unsigned int)meta.acl[i].mask);
        if (wn > 0 && used + (size_t)wn < sizeof(lines)) {
            used += (size_t)wn;
        }
    }

    return fsp_send_response(ctx->fd, req->event, (int)FSP_STATUS_OK, fields,
                             used > 0 ? lines : NULL);
}

static int handle_perm_set(client_ctx_t *ctx, const fsp_frame_t *req) {
    fsp_session_t sess;
    fsp_status_t auth_st = auth_validate_session(ctx, req, true, true, &sess, NULL);
    if (auth_st != FSP_STATUS_OK) {
        const char *msg = (auth_st == FSP_STATUS_BAD_REQUEST) ? "Payload JSON khong hop le"
                                                              : "Token khong hop le";
        return fsp_send_error(ctx->fd, req->event, (int)auth_st, msg);
    }

    char path[FSP_PATH_MAX] = {0};
    char level_str[32] = {0}, perm_str[16] = {0};
    char grant_user[64] = {0}, revoke_user[64] = {0};
    long long perm_bits = -1;
    long long grant_mask = 0;
    bool recursive = false;

    const char *path_err = NULL;
    fsp_status_t path_st = auth_extract_norm_path(req, &sess, path, &path_err);
    if (path_st != FSP_STATUS_OK) {
        return fsp_send_error(ctx->fd, req->event, (int)path_st, path_err);
    }

    fsp_path_meta_t cur_meta;
    if (fsp_perm_get_meta(path, &cur_meta) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_NOT_FOUND,
                              "Khong tim thay duong dan");
    }

    if (!fsp_can_access(sess.user_id, path, FSP_ACCESS_SHARE)) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_FORBIDDEN,
                              "Tu choi truy cap (Khong co quyen SHARE)");
    }

    bool has_bits = (fsp_json_get_int((const char *)req->payload, "perm_bits", &perm_bits) == 0);
    bool has_perm_str =
        (fsp_json_get_str((const char *)req->payload, "perm", perm_str, sizeof(perm_str)) == 0);
    bool has_level =
        (fsp_json_get_str((const char *)req->payload, "level", level_str, sizeof(level_str)) == 0);
    fsp_json_get_bool((const char *)req->payload, "recursive", &recursive);

    bool has_grant = (fsp_json_get_str((const char *)req->payload, "grant_user", grant_user,
                                       sizeof(grant_user)) == 0 &&
                      grant_user[0] != '\0');
    bool has_revoke = (fsp_json_get_str((const char *)req->payload, "revoke_user", revoke_user,
                                        sizeof(revoke_user)) == 0 &&
                       revoke_user[0] != '\0');

    fsp_perm_update_req_t upd;
    memset(&upd, 0, sizeof(upd));
    upd.recursive = recursive;

    if (has_bits) {
        if (perm_bits < 0 || perm_bits > 0777) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                                  "perm_bits khong hop le");
        }
        upd.set_perm_bits = true;
        upd.perm_bits = (uint16_t)perm_bits;
    } else if (has_perm_str && perm_str[0] != '\0') {
        char *end = NULL;
        unsigned long parsed = strtoul(perm_str, &end, 8);
        if (perm_str[0] < '0' || perm_str[0] > '7' || end == perm_str || *end != '\0' ||
            parsed > 0777u) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                                  "perm khong hop le");
        }
        upd.set_perm_bits = true;
        upd.perm_bits = (uint16_t)parsed;
    }

    if (has_level) {
        upd.set_level = true;
        if (strcmp(level_str, "PRIVATE") == 0) {
            upd.level = FSP_LEVEL_PRIVATE;
        } else if (strcmp(level_str, "SHARED") == 0) {
            upd.level = FSP_LEVEL_SHARED;
        } else if (strcmp(level_str, "PUBLIC") == 0) {
            upd.level = FSP_LEVEL_PUBLIC;
        } else {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                                  "level khong hop le");
        }
    }

    if (has_grant) {
        fsp_user_t grant_u;
        if (fsp_json_get_int((const char *)req->payload, "grant_mask", &grant_mask) != 0 ||
            grant_mask < 1 || grant_mask > 7) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                                  "grant_mask khong hop le (1..7)");
        }
        if (fsp_user_find_by_name(grant_user, &grant_u) != 0) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_NOT_FOUND,
                                  "Khong tim thay nguoi dung duoc chia se");
        }
        upd.has_grant = true;
        upd.grant_user_id = grant_u.id;
        upd.grant_mask = (uint8_t)grant_mask;
    }

    if (has_revoke) {
        fsp_user_t revoke_u;
        if (fsp_user_find_by_name(revoke_user, &revoke_u) != 0) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_NOT_FOUND,
                                  "Khong tim thay nguoi dung bi thu hoi");
        }
        upd.has_revoke = true;
        upd.revoke_user_id = revoke_u.id;
    }

    int rc = fsp_perm_update(sess.user_id, path, &upd);
    if (rc != (int)FSP_STATUS_OK) {
        const char *msg = "Loi luu thong tin phan quyen";
        if (rc == (int)FSP_STATUS_FORBIDDEN) {
            msg = (upd.set_perm_bits || upd.set_level)
                      ? "Chi chu so huu moi duoc doi quyen r/w/s va muc chia se"
                      : "Tu choi truy cap (Khong co quyen SHARE)";
        } else if (rc == (int)FSP_STATUS_BAD_REQUEST) {
            msg = (upd.has_grant && upd.grant_user_id == cur_meta.owner_id)
                      ? "Khong the tu chia se cho chinh chu so huu"
                      : "Yeu cau phan quyen khong hop le";
        } else if (rc == (int)FSP_STATUS_NOT_FOUND)
            msg = "Khong tim thay duong dan";
        else if (rc == (int)FSP_STATUS_PAYLOAD_TOO_LARGE)
            msg = "Danh sach chia se da dat gioi han toi da (32 nguoi dung)";
        return fsp_send_error(ctx->fd, req->event, rc, msg);
    }

    return fsp_send_response(ctx->fd, req->event, (int)FSP_STATUS_OK, NULL, NULL);
}

void fsp_auth_register_handlers(void) {
    dispatcher_register(FSP_EV_AUTH_REGISTER, handle_auth_register);
    dispatcher_register(FSP_EV_AUTH_LOGIN, handle_auth_login);
    dispatcher_register(FSP_EV_AUTH_LOGOUT, handle_auth_logout);
    dispatcher_register(FSP_EV_PERM_GET, handle_perm_get);
    dispatcher_register(FSP_EV_PERM_SET, handle_perm_set);
}
