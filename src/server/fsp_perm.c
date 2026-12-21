#include "server/fsp_perm.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/fsp_json.h"
#include "server/fsp_user.h"

static pthread_mutex_t g_perm_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_perm_db_path[512] = {0};
static fsp_path_meta_t *g_metas = NULL;
static size_t g_meta_count = 0;
static size_t g_meta_cap = 0;

#define FSP_PERM_PATH_ESC_MAX 3072u
#define FSP_PERM_ACL_STR_MAX 512u

static int encode_acl(const fsp_acl_entry_t *acl, size_t count, char *out, size_t out_size) {
    if (!out || out_size == 0)
        return -1;
    out[0] = '\0';
    size_t written = 0;

    for (size_t i = 0; i < count; ++i) {
        int n = snprintf(out + written, out_size - written, "%s%u:%u", (i == 0 ? "" : ","),
                         acl[i].user_id, (unsigned int)acl[i].mask);
        if (n < 0 || (size_t)n >= out_size - written)
            return -1;
        written += (size_t)n;
    }
    return 0;
}

static size_t decode_acl(const char *str, fsp_acl_entry_t *acl, size_t max_acl) {
    if (!str || str[0] == '\0')
        return 0;

    size_t count = 0;
    char buf[FSP_PERM_ACL_STR_MAX];
    snprintf(buf, sizeof(buf), "%s", str);

    char *saveptr = NULL;
    char *token = strtok_r(buf, ",", &saveptr);
    while (token && count < max_acl) {
        char *colon = strchr(token, ':');
        if (colon) {
            *colon = '\0';
            uint32_t uid = (uint32_t)strtoul(token, NULL, 10);
            uint8_t mask = (uint8_t)strtoul(colon + 1, NULL, 10);
            if (mask > 0 && mask <= 7) {
                acl[count].user_id = uid;
                acl[count].mask = mask;
                count++;
            }
        }
        token = strtok_r(NULL, ",", &saveptr);
    }
    return count;
}

static int append_meta_memory(const fsp_path_meta_t *m) {
    if (g_meta_count >= g_meta_cap) {
        size_t new_cap = g_meta_cap == 0 ? 32 : g_meta_cap * 2;
        fsp_path_meta_t *new_arr =
            (fsp_path_meta_t *)realloc(g_metas, new_cap * sizeof(fsp_path_meta_t));
        if (!new_arr)
            return -1;
        g_metas = new_arr;
        g_meta_cap = new_cap;
    }
    g_metas[g_meta_count++] = *m;
    return 0;
}

static int fsync_file(FILE *f) {
    int fd = fileno(f);
    if (fd < 0)
        return -1;
    while (fsync(fd) != 0) {
        if (errno != EINTR)
            return -1;
    }
    return 0;
}

static int save_db_locked(void) {
    if (g_perm_db_path[0] == '\0')
        return -1;

    char tmp_path[550];
    int pn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", g_perm_db_path);
    if (pn < 0 || (size_t)pn >= sizeof(tmp_path))
        return -1;

    FILE *f = fopen(tmp_path, "w");
    if (!f)
        return -1;

    for (size_t i = 0; i < g_meta_count; ++i) {
        const fsp_path_meta_t *m = &g_metas[i];
        char p_esc[FSP_PERM_PATH_ESC_MAX];
        if (fsp_json_escape(m->path, p_esc, sizeof(p_esc)) >= sizeof(p_esc))
            goto fail;

        char acl_str[FSP_PERM_ACL_STR_MAX];
        if (encode_acl(m->acl, m->acl_count, acl_str, sizeof(acl_str)) != 0)
            goto fail;

        if (fprintf(f,
                    "{\"path\":\"%s\",\"owner_id\":%u,\"group_id\":%u,\"perm_bits\":%u,\"sharing_"
                    "level\":%d,\"acl\":\"%s\"}\n",
                    p_esc, m->owner_id, m->group_id, (unsigned int)m->perm_bits,
                    (int)m->sharing_level, acl_str) < 0) {
            goto fail;
        }
    }

    if (ferror(f) || fflush(f) != 0 || fsync_file(f) != 0)
        goto fail;

    if (fclose(f) != 0) {
        f = NULL;
        unlink(tmp_path);
        return -1;
    }
    f = NULL;

    if (rename(tmp_path, g_perm_db_path) != 0) {
        unlink(tmp_path);
        return -1;
    }
    return 0;

fail:
    if (f)
        fclose(f);
    unlink(tmp_path);
    return -1;
}

