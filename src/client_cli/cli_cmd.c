#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "client/fsp_cli.h"

static fsp_lang_t g_cli_lang = FSP_LANG_EN;

void fsp_cli_set_lang(fsp_lang_t lang) {
    g_cli_lang = (lang == FSP_LANG_VI) ? FSP_LANG_VI : FSP_LANG_EN;
}

fsp_lang_t fsp_cli_get_lang(void) {
    return g_cli_lang;
}

typedef struct {
    FILE *out;
    int last_pct;
} cli_progress_ctx_t;

static void cli_progress_cb(size_t done, size_t total, void *userdata) {
    cli_progress_ctx_t *ctx = (cli_progress_ctx_t *)userdata;
    if (!ctx || !ctx->out)
        return;

    int pct = (total == 0) ? 100 : (int)((done * 100u) / total);
    if (pct > 100)
        pct = 100;
    if (pct != ctx->last_pct || done == total) {
        ctx->last_pct = pct;
        fprintf(ctx->out, "[%3d%%] %zu / %zu bytes\n", pct, done, total);
        fflush(ctx->out);
    }
}

static const char *level_to_str(fsp_sharing_level_t lvl) {
    switch (lvl) {
        case FSP_LEVEL_PRIVATE:
            return "PRIVATE";
        case FSP_LEVEL_SHARED:
            return "SHARED";
        case FSP_LEVEL_PUBLIC:
            return "PUBLIC";
        default:
            return "UNKNOWN";
    }
}

static void print_api_error_ctx(const fsp_client_t *cli, fsp_err_ctx_t ctx, int status, FILE *err) {
    const char *raw = (cli && cli->last_error[0] != '\0') ? cli->last_error : NULL;
    if (status < 0 && !raw) {
        fprintf(err, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_NET_ERR_FMT), status);
        return;
    }
    char msg[256];
    fsp_i18n_format_error(g_cli_lang, ctx, status, raw, msg, sizeof(msg));
    fprintf(err, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_ERR_PREFIX_FMT), status, msg);
}

static void print_api_error(const fsp_client_t *cli, int status, FILE *err) {
    print_api_error_ctx(cli, FSP_ERR_CTX_GENERAL, status, err);
}

static void print_help(FILE *out) {
    fprintf(out, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_HELP));
}

static uint8_t parse_share_mask(const char *s) {
    if (!s || s[0] == '\0')
        return 0;
    if (s[0] >= '1' && s[0] <= '7' && s[1] == '\0')
        return (uint8_t)(s[0] - '0');
    uint8_t mask = 0;
    for (size_t i = 0; s[i] != '\0'; ++i) {
        if (s[i] == 'r' || s[i] == 'R')
            mask |= FSP_ACCESS_READ;
        else if (s[i] == 'w' || s[i] == 'W')
            mask |= FSP_ACCESS_WRITE;
        else if (s[i] == 's' || s[i] == 'S')
            mask |= FSP_ACCESS_SHARE;
        else
            return 0;
    }
    return mask;
}

int fsp_cli_tokenize(const char *line, char argv[][FSP_CLI_MAX_ARG_LEN], int max_args) {
    if (!line || !argv || max_args <= 0)
        return -1;

    const char *p = line;
    while (*p && isspace((unsigned char)*p))
        ++p;
    if (*p == '\0' || *p == '#')
        return 0;

    int argc = 0;
    while (*p != '\0') {
        while (*p && isspace((unsigned char)*p))
            ++p;
        if (*p == '\0')
            break;
        if (argc >= max_args)
            return -1;

        size_t len = 0;
        bool in_quote = false;
        while (*p != '\0') {
            if (in_quote) {
                if (*p == '"') {
                    in_quote = false;
                    ++p;
                    continue;
                }
                if (*p == '\\' && (p[1] == '"' || p[1] == '\\')) {
                    ++p;
                }
            } else {
                if (isspace((unsigned char)*p))
                    break;
                if (*p == '"') {
                    in_quote = true;
                    ++p;
                    continue;
                }
            }

            if (len + 1u >= FSP_CLI_MAX_ARG_LEN)
                return -1;
            argv[argc][len++] = *p++;
        }

        if (in_quote)
            return -1;

        argv[argc][len] = '\0';
        ++argc;
    }

    return argc;
}

