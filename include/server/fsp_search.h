#ifndef FSP_SEARCH_H
#define FSP_SEARCH_H

#include <stddef.h>
#include <stdint.h>

#include "common/Config.h"
#include "common/FSPProtocol.h"

#define FSP_SEARCH_MAX_RESULTS 100u

typedef struct {
    char path[FSP_PATH_MAX];
    uint64_t size;
    uint32_t owner_id;
} fsp_search_result_t;

/* Search regular file names from the virtual root (SDD 6.5).
 * ASCII case-insensitive substring and extension matching; other UTF-8 bytes
 * are compared literally. ext may be NULL/empty, ".pdf", "pdf", or ".tar.gz".
 * Keyword must be nonempty, shorter than FSP_PATH_MAX, without control bytes.
 * Directories are traversed regardless of their FSP sharing level, so a shared
 * file in a private parent remains discoverable (SRS FR-6). Each returned file
 * must pass fsp_can_access(READ). Skip symlinks, *.part and non-TSV-safe names.
 * Caller owns results; limit is clamped to 100, zero permits results=NULL.
 * Success returns 200. Errors return an FSP status and clear out_count; partial
 * results must not be used. Internally locks VFS; do not call with its lock held.
 */
fsp_status_t search_by_name(uint32_t user_id, const char* keyword, const char* ext,
                            fsp_search_result_t* results, size_t limit, size_t* out_count);

/* Register SEARCH_QUERY before accepting clients; 0=success, -1=failure. */
int fsp_search_register_handlers(void);

#endif /* FSP_SEARCH_H */