static int load_db_locked(void) {
    FILE *f = fopen(g_perm_db_path, "r");
    if (!f)
        return 0;

    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\r' || line[l - 1] == '\n')) {
            line[--l] = '\0';
        }
        if (l == 0)
            continue;

        fsp_path_meta_t m;
        memset(&m, 0, sizeof(m));
        long long owner_id = 0, group_id = 0, perm_bits = 0, sharing_level = 0;
        char acl_str[FSP_PERM_ACL_STR_MAX] = {0};

        if (fsp_json_get_str(line, "path", m.path, sizeof(m.path)) != 0 ||
            fsp_json_get_int(line, "owner_id", &owner_id) != 0 ||
            fsp_json_get_int(line, "group_id", &group_id) != 0 ||
            fsp_json_get_int(line, "perm_bits", &perm_bits) != 0 ||
            fsp_json_get_int(line, "sharing_level", &sharing_level) != 0) {
            fclose(f);
            return -1;
        }

        int acl_rc = fsp_json_get_str(line, "acl", acl_str, sizeof(acl_str));
        if (acl_rc == -2) {
            fclose(f);
            return -1;
        }

        m.owner_id = (uint32_t)owner_id;
        m.group_id = (uint32_t)group_id;
        m.perm_bits = (uint16_t)perm_bits;
        m.sharing_level = (fsp_sharing_level_t)sharing_level;
        m.acl_count = decode_acl(acl_str, m.acl, FSP_MAX_ACL_ENTRIES);

        if (append_meta_memory(&m) != 0) {
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    return 0;
}

static void perm_db_destroy_locked(void) {
    if (g_metas) {
        free(g_metas);
        g_metas = NULL;
    }
    g_meta_count = 0;
    g_meta_cap = 0;
    g_perm_db_path[0] = '\0';
}

int fsp_perm_db_init(const char *db_path) {
    if (!db_path || db_path[0] == '\0')
        return -1;

    pthread_mutex_lock(&g_perm_lock);
    perm_db_destroy_locked();
    int pn = snprintf(g_perm_db_path, sizeof(g_perm_db_path), "%s", db_path);
    if (pn < 0 || (size_t)pn >= sizeof(g_perm_db_path)) {
        g_perm_db_path[0] = '\0';
        pthread_mutex_unlock(&g_perm_lock);
        return -1;
    }
    int rc = load_db_locked();
    if (rc != 0)
        perm_db_destroy_locked();
    pthread_mutex_unlock(&g_perm_lock);
    return rc;
}

void fsp_perm_db_destroy(void) {
    pthread_mutex_lock(&g_perm_lock);
    perm_db_destroy_locked();
    pthread_mutex_unlock(&g_perm_lock);
}

static fsp_path_meta_t *find_meta_locked(const char *path) {
    for (size_t i = 0; i < g_meta_count; ++i) {
        if (strcmp(g_metas[i].path, path) == 0) {
            return &g_metas[i];
        }
    }
    return NULL;
}

static bool allowed_locked(uint32_t user_id, const fsp_path_meta_t *m, fsp_access_t access) {
    /* Bước 0: user_id == 0 (system) không thể đăng nhập hay truy cập */
    if (user_id == FSP_SYSTEM_OWNER_ID)
        return false;

    /* Bước 1: Chủ sở hữu (Owner) */
    if (user_id == m->owner_id) {
        /* Đọc (READ) và Đổi quyền (SHARE) luôn được phép đối với chủ sở hữu */
        if (access != FSP_ACCESS_WRITE)
            return true;
        /* Ghi (WRITE) tuân theo bit 0200 (OWNER_WRITE) */
        return (m->perm_bits & FSP_PERM_OWNER_WRITE) != 0;
    }

    /* Bước 2: Mức PRIVATE từ chối người ngoài, bất kể bit nhóm hay others */
    if (m->sharing_level == FSP_LEVEL_PRIVATE)
        return false;

    /* Bước 0b: Kiểm tra sự tồn tại của người dùng */
    fsp_user_t u;
    if (fsp_user_find_by_id(user_id, &u) != 0)
        return false;

    /* Bước 3: Cùng nhóm */
    if (m->group_id != 0 && u.group_id == m->group_id) {
        if (access == FSP_ACCESS_READ && (m->perm_bits & FSP_PERM_GROUP_READ))
            return true;
        if (access == FSP_ACCESS_WRITE && (m->perm_bits & FSP_PERM_GROUP_WRITE))
            return true;
        if (access == FSP_ACCESS_SHARE && (m->perm_bits & FSP_PERM_GROUP_SHARE))
            return true;
    }

    /* Bước 4: Mức PUBLIC cho phép quyền ĐỌC (READ) */
    if (access == FSP_ACCESS_READ && m->sharing_level == FSP_LEVEL_PUBLIC)
        return true;

    /* Bước 5: Mức SHARED kiểm tra danh sách ACL */
    if (m->sharing_level == FSP_LEVEL_SHARED) {
        for (size_t i = 0; i < m->acl_count; ++i) {
            if (m->acl[i].user_id == user_id && (m->acl[i].mask & (uint8_t)access)) {
                return true;
            }
        }
    }

    /* Bước 6: Mặc định từ chối */
    return false;
}