static fsp_cli_status_t handle_ls(fsp_client_t *cli, int argc, char argv[][FSP_CLI_MAX_ARG_LEN],
                                  FILE *out, FILE *err) {
    const size_t max_entries = 256u;
    fsp_dir_entry_t *entries = malloc(max_entries * sizeof(*entries));
    if (!entries) {
        fprintf(err, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_OOM));
        return FSP_CLI_ERR;
    }

    fsp_cli_status_t rc = FSP_CLI_ERR;
    size_t count = 0;
    const char *path = (argc == 2) ? argv[1] : NULL;
    int st = fsp_client_list(cli, path, entries, max_entries, &count);
    if (st != (int)FSP_STATUS_OK) {
        print_api_error(cli, st, err);
        goto cleanup;
    }

    for (size_t i = 0; i < count; ++i) {
        fprintf(out, "%c %04o %-7s %10llu %-12s %s\n", entries[i].is_dir ? 'd' : 'f',
                (unsigned)entries[i].perm_bits,
                level_to_str((fsp_sharing_level_t)entries[i].sharing_level),
                (unsigned long long)entries[i].size, entries[i].owner, entries[i].name);
    }
    if (count == 0)
        fprintf(out, "%s",
                (g_cli_lang == FSP_LANG_VI) ? "(Thu muc rong)\n" : "(Empty directory)\n");
    rc = FSP_CLI_OK;

cleanup:
    free(entries);
    return rc;
}

static fsp_cli_status_t handle_find(fsp_client_t *cli, int argc, char argv[][FSP_CLI_MAX_ARG_LEN],
                                    FILE *out, FILE *err) {
    const size_t max_entries = 100u;
    fsp_search_entry_t *entries = malloc(max_entries * sizeof(*entries));
    if (!entries) {
        fprintf(err, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_OOM));
        return FSP_CLI_ERR;
    }

    fsp_cli_status_t rc = FSP_CLI_ERR;
    size_t count = 0;
    const char *ext = (argc == 3) ? argv[2] : NULL;
    int st = fsp_client_search(cli, argv[1], ext, entries, max_entries, &count);
    if (st != (int)FSP_STATUS_OK) {
        print_api_error(cli, st, err);
        goto cleanup;
    }

    for (size_t i = 0; i < count; ++i) {
        fprintf(out, "%s\t%llu\t%s\n", entries[i].path, (unsigned long long)entries[i].size,
                entries[i].owner);
    }
    if (count == 0)
        fprintf(out, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_NO_RESULTS));
    rc = FSP_CLI_OK;

cleanup:
    free(entries);
    return rc;
}

