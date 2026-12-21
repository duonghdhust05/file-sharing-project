#include "server/fsp_session.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/fsp_sha256.h"

typedef struct {
    fsp_session_t data;
    int64_t last_active_ms;
} session_slot_t;

static pthread_mutex_t g_session_lock = PTHREAD_MUTEX_INITIALIZER;
static session_slot_t *g_sessions = NULL;
static size_t g_session_count = 0;
static size_t g_session_cap = 0;
static int64_t g_session_timeout_ms = (int64_t)FSP_SESSION_TIMEOUT_S * 1000LL;
static size_t g_max_sessions_per_user = FSP_MAX_SESSIONS_PER_USER;

static int64_t monotonic_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static bool token_equals_ct(const char stored[65], const char *candidate) {
    if (!candidate || candidate[0] == '\0')
        return false;
    size_t clen = strnlen(candidate, 65);
    if (clen >= 65)
        return false;
    char cand_padded[65];
    memset(cand_padded, 0, sizeof(cand_padded));
    memcpy(cand_padded, candidate, clen);
    return fsp_constant_time_memcmp(stored, cand_padded, 64) == 0;
}

/* Sinh UUID v4 theo chuẩn RFC 4122 (36 ký tự) */
static int generate_uuid_v4(char *out, size_t out_size) {
    if (!out || out_size < 37)
        return -1;

    char hex[33];
    if (fsp_random_hex(16, hex, sizeof(hex)) != 0)
        return -1;

    hex[12] = '4';
    char v = hex[16];
    int v_val = (v >= 'a' && v <= 'f') ? (v - 'a' + 10) : (v - '0');
    static const char variant_digits[] = "89ab";
    hex[16] = variant_digits[v_val & 3];

    snprintf(out, out_size, "%.8s-%.4s-%.4s-%.4s-%.12s", hex, hex + 8, hex + 12, hex + 16,
             hex + 20);
    return 0;
}

static void session_destroy_all_locked(void) {
    if (g_sessions) {
        free(g_sessions);
        g_sessions = NULL;
    }
    g_session_count = 0;
    g_session_cap = 0;
}

int fsp_session_init(void) {
    pthread_mutex_lock(&g_session_lock);
    session_destroy_all_locked();
    pthread_mutex_unlock(&g_session_lock);
    return 0;
}

void fsp_session_destroy_all(void) {
    pthread_mutex_lock(&g_session_lock);
    session_destroy_all_locked();
    pthread_mutex_unlock(&g_session_lock);
}

static size_t reap_expired_locked(int64_t now_ms) {
    size_t reaped = 0;
    size_t i = 0;
    while (i < g_session_count) {
        session_slot_t *slot = &g_sessions[i];
        if (!slot->data.is_valid || (now_ms - slot->last_active_ms) > g_session_timeout_ms) {
            slot->data.is_valid = false;
            g_sessions[i] = g_sessions[--g_session_count];
            ++reaped;
        } else {
            ++i;
        }
    }
    return reaped;
}

static size_t active_count_for_user_locked(uint32_t user_id) {
    size_t count = 0;
    for (size_t i = 0; i < g_session_count; ++i) {
        if (g_sessions[i].data.is_valid && g_sessions[i].data.user_id == user_id)
            ++count;
    }
    return count;
}

int fsp_session_create(uint32_t user_id, const char *username, char *out_token, size_t out_size) {
    if (!out_token || out_size < 37)
        return -1;

    char token[65];
    if (generate_uuid_v4(token, sizeof(token)) != 0)
        return -1;

    pthread_mutex_lock(&g_session_lock);
    int64_t now_ms = monotonic_now_ms();
    (void)reap_expired_locked(now_ms);

    if (g_max_sessions_per_user > 0 &&
        active_count_for_user_locked(user_id) >= g_max_sessions_per_user) {
        pthread_mutex_unlock(&g_session_lock);
        return FSP_SESSION_ERR_LIMIT;
    }

    /* Cấp phát thêm bộ nhớ nếu đầy */
    if (g_session_count >= g_session_cap) {
        size_t new_cap = g_session_cap == 0 ? 32 : g_session_cap * 2;
        session_slot_t *new_arr =
            (session_slot_t *)realloc(g_sessions, new_cap * sizeof(session_slot_t));
        if (!new_arr) {
            pthread_mutex_unlock(&g_session_lock);
            return -1;
        }
        g_sessions = new_arr;
        g_session_cap = new_cap;
    }

    session_slot_t *slot = &g_sessions[g_session_count++];
    memset(slot, 0, sizeof(*slot));
    snprintf(slot->data.token, sizeof(slot->data.token), "%s", token);
    slot->data.user_id = user_id;
    if (username) {
        snprintf(slot->data.username, sizeof(slot->data.username), "%s", username);
    }
    snprintf(slot->data.cwd, sizeof(slot->data.cwd), "/");
    slot->data.last_active = (time_t)(now_ms / 1000LL);
    slot->data.is_valid = true;
    slot->last_active_ms = now_ms;

    snprintf(out_token, out_size, "%s", token);
    pthread_mutex_unlock(&g_session_lock);
    return 0;
}