bool fsp_can_access(uint32_t user_id, const char *path, fsp_access_t access) {
    if (!path)
        return false;

    pthread_mutex_lock(&g_perm_lock);
    const fsp_path_meta_t *m = find_meta_locked(path);
    if (!m) {
        pthread_mutex_unlock(&g_perm_lock);
        return false; /* Bước 0: Không tồn tại đường dẫn -> từ chối (fail-closed) */
    }

    bool res = allowed_locked(user_id, m, access);
    pthread_mutex_unlock(&g_perm_lock);
    return res;
}

int fsp_perm_register(const char *path, uint32_t owner_id, uint16_t perm_bits,
                      fsp_sharing_level_t level) {
    fsp_path_meta_t m;
    if (!path || path[0] == '\0' || strlen(path) >= sizeof(m.path) || perm_bits > 0777 ||
        (unsigned)level > 2u)
        return (int)FSP_STATUS_BAD_REQUEST;

    uint32_t group_id = 0;
    if (owner_id != FSP_SYSTEM_OWNER_ID) {
        fsp_user_t owner;
        if (fsp_user_find_by_id(owner_id, &owner) != 0)
            return (int)FSP_STATUS_BAD_REQUEST;
        group_id = owner.group_id;
    }

    pthread_mutex_lock(&g_perm_lock);
    if (find_meta_locked(path) != NULL) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_CONFLICT;
    }

    memset(&m, 0, sizeof(m));
    snprintf(m.path, sizeof(m.path), "%s", path);
    m.owner_id = owner_id;
    m.group_id = group_id;
    m.perm_bits = perm_bits;
    m.sharing_level = level;
    m.acl_count = 0;

    if (append_meta_memory(&m) != 0) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }

    if (save_db_locked() != 0) {
        --g_meta_count;
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }

    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_CREATED;
}

static bool is_system_container_path(const char *p) {
    return p != NULL &&
           (strcmp(p, "/") == 0 || strcmp(p, "/home") == 0 || strcmp(p, "/groups") == 0);
}

int fsp_perm_register_inherit(const char *path, uint32_t owner_id, uint16_t default_perm_bits) {
    fsp_path_meta_t m;
    if (!path || path[0] != '/' || strlen(path) >= sizeof(m.path) || default_perm_bits > 0777)
        return (int)FSP_STATUS_BAD_REQUEST;

    fsp_user_t owner;
    if (fsp_user_find_by_id(owner_id, &owner) != 0)
        return (int)FSP_STATUS_BAD_REQUEST;

    char parent_path[sizeof(m.path)];
    snprintf(parent_path, sizeof(parent_path), "%s", path);
    char *slash = strrchr(parent_path, '/');
    if (slash == parent_path)
        slash[1] = '\0';
    else if (slash)
        *slash = '\0';

    pthread_mutex_lock(&g_perm_lock);
    if (find_meta_locked(path) != NULL) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_CONFLICT;
    }

    memset(&m, 0, sizeof(m));
    snprintf(m.path, sizeof(m.path), "%s", path);
    m.owner_id = owner_id;
    m.group_id = owner.group_id;
    m.perm_bits = default_perm_bits;
    m.sharing_level = FSP_LEVEL_PRIVATE;
    m.acl_count = 0;

    if (!is_system_container_path(parent_path)) {
        const fsp_path_meta_t *parent = find_meta_locked(parent_path);
        if (parent != NULL && parent->sharing_level != FSP_LEVEL_PRIVATE) {
            m.group_id = parent->group_id;
            m.sharing_level = parent->sharing_level;
            m.perm_bits =
                (uint16_t)((default_perm_bits & (uint16_t)~0070u) | (parent->perm_bits & 0070u));
            m.acl_count = parent->acl_count;
            if (m.acl_count > 0)
                memcpy(m.acl, parent->acl, m.acl_count * sizeof(m.acl[0]));
        }
    }

    if (append_meta_memory(&m) != 0) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }

    if (save_db_locked() != 0) {
        --g_meta_count;
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }

    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_CREATED;
}