fsp_cli_status_t fsp_cli_exec_line(fsp_client_t *cli, const char *line, FILE *out, FILE *err) {
    out = out ? out : stdout;
    err = err ? err : stderr;

    char argv[FSP_CLI_MAX_ARGS][FSP_CLI_MAX_ARG_LEN];
    int argc = fsp_cli_tokenize(line, argv, FSP_CLI_MAX_ARGS);
    if (argc < 0) {
        fprintf(err, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_SYNTAX_ERR));
        return FSP_CLI_ERR;
    }
    if (argc == 0)
        return FSP_CLI_OK;

    const char *cmd = argv[0];
    if (strcmp(cmd, "help") == 0) {
        print_help(out);
        return FSP_CLI_OK;
    }
    if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0)
        return FSP_CLI_QUIT;
    if (strcmp(cmd, "lang") == 0 && (argc == 1 || argc == 2)) {
        if (argc == 1) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_LANG_CUR_FMT),
                    fsp_i18n_lang_code(g_cli_lang));
            return FSP_CLI_OK;
        }
        fsp_lang_t next_lang = g_cli_lang;
        if (fsp_i18n_parse_lang(argv[1], &next_lang) != 0) {
            fprintf(err, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_BAD_LANG_FMT), argv[1]);
            return FSP_CLI_ERR;
        }
        fsp_cli_set_lang(next_lang);
        fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_LANG_SET_FMT),
                fsp_i18n_lang_code(g_cli_lang));
        return FSP_CLI_OK;
    }

    if (!cli || !cli->is_connected) {
        fprintf(err, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_NOT_CONNECTED));
        return FSP_CLI_ERR;
    }

    if (strcmp(cmd, "ping") == 0 && argc == 1) {
        if (fsp_client_ping(cli) == 0) {
            fprintf(out, "PONG\n");
            return FSP_CLI_OK;
        }
        print_api_error(cli, -1, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "register") == 0 && argc == 3) {
        int st = fsp_client_register(cli, argv[1], argv[2]);
        if (st == (int)FSP_STATUS_OK || st == (int)FSP_STATUS_CREATED) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_REG_OK_FMT), argv[1]);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_REGISTER, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "login") == 0 && argc == 3) {
        int st = fsp_client_login(cli, argv[1], argv[2]);
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_LOGIN_OK_FMT), argv[1]);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_LOGIN, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "logout") == 0 && argc == 1) {
        if (fsp_client_logout(cli) == 0) {
            fprintf(out, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_LOGOUT_OK));
            return FSP_CLI_OK;
        }
        print_api_error(cli, -1, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "pwd") == 0 && argc == 1) {
        char path[512] = {0};
        int st = fsp_client_pwd(cli, path, sizeof(path));
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, "%s\n", path);
            return FSP_CLI_OK;
        }
        print_api_error(cli, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "cd") == 0 && argc == 2) {
        int st = fsp_client_cd(cli, argv[1]);
        if (st == (int)FSP_STATUS_OK) {
            const char *shown = (cli->current_dir[0] != '\0') ? cli->current_dir : argv[1];
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_CD_OK_FMT), shown);
            return FSP_CLI_OK;
        }
        print_api_error(cli, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "mkdir") == 0 && argc == 2) {
        int st = fsp_client_mkdir(cli, argv[1]);
        if (st == (int)FSP_STATUS_OK || st == (int)FSP_STATUS_CREATED) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_MKDIR_OK_FMT), argv[1]);
            return FSP_CLI_OK;
        }
        print_api_error(cli, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "rm") == 0 && argc == 2) {
        int st = fsp_client_delete(cli, argv[1]);
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_RM_OK_FMT), argv[1]);
            return FSP_CLI_OK;
        }
        print_api_error(cli, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "mv") == 0 && (argc == 3 || argc == 4)) {
        fsp_conflict_mode_t cf = FSP_CONFLICT_FAIL;
        int idx = 1;
        if (argc == 4) {
            if (strcmp(argv[1], "-f") == 0 || strcmp(argv[1], "--overwrite") == 0) {
                cf = FSP_CONFLICT_OVERWRITE;
                idx = 2;
            } else if (strcmp(argv[1], "-r") == 0 || strcmp(argv[1], "--rename") == 0) {
                cf = FSP_CONFLICT_RENAME;
                idx = 2;
            } else {
                fprintf(err, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_BAD_CMD_FMT), cmd);
                return FSP_CLI_ERR;
            }
        }
        const char *src = argv[idx];
        const char *dst = argv[idx + 1];
        if (cf != FSP_CONFLICT_FAIL || strchr(dst, '/') != NULL) {
            char resolved[512] = {0};
            int st = fsp_client_move_ex(cli, src, dst, cf, resolved, sizeof(resolved));
            if (st == (int)FSP_STATUS_OK) {
                fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_MOVE_OK_FMT), src,
                        resolved[0] ? resolved : dst);
                return FSP_CLI_OK;
            }
            print_api_error(cli, st, err);
            return FSP_CLI_ERR;
        }
        int st = fsp_client_rename(cli, src, dst);
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_MV_OK_FMT), src, dst);
            return FSP_CLI_OK;
        }
        print_api_error(cli, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "cp") == 0 && (argc == 3 || argc == 4)) {
        fsp_conflict_mode_t cf = FSP_CONFLICT_FAIL;
        int idx = 1;
        if (argc == 4) {
            if (strcmp(argv[1], "-f") == 0 || strcmp(argv[1], "--overwrite") == 0) {
                cf = FSP_CONFLICT_OVERWRITE;
                idx = 2;
            } else if (strcmp(argv[1], "-r") == 0 || strcmp(argv[1], "--rename") == 0) {
                cf = FSP_CONFLICT_RENAME;
                idx = 2;
            } else {
                fprintf(err, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_BAD_CMD_FMT), cmd);
                return FSP_CLI_ERR;
            }
        }
        size_t copied = 0, skipped = 0;
        char resolved[512] = {0};
        int st = fsp_client_copy_ex(cli, argv[idx], argv[idx + 1], cf, &copied, &skipped, resolved,
                                    sizeof(resolved));
        if (st == (int)FSP_STATUS_CREATED || st == (int)FSP_STATUS_OK) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_CP_OK_FMT), argv[idx],
                    resolved[0] ? resolved : argv[idx + 1], copied, skipped);
            return FSP_CLI_OK;
        }
        print_api_error(cli, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "ls") == 0 && (argc == 1 || argc == 2))
        return handle_ls(cli, argc, argv, out, err);
    if (strcmp(cmd, "find") == 0 && (argc == 2 || argc == 3))
        return handle_find(cli, argc, argv, out, err);

    if (strcmp(cmd, "put") == 0 && argc == 3) {
        cli_progress_ctx_t pctx = {out, -1};
        int st = fsp_client_upload_file(cli, argv[1], argv[2], cli_progress_cb, &pctx);
        if (st == (int)FSP_STATUS_OK || st == (int)FSP_STATUS_CREATED) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_PUT_OK_FMT), argv[2]);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_TRANSFER, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "get") == 0 && argc == 3) {
        cli_progress_ctx_t pctx = {out, -1};
        int st = fsp_client_download_file(cli, argv[1], argv[2], cli_progress_cb, &pctx);
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_GET_OK_FMT), argv[2]);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_TRANSFER, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "putdir") == 0 && argc == 3) {
        cli_progress_ctx_t pctx = {out, -1};
        int st = fsp_client_upload_folder(cli, argv[1], argv[2], cli_progress_cb, &pctx);
        if (st == (int)FSP_STATUS_OK || st == (int)FSP_STATUS_CREATED) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_PUTDIR_OK_FMT), argv[2]);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_TRANSFER, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "getdir") == 0 && argc == 3) {
        cli_progress_ctx_t pctx = {out, -1};
        size_t skipped = 0;
        int st =
            fsp_client_download_folder(cli, argv[1], argv[2], cli_progress_cb, &pctx, &skipped);
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_GETDIR_OK_FMT), argv[2], skipped);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_TRANSFER, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "chmod") == 0 && argc >= 3 && argc <= 5) {
        const char *level = NULL;
        bool recursive = false;
        for (int i = 3; i < argc; ++i) {
            if (strcmp(argv[i], "-R") == 0 || strcmp(argv[i], "recursive") == 0) {
                recursive = true;
            } else {
                level = argv[i];
            }
        }
        int st = fsp_client_set_perm(cli, argv[1], argv[2], level, recursive);
        if (st == (int)FSP_STATUS_OK) {
            const char *lvl_disp =
                level ? level
                      : ((g_cli_lang == FSP_LANG_VI) ? "giữ nguyên mức" : "level unchanged");
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_CHMOD_OK_FMT), argv[1], argv[2],
                    lvl_disp);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_PERM, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "share") == 0 && (argc == 4 || argc == 5)) {
        uint8_t mask = parse_share_mask(argv[3]);
        bool recursive =
            (argc == 5 && (strcmp(argv[4], "-R") == 0 || strcmp(argv[4], "recursive") == 0));
        if (mask == 0 || (argc == 5 && !recursive)) {
            fprintf(err, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_SHARE_USAGE));
            return FSP_CLI_ERR;
        }
        int st = fsp_client_grant_perm(cli, argv[1], argv[2], mask, recursive);
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_SHARE_OK_FMT), argv[1], argv[2],
                    (unsigned)mask);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_PERM, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "unshare") == 0 && (argc == 3 || argc == 4)) {
        bool recursive =
            (argc == 4 && (strcmp(argv[3], "-R") == 0 || strcmp(argv[3], "recursive") == 0));
        if (argc == 4 && !recursive) {
            fprintf(err, "%s", fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_UNSHARE_USAGE));
            return FSP_CLI_ERR;
        }
        int st = fsp_client_revoke_perm(cli, argv[1], argv[2], recursive);
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_UNSHARE_OK_FMT), argv[1], argv[2]);
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_PERM, st, err);
        return FSP_CLI_ERR;
    }
    if (strcmp(cmd, "getperm") == 0 && argc == 2) {
        fsp_perm_info_t info;
        int st = fsp_client_get_perm(cli, argv[1], &info);
        if (st == (int)FSP_STATUS_OK) {
            fprintf(out, "owner=%s(%u) group=%u mode=%04o level=%s\n",
                    info.owner[0] ? info.owner : "unknown", (unsigned)info.owner_id,
                    (unsigned)info.group_id, (unsigned)info.perm_bits,
                    level_to_str(info.sharing_level));
            for (size_t i = 0; i < info.share_count; ++i) {
                fprintf(out, "  share: %s\t%c%c%c (%u)\n", info.share_list[i].username,
                        (info.share_list[i].mask & FSP_ACCESS_READ) ? 'r' : '-',
                        (info.share_list[i].mask & FSP_ACCESS_WRITE) ? 'w' : '-',
                        (info.share_list[i].mask & FSP_ACCESS_SHARE) ? 's' : '-',
                        (unsigned)info.share_list[i].mask);
            }
            return FSP_CLI_OK;
        }
        print_api_error_ctx(cli, FSP_ERR_CTX_PERM, st, err);
        return FSP_CLI_ERR;
    }

    fprintf(err, fsp_i18n_tr(g_cli_lang, FSP_MSG_CLI_BAD_CMD_FMT), cmd);
    return FSP_CLI_ERR;
}
