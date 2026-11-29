/* realpath() is an XSI interface, hidden by strict C11 without this macro. */
#define _XOPEN_SOURCE 700

#include "server/fsp_vfs.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static fsp_status_t path_error(int error) {
    switch (error) {
        case ENOENT:
        case ENOTDIR:
            return FSP_STATUS_NOT_FOUND;
        case EACCES:
        case EPERM:
        case ELOOP:
            return FSP_STATUS_FORBIDDEN;
        case ENAMETOOLONG:
            return FSP_STATUS_BAD_REQUEST;
        default:
            return FSP_STATUS_INTERNAL_SERVER_ERROR;
    }
}

/* Require a path-component boundary, not just a string prefix. */
static bool inside_root(const char* root, const char* path) {
    size_t n = strlen(root);
    return strcmp(root, "/") == 0 ||
           (strncmp(root, path, n) == 0 && (path[n] == '\0' || path[n] == '/'));
}

/* Append components without allocation; reject any attempt to pop past '/'. */
static fsp_status_t normalize(const char* input, char path[FSP_PATH_MAX]) {
    size_t used = strlen(path);
    const char* p = input;
    while (*p != '\0') {
        while (*p == '/')
            ++p;
        const char* start = p;
        while (*p != '\0' && *p != '/')
            ++p;
        size_t n = (size_t)(p - start);
        if (n == 0 || (n == 1 && start[0] == '.'))
            continue;
        if (n == 2 && start[0] == '.' && start[1] == '.') {
            if (used == 1)
                return FSP_STATUS_FORBIDDEN;
            while (used > 1 && path[used - 1] != '/')
                --used;
            if (used > 1)
                --used;
            path[used] = '\0';
        } else {
            size_t separator = used > 1 ? 1 : 0;
            if (used + separator + n >= FSP_PATH_MAX)
                return FSP_STATUS_BAD_REQUEST;
            if (separator != 0)
                path[used++] = '/';
            memcpy(path + used, start, n);
            used += n;
            path[used] = '\0';
        }
    }
    return FSP_STATUS_OK;
}

fsp_status_t vfs_resolve(const char* cwd, const char* input, bool must_exist, char* out_vpath,
                         size_t vpath_size, char* out_realpath, size_t realpath_size) {
    char vpath[FSP_PATH_MAX] = "/";
    char root[PATH_MAX], candidate[PATH_MAX], parent[PATH_MAX], resolved[PATH_MAX];
    struct stat st;
    fsp_status_t status;

    if (out_vpath != NULL && vpath_size > 0)
        out_vpath[0] = '\0';
    if (out_realpath != NULL && realpath_size > 0)
        out_realpath[0] = '\0';
    if (cwd == NULL || input == NULL || out_vpath == NULL || out_realpath == NULL ||
        vpath_size == 0 || realpath_size == 0 || cwd[0] != '/' || input[0] == '\0' ||
        strnlen(cwd, FSP_PATH_MAX) == FSP_PATH_MAX || strnlen(input, FSP_PATH_MAX) == FSP_PATH_MAX)
        return FSP_STATUS_BAD_REQUEST;

    status = normalize(cwd, vpath);
    if (status != FSP_STATUS_OK)
        return status;
    if (input[0] == '/')
        memcpy(vpath, "/", 2);
    status = normalize(input, vpath);
    if (status != FSP_STATUS_OK)
        return status;

    /* A missing/misconfigured server root is a server error, not a client 404. */
    if (realpath(FSP_DEFAULT_SERVER_STORAGE, root) == NULL || stat(root, &st) != 0 ||
        !S_ISDIR(st.st_mode))
        return FSP_STATUS_INTERNAL_SERVER_ERROR;
    int n =
        snprintf(candidate, sizeof(candidate), "%s%s", strcmp(root, "/") == 0 ? "" : root, vpath);
    if (n < 0 || (size_t)n >= sizeof(candidate))
        return FSP_STATUS_BAD_REQUEST;

    if (strcmp(vpath, "/") != 0) {
        /* Resolve the parent even if the leaf does not exist. This also catches
         * an escape through a parent symlink when realpath(leaf) would fail. */
        char* leaf = strrchr(candidate, '/');
        size_t parent_len = (size_t)(leaf - candidate);
        memcpy(parent, candidate, parent_len);
        parent[parent_len] = '\0';
        if (realpath(parent_len == 0 ? "/" : parent, resolved) == NULL)
            return path_error(errno);
        if (!inside_root(root, resolved))
            return FSP_STATUS_FORBIDDEN;
        if (stat(resolved, &st) != 0)
            return path_error(errno);
        if (!S_ISDIR(st.st_mode))
            return FSP_STATUS_NOT_FOUND;

        if (!must_exist && lstat(candidate, &st) != 0) {
            if (errno != ENOENT)
                return path_error(errno);
            n = snprintf(parent, sizeof(parent), "%s%s%s", resolved,
                         strcmp(resolved, "/") == 0 ? "" : "/", leaf + 1);
            if (n < 0 || (size_t)n >= sizeof(parent))
                return FSP_STATUS_BAD_REQUEST;
            memcpy(resolved, parent, (size_t)n + 1);
            goto success;
        }
    }

    if (realpath(candidate, resolved) == NULL) {
        /* Never return a dangling symlink as a safe creation target. */
        int error = errno;
        if (!must_exist && lstat(candidate, &st) == 0 && S_ISLNK(st.st_mode))
            return FSP_STATUS_FORBIDDEN;
        return path_error(error);
    }
    if (!inside_root(root, resolved))
        return FSP_STATUS_FORBIDDEN;

success:
    if (strlen(vpath) >= vpath_size || strlen(resolved) >= realpath_size)
        return FSP_STATUS_BAD_REQUEST;
    memcpy(out_vpath, vpath, strlen(vpath) + 1);
    memcpy(out_realpath, resolved, strlen(resolved) + 1);
    return FSP_STATUS_OK;
}