int fsp_perm_remove(const char *path) {
    if (!path)
        return -1;

    pthread_mutex_lock(&g_perm_lock);
    for (size_t i = 0; i < g_meta_count; ++i) {
        if (strcmp(g_metas[i].path, path) == 0) {
            fsp_path_meta_t backup = g_metas[i];
            g_metas[i] = g_metas[--g_meta_count];
            if (save_db_locked() != 0) {
                g_metas[g_meta_count++] = backup;
                pthread_mutex_unlock(&g_perm_lock);
                return -1;
            }
            pthread_mutex_unlock(&g_perm_lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&g_perm_lock);
    return -1;
}

int fsp_perm_remove_subtree(const char *path) {
    if (!path || path[0] == '\0')
        return -1;

    char prefix[520];
    int pn = snprintf(prefix, sizeof(prefix), "%s/", path);
    if (pn < 0 || (size_t)pn >= sizeof(prefix))
        return -1;
    size_t prefix_len = (size_t)pn;

    pthread_mutex_lock(&g_perm_lock);
    if (g_meta_count == 0) {
        pthread_mutex_unlock(&g_perm_lock);
        return 0;
    }
    fsp_path_meta_t *backup = malloc(g_meta_count * sizeof(*backup));
    if (!backup) {
        pthread_mutex_unlock(&g_perm_lock);
        return -1;
    }
    size_t old_count = g_meta_count;
    memcpy(backup, g_metas, old_count * sizeof(*backup));

    size_t kept = 0;
    for (size_t i = 0; i < old_count; ++i) {
        if (strcmp(g_metas[i].path, path) == 0 ||
            strncmp(g_metas[i].path, prefix, prefix_len) == 0) {
            continue;
        }
        if (kept != i)
            g_metas[kept] = g_metas[i];
        ++kept;
    }
    g_meta_count = kept;

    if (kept != old_count && save_db_locked() != 0) {
        memcpy(g_metas, backup, old_count * sizeof(*backup));
        g_meta_count = old_count;
        free(backup);
        pthread_mutex_unlock(&g_perm_lock);
        return -1;
    }

    free(backup);
    pthread_mutex_unlock(&g_perm_lock);
    return 0;
}

int fsp_perm_rename(uint32_t actor_id, const char *old_path, const char *new_path) {
    if (!old_path || !new_path)
        return (int)FSP_STATUS_BAD_REQUEST;

    size_t old_len = strlen(old_path);
    char prefix[520];
    snprintf(prefix, sizeof(prefix), "%s/", old_path);
    size_t prefix_len = strlen(prefix);

    if (strcmp(old_path, new_path) == 0 || strncmp(new_path, prefix, prefix_len) == 0) {
        return (int)FSP_STATUS_BAD_REQUEST;
    }

    pthread_mutex_lock(&g_perm_lock);
    fsp_path_meta_t *root = find_meta_locked(old_path);
    if (!root) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_NOT_FOUND;
    }
    if (!allowed_locked(actor_id, root, FSP_ACCESS_WRITE)) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_FORBIDDEN;
    }

    /* Kiểm tra xung đột ở đích */
    if (find_meta_locked(new_path) != NULL) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_CONFLICT;
    }

    /* M3 directory rename must not truncate descendant paths or leave partially
     * renamed in-memory metadata if persistence fails. Keep an exact snapshot. */
    fsp_path_meta_t *backup = malloc(g_meta_count * sizeof(*backup));
    if (!backup) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }
    memcpy(backup, g_metas, g_meta_count * sizeof(*backup));
    size_t new_len = strlen(new_path);
    for (size_t i = 0; i < g_meta_count; ++i) {
        if (strcmp(g_metas[i].path, old_path) != 0 &&
            strncmp(g_metas[i].path, prefix, prefix_len) != 0)
            continue;
        size_t suffix_len = strlen(g_metas[i].path + old_len);
        char candidate[sizeof(g_metas[i].path)], escaped[FSP_PERM_PATH_ESC_MAX];
        if (new_len + suffix_len >= sizeof(candidate)) {
            free(backup);
            pthread_mutex_unlock(&g_perm_lock);
            return (int)FSP_STATUS_BAD_REQUEST;
        }
        memcpy(candidate, new_path, new_len);
        memcpy(candidate + new_len, g_metas[i].path + old_len, suffix_len + 1);
        if (fsp_json_escape(candidate, escaped, sizeof(escaped)) >= sizeof(escaped)) {
            free(backup);
            pthread_mutex_unlock(&g_perm_lock);
            return (int)FSP_STATUS_BAD_REQUEST;
        }
        if (find_meta_locked(candidate) != NULL) {
            free(backup);
            pthread_mutex_unlock(&g_perm_lock);
            return (int)FSP_STATUS_CONFLICT;
        }
    }

    /* Thực hiện di chuyển đường dẫn */
    for (size_t i = 0; i < g_meta_count; ++i) {
        if (strcmp(g_metas[i].path, old_path) == 0) {
            memcpy(g_metas[i].path, new_path, new_len + 1);
        } else if (strncmp(g_metas[i].path, prefix, prefix_len) == 0) {
            char target[sizeof(g_metas[i].path)];
            size_t suffix_len = strlen(g_metas[i].path + old_len);
            memcpy(target, new_path, new_len);
            memcpy(target + new_len, g_metas[i].path + old_len, suffix_len + 1);
            memcpy(g_metas[i].path, target, new_len + suffix_len + 1);
        }
    }

    if (save_db_locked() != 0) {
        memcpy(g_metas, backup, g_meta_count * sizeof(*backup));
        free(backup);
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }

    free(backup);
    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_OK;
}