int fsp_session_validate(const char *token, fsp_session_t *out_session) {
    if (!token || token[0] == '\0')
        return -1;

    pthread_mutex_lock(&g_session_lock);
    int64_t now_ms = monotonic_now_ms();

    for (size_t i = 0; i < g_session_count; ++i) {
        session_slot_t *slot = &g_sessions[i];
        if (slot->data.is_valid && token_equals_ct(slot->data.token, token)) {
            /* Kiểm tra quá hạn timeout theo CLOCK_MONOTONIC */
            if (now_ms - slot->last_active_ms > g_session_timeout_ms) {
                slot->data.is_valid = false;
                /* Xóa session quá hạn */
                g_sessions[i] = g_sessions[--g_session_count];
                pthread_mutex_unlock(&g_session_lock);
                return -1;
            }

            slot->last_active_ms = now_ms;
            slot->data.last_active = (time_t)(now_ms / 1000LL);
            if (out_session)
                *out_session = slot->data;
            pthread_mutex_unlock(&g_session_lock);
            return 0;
        }
    }

    pthread_mutex_unlock(&g_session_lock);
    return -1;
}

int fsp_session_destroy(const char *token) {
    if (!token || token[0] == '\0')
        return -1;

    pthread_mutex_lock(&g_session_lock);
    for (size_t i = 0; i < g_session_count; ++i) {
        if (token_equals_ct(g_sessions[i].data.token, token)) {
            g_sessions[i] = g_sessions[--g_session_count];
            pthread_mutex_unlock(&g_session_lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&g_session_lock);
    return -1;
}

int fsp_session_set_cwd(const char *token, const char *cwd) {
    if (!token || token[0] == '\0' || !cwd)
        return -1;

    pthread_mutex_lock(&g_session_lock);
    int64_t now_ms = monotonic_now_ms();

    for (size_t i = 0; i < g_session_count; ++i) {
        session_slot_t *slot = &g_sessions[i];
        if (slot->data.is_valid && token_equals_ct(slot->data.token, token)) {
            if (now_ms - slot->last_active_ms > g_session_timeout_ms) {
                slot->data.is_valid = false;
                g_sessions[i] = g_sessions[--g_session_count];
                pthread_mutex_unlock(&g_session_lock);
                return -1;
            }
            snprintf(slot->data.cwd, sizeof(slot->data.cwd), "%s", cwd);
            slot->last_active_ms = now_ms;
            slot->data.last_active = (time_t)(now_ms / 1000LL);
            pthread_mutex_unlock(&g_session_lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&g_session_lock);
    return -1;
}

void fsp_session_set_timeout_ms(int64_t timeout_ms) {
    pthread_mutex_lock(&g_session_lock);
    g_session_timeout_ms = (timeout_ms > 0) ? timeout_ms : (int64_t)FSP_SESSION_TIMEOUT_S * 1000LL;
    pthread_mutex_unlock(&g_session_lock);
}

size_t fsp_session_reap_expired(void) {
    pthread_mutex_lock(&g_session_lock);
    size_t reaped = reap_expired_locked(monotonic_now_ms());
    pthread_mutex_unlock(&g_session_lock);
    return reaped;
}

size_t fsp_session_active_count(void) {
    pthread_mutex_lock(&g_session_lock);
    size_t n = g_session_count;
    pthread_mutex_unlock(&g_session_lock);
    return n;
}

void fsp_session_set_max_per_user(size_t max_sessions) {
    pthread_mutex_lock(&g_session_lock);
    g_max_sessions_per_user = (max_sessions > 0) ? max_sessions : (size_t)FSP_MAX_SESSIONS_PER_USER;
    pthread_mutex_unlock(&g_session_lock);
}

size_t fsp_session_active_count_for_user(uint32_t user_id) {
    pthread_mutex_lock(&g_session_lock);
    (void)reap_expired_locked(monotonic_now_ms());
    size_t n = active_count_for_user_locked(user_id);
    pthread_mutex_unlock(&g_session_lock);
    return n;
}
