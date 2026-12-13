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

static int handle_auth_register(client_ctx_t *ctx, const fsp_frame_t *req) {
    if (!req->payload) {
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
    if (!req->payload) {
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

    char token[65];
    if (fsp_session_create(user.id, user.username, token, sizeof(token)) != 0) {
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
    fsp_jf_str(&jf, "token", token);
    fsp_jf_str(&jf, "home", home_path);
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
    if (req->payload) {
        fsp_json_get_str((const char *)req->payload, "token", token, sizeof(token));
    }
    if (token[0] == '\0' && ctx->token[0] != '\0') {
        snprintf(token, sizeof(token), "%s", ctx->token);
    }

    if (token[0] == '\0') {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                              "Thieu session token");
    }

    fsp_session_t sess;
    if (fsp_session_validate(token, &sess) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_UNAUTHORIZED,
                              "Phien khong ton tai hoac da het han");
    }

    if (fsp_transfer_abort(ctx) != 0)
        return fsp_send_error(ctx->fd, req->event, FSP_STATUS_INTERNAL_SERVER_ERROR,
                              "Khong the don dep upload");
    fsp_session_destroy(token);
    ctx->token[0] = '\0';
    ctx->user_id = 0;

    return fsp_send_response(ctx->fd, req->event, (int)FSP_STATUS_OK, NULL, NULL);
}

static int handle_perm_get(client_ctx_t *ctx, const fsp_frame_t *req) {
    if (!req->payload) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                              "Payload JSON khong hop le");
    }

    char token[65] = {0};
    fsp_json_get_str((const char *)req->payload, "token", token, sizeof(token));
    if (token[0] == '\0' && ctx->token[0] != '\0') {
        snprintf(token, sizeof(token), "%s", ctx->token);
    }

    fsp_session_t sess;
    if (token[0] == '\0' || fsp_session_validate(token, &sess) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_UNAUTHORIZED,
                              "Token khong hop le");
    }

    char path[512] = {0};
    if (fsp_json_get_str((const char *)req->payload, "path", path, sizeof(path)) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST, "Thieu path");
    }

    fsp_path_meta_t meta;
    if (fsp_perm_get_meta(path, &meta) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_NOT_FOUND,
                              "Khong tim thay duong dan");
    }

    if (!fsp_can_access(sess.user_id, path, FSP_ACCESS_READ) &&
        !fsp_can_access(sess.user_id, path, FSP_ACCESS_SHARE)) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_FORBIDDEN,
                              "Tu choi truy cap (Khong co quyen xem)");
    }

    fsp_user_t owner_u;
    const char *owner_name =
        (fsp_user_find_by_id(meta.owner_id, &owner_u) == 0) ? owner_u.username : "unknown";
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
    if (!req->payload) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                              "Payload JSON khong hop le");
    }

    char token[65] = {0}, path[512] = {0}, level_str[32] = {0}, perm_str[16] = {0};
    char grant_user[64] = {0}, revoke_user[64] = {0};
    long long perm_bits = -1;
    long long grant_mask = 0;
    bool recursive = false;

    fsp_json_get_str((const char *)req->payload, "token", token, sizeof(token));
    if (token[0] == '\0' && ctx->token[0] != '\0') {
        snprintf(token, sizeof(token), "%s", ctx->token);
    }

    fsp_session_t sess;
    if (token[0] == '\0' || fsp_session_validate(token, &sess) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_UNAUTHORIZED,
                              "Token khong hop le");
    }

    if (fsp_json_get_str((const char *)req->payload, "path", path, sizeof(path)) != 0) {
        return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST, "Thieu path");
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

    uint16_t bits = cur_meta.perm_bits;
    if (has_bits) {
        if (perm_bits < 0 || perm_bits > 0777) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                                  "perm_bits khong hop le");
        }
        bits = (uint16_t)perm_bits;
    } else if (has_perm_str && perm_str[0] != '\0') {
        char *end = NULL;
        unsigned long parsed = strtoul(perm_str, &end, 8);
        if (end == perm_str || *end != '\0' || parsed > 0777u) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                                  "perm khong hop le");
        }
        bits = (uint16_t)parsed;
    }

    fsp_sharing_level_t level = cur_meta.sharing_level;
    if (has_level) {
        if (strcmp(level_str, "PRIVATE") == 0) {
            level = FSP_LEVEL_PRIVATE;
        } else if (strcmp(level_str, "SHARED") == 0) {
            level = FSP_LEVEL_SHARED;
        } else if (strcmp(level_str, "PUBLIC") == 0) {
            level = FSP_LEVEL_PUBLIC;
        } else {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                                  "level khong hop le");
        }
    }

    fsp_user_t grant_u;
    if (has_grant) {
        if (fsp_json_get_int((const char *)req->payload, "grant_mask", &grant_mask) != 0 ||
            grant_mask < 1 || grant_mask > 7) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_BAD_REQUEST,
                                  "grant_mask khong hop le (1..7)");
        }
        if (fsp_user_find_by_name(grant_user, &grant_u) != 0) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_NOT_FOUND,
                                  "Khong tim thay nguoi dung duoc chia se");
        }
    }

    fsp_user_t revoke_u;
    if (has_revoke) {
        if (fsp_user_find_by_name(revoke_user, &revoke_u) != 0) {
            return fsp_send_error(ctx->fd, req->event, (int)FSP_STATUS_NOT_FOUND,
                                  "Khong tim thay nguoi dung bi thu hoi");
        }
    }

    if (has_grant) {
        int grc = fsp_perm_grant(sess.user_id, path, grant_u.id, (uint8_t)grant_mask);
        if (grc != (int)FSP_STATUS_OK) {
            return fsp_send_error(ctx->fd, req->event, grc, "Khong the cap quyen chia se");
        }
    }

    if (has_revoke) {
        int rrc = fsp_perm_revoke(sess.user_id, path, revoke_u.id);
        if (rrc != (int)FSP_STATUS_OK) {
            return fsp_send_error(ctx->fd, req->event, rrc, "Khong the thu hoi quyen chia se");
        }
    }

    int rc = fsp_perm_set_recursive(sess.user_id, path, bits, level, recursive);
    if (rc != (int)FSP_STATUS_OK) {
        const char *msg = "Loi luu thong tin phan quyen";
        if (rc == (int)FSP_STATUS_FORBIDDEN)
            msg = "Tu choi truy cap (Khong co quyen SHARE)";
        else if (rc == (int)FSP_STATUS_NOT_FOUND)
            msg = "Khong tim thay duong dan";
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