static bool is_owner(uint32_t actor_id, const fsp_path_meta_t *m) {
    return actor_id != FSP_SYSTEM_OWNER_ID && actor_id == m->owner_id;
}

int fsp_perm_chmod(uint32_t actor_id, const char *path, uint16_t perm_bits) {
    if (!path || perm_bits > 0777)
        return (int)FSP_STATUS_BAD_REQUEST;

    pthread_mutex_lock(&g_perm_lock);
    fsp_path_meta_t *m = find_meta_locked(path);
    if (!m) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_NOT_FOUND;
    }
    if (!is_owner(actor_id, m)) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_FORBIDDEN;
    }

    uint16_t old = m->perm_bits;
    m->perm_bits = perm_bits;
    if (save_db_locked() != 0) {
        m->perm_bits = old;
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }

    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_OK;
}

int fsp_perm_chown(const char *path, uint32_t new_owner_id, uint32_t new_group_id) {
    if (!path || (new_owner_id != FSP_SYSTEM_OWNER_ID && new_group_id == 0))
        return (int)FSP_STATUS_BAD_REQUEST;

    if (new_owner_id != FSP_SYSTEM_OWNER_ID) {
        fsp_user_t new_owner;
        if (fsp_user_find_by_id(new_owner_id, &new_owner) != 0)
            return (int)FSP_STATUS_BAD_REQUEST;
    }

    pthread_mutex_lock(&g_perm_lock);
    fsp_path_meta_t *m = find_meta_locked(path);
    if (!m) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_NOT_FOUND;
    }

    uint32_t old_o = m->owner_id, old_g = m->group_id;
    m->owner_id = new_owner_id;
    m->group_id = new_group_id;
    if (save_db_locked() != 0) {
        m->owner_id = old_o;
        m->group_id = old_g;
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }

    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_OK;
}

int fsp_perm_set_level(uint32_t actor_id, const char *path, fsp_sharing_level_t level) {
    if (!path || (unsigned)level > 2u)
        return (int)FSP_STATUS_BAD_REQUEST;

    pthread_mutex_lock(&g_perm_lock);
    fsp_path_meta_t *m = find_meta_locked(path);
    if (!m) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_NOT_FOUND;
    }
    if (!is_owner(actor_id, m)) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_FORBIDDEN;
    }

    fsp_sharing_level_t old = m->sharing_level;
    m->sharing_level = level;
    if (save_db_locked() != 0) {
        m->sharing_level = old;
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }

    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_OK;
}

int fsp_perm_grant(uint32_t actor_id, const char *path, uint32_t target_user, uint8_t mask) {
    if (!path || mask == 0 || mask > 7)
        return (int)FSP_STATUS_BAD_REQUEST;

    fsp_user_t target;
    if (fsp_user_find_by_id(target_user, &target) != 0)
        return (int)FSP_STATUS_NOT_FOUND;

    pthread_mutex_lock(&g_perm_lock);
    fsp_path_meta_t *m = find_meta_locked(path);
    if (!m) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_NOT_FOUND;
    }
    if (!allowed_locked(actor_id, m, FSP_ACCESS_SHARE)) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_FORBIDDEN;
    }

    for (size_t i = 0; i < m->acl_count; ++i) {
        if (m->acl[i].user_id == target_user) {
            uint8_t old_mask = m->acl[i].mask;
            m->acl[i].mask = mask;
            if (save_db_locked() != 0) {
                m->acl[i].mask = old_mask;
                pthread_mutex_unlock(&g_perm_lock);
                return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
            }
            pthread_mutex_unlock(&g_perm_lock);
            return (int)FSP_STATUS_OK;
        }
    }

    if (m->acl_count < FSP_MAX_ACL_ENTRIES) {
        m->acl[m->acl_count].user_id = target_user;
        m->acl[m->acl_count].mask = mask;
        m->acl_count++;
        if (save_db_locked() != 0) {
            --m->acl_count;
            pthread_mutex_unlock(&g_perm_lock);
            return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
        }
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_OK;
    }

    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_PAYLOAD_TOO_LARGE;
}

int fsp_perm_revoke(uint32_t actor_id, const char *path, uint32_t target_user) {
    if (!path)
        return (int)FSP_STATUS_BAD_REQUEST;

    pthread_mutex_lock(&g_perm_lock);
    fsp_path_meta_t *m = find_meta_locked(path);
    if (!m) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_NOT_FOUND;
    }
    if (!allowed_locked(actor_id, m, FSP_ACCESS_SHARE)) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_FORBIDDEN;
    }

    for (size_t i = 0; i < m->acl_count; ++i) {
        if (m->acl[i].user_id == target_user) {
            fsp_acl_entry_t backup = m->acl[i];
            m->acl[i] = m->acl[--m->acl_count];
            if (save_db_locked() != 0) {
                m->acl[m->acl_count++] = m->acl[i];
                m->acl[i] = backup;
                pthread_mutex_unlock(&g_perm_lock);
                return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
            }
            pthread_mutex_unlock(&g_perm_lock);
            return (int)FSP_STATUS_OK;
        }
    }

    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_OK;
}

static bool is_descendant_path(const char *parent, const char *candidate) {
    if (strcmp(parent, "/") == 0)
        return candidate[0] == '/' && candidate[1] != '\0';
    size_t plen = strlen(parent);
    return strncmp(candidate, parent, plen) == 0 && candidate[plen] == '/';
}

static int apply_acl_grant_locked(fsp_path_meta_t *m, uint32_t target_uid, uint8_t mask) {
    for (size_t i = 0; i < m->acl_count; ++i) {
        if (m->acl[i].user_id == target_uid) {
            m->acl[i].mask = mask;
            return (int)FSP_STATUS_OK;
        }
    }
    if (m->acl_count >= FSP_MAX_ACL_ENTRIES)
        return (int)FSP_STATUS_PAYLOAD_TOO_LARGE;
    m->acl[m->acl_count].user_id = target_uid;
    m->acl[m->acl_count].mask = mask;
    m->acl_count++;
    return (int)FSP_STATUS_OK;
}

static void apply_acl_revoke_locked(fsp_path_meta_t *m, uint32_t target_uid) {
    for (size_t i = 0; i < m->acl_count; ++i) {
        if (m->acl[i].user_id == target_uid) {
            m->acl[i] = m->acl[--m->acl_count];
            return;
        }
    }
}

int fsp_perm_update(uint32_t actor_id, const char *path, const fsp_perm_update_req_t *req) {
    if (!path || !req)
        return (int)FSP_STATUS_BAD_REQUEST;
    if (req->set_perm_bits && req->perm_bits > 0777)
        return (int)FSP_STATUS_BAD_REQUEST;
    if (req->set_level && (unsigned)req->level > 2u)
        return (int)FSP_STATUS_BAD_REQUEST;
    if (req->has_grant && (req->grant_mask == 0 || req->grant_mask > 7))
        return (int)FSP_STATUS_BAD_REQUEST;

    pthread_mutex_lock(&g_perm_lock);
    fsp_path_meta_t *root = find_meta_locked(path);
    if (!root) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_NOT_FOUND;
    }
    if (!allowed_locked(actor_id, root, FSP_ACCESS_SHARE)) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_FORBIDDEN;
    }
    if ((req->set_perm_bits || req->set_level) && !is_owner(actor_id, root)) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_FORBIDDEN;
    }
    if (req->has_grant && req->grant_user_id == root->owner_id) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_BAD_REQUEST;
    }
    /* Lock order: g_perm_lock -> g_user_lock. Check target user only after SHARE passes. */
    if (req->has_grant && fsp_user_find_by_id(req->grant_user_id, NULL) != 0) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_NOT_FOUND;
    }

    fsp_path_meta_t *backup = (fsp_path_meta_t *)malloc(g_meta_count * sizeof(*backup));
    if (!backup) {
        pthread_mutex_unlock(&g_perm_lock);
        return (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
    }
    memcpy(backup, g_metas, g_meta_count * sizeof(*backup));

    int status = (int)FSP_STATUS_OK;

    if (req->has_grant) {
        status = apply_acl_grant_locked(root, req->grant_user_id, req->grant_mask);
        if (status != (int)FSP_STATUS_OK)
            goto rollback;
    }

    if (req->has_revoke)
        apply_acl_revoke_locked(root, req->revoke_user_id);

    if (req->set_perm_bits)
        root->perm_bits = req->perm_bits;
    if (req->set_level)
        root->sharing_level = req->level;

    if (req->recursive) {
        for (size_t i = 0; i < g_meta_count; ++i) {
            if (!is_descendant_path(path, g_metas[i].path))
                continue;
            if (!allowed_locked(actor_id, &g_metas[i], FSP_ACCESS_SHARE))
                continue;
            if (req->set_perm_bits && is_owner(actor_id, &g_metas[i]))
                g_metas[i].perm_bits = req->perm_bits;
            if (req->set_level && is_owner(actor_id, &g_metas[i]))
                g_metas[i].sharing_level = req->level;
            if (req->has_grant && req->grant_user_id != g_metas[i].owner_id) {
                status = apply_acl_grant_locked(&g_metas[i], req->grant_user_id, req->grant_mask);
                if (status != (int)FSP_STATUS_OK)
                    goto rollback;
            }
            if (req->has_revoke)
                apply_acl_revoke_locked(&g_metas[i], req->revoke_user_id);
        }
    }

    if (save_db_locked() != 0) {
        status = (int)FSP_STATUS_INTERNAL_SERVER_ERROR;
        goto rollback;
    }

    free(backup);
    pthread_mutex_unlock(&g_perm_lock);
    return (int)FSP_STATUS_OK;

rollback:
    memcpy(g_metas, backup, g_meta_count * sizeof(*backup));
    free(backup);
    pthread_mutex_unlock(&g_perm_lock);
    return status;
}

int fsp_perm_set_recursive(uint32_t actor_id, const char *path, uint16_t perm_bits,
                           fsp_sharing_level_t level, bool recursive) {
    fsp_perm_update_req_t req;
    memset(&req, 0, sizeof(req));
    req.set_perm_bits = true;
    req.perm_bits = perm_bits;
    req.set_level = true;
    req.level = level;
    req.recursive = recursive;
    return fsp_perm_update(actor_id, path, &req);
}

int fsp_perm_get_meta(const char *path, fsp_path_meta_t *out_meta) {
    if (!path || !out_meta)
        return -1;

    pthread_mutex_lock(&g_perm_lock);
    const fsp_path_meta_t *m = find_meta_locked(path);
    if (!m) {
        pthread_mutex_unlock(&g_perm_lock);
        return -1;
    }
    *out_meta = *m;
    pthread_mutex_unlock(&g_perm_lock);
    return 0;
}
