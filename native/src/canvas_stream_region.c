/*
 * Native Anvil region streaming (.mca + external .mcc) for libcanvas_stream.
 * Java RegionFile delegates all region file access here when enabled.
 *
 * Layout (vanilla / Paper):
 *   header 8192 bytes = 1024 big-endian offset words, then 1024 timestamps.
 *   offset word = (sector << 8) | count; sector 4096 bytes; count >= 256 -> external.
 *   record at sector*4096: 4-byte big-endian (payload_len + 1), 1-byte compression id,
 *   then compressed payload. External chunks store a 1-sector stub with version|0x80 and
 *   the compressed payload in sibling c.<x>.<z>.mcc.
 */
#include "canvas_stream_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SECTOR 4096u
#define HEADER 8192u
#define EXTERNAL_THRESHOLD 256u

typedef struct {
    int fd;
    int sync;
    int version_id;
    char *path;
    char *folder;
    uint32_t offsets[1024];
    uint32_t timestamps[1024];
    uint64_t file_size;
    uint8_t *used;        /* bitmap: one byte per sector (0/1) */
    size_t used_cap;      /* sectors */
    pthread_mutex_t lock;
} cs_region;

static uint32_t be32_read(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void be32_write(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int write_full_at(int fd, const void *buf, size_t len, off_t off) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite(fd, p + done, len - done, off + (off_t)done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

static ssize_t read_full_at(int fd, void *buf, size_t len, off_t off) {
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, off + (off_t)done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) break;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

static uint64_t now_seconds(void) {
    return (uint64_t)time(NULL);
}

static char *join_external(const cs_region *r, int32_t x, int32_t z) {
    size_t n = strlen(r->folder) + 64;
    char *p = (char *)malloc(n);
    if (!p) return NULL;
    snprintf(p, n, "%s/c.%d.%d.mcc", r->folder, x, z);
    return p;
}

static int file_size_of(const char *path, uint64_t *out) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    *out = (uint64_t)st.st_size;
    return 0;
}

static int valid_compression_id(int id) {
    return id >= 1 && id <= 4;
}

static uint32_t region_index(int32_t x, int32_t z) {
    return (uint32_t)((x & 31) + (z & 31) * 32);
}

static int used_get(const cs_region *r, size_t sector) {
    return sector < r->used_cap && r->used[sector] != 0;
}

static int used_reserve(cs_region *r, size_t sectors) {
    if (sectors <= r->used_cap) return 0;
    size_t cap = r->used_cap ? r->used_cap : 64;
    while (cap < sectors) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(r->used, cap);
    if (!p) return -1;
    memset(p + r->used_cap, 0, cap - r->used_cap);
    r->used = p;
    r->used_cap = cap;
    return 0;
}

static void used_mark(cs_region *r, size_t sector, size_t count, int value) {
    if (used_reserve(r, sector + count) != 0) return;
    for (size_t i = 0; i < count; i++) r->used[sector + i] = (uint8_t)(value ? 1 : 0);
}

/* Number of sectors a header entry really occupies (Paper handles count==255 specially). */
static uint32_t entry_sector_count(const cs_region *r, uint32_t offset, int *ok) {
    *ok = 0;
    if (offset == 0) return 0;
    uint32_t sector = offset >> 8;
    uint32_t count = offset & 0xFFu;
    if (sector < 2 || count == 0) return 0;
    if (count == 255) {
        uint8_t lenbuf[4];
        if (read_full_at(r->fd, lenbuf, 4, (off_t)sector * SECTOR) != 4) return 0;
        uint32_t len = be32_read(lenbuf);
        count = (uint32_t)((len + 4u) / SECTOR + 1u);
    }
    if (count == 0) return 0;
    *ok = 1;
    return count;
}

static int ensure_used_capacity_for_file(cs_region *r) {
    size_t file_sectors = (size_t)((r->file_size + SECTOR - 1) / SECTOR);
    size_t need = file_sectors < 64 ? 64 : file_sectors + 64;
    return used_reserve(r, need);
}

static void mark_header_sectors(cs_region *r) {
    used_mark(r, 0, 2, 1);
    for (int i = 0; i < 1024; i++) {
        uint32_t off = r->offsets[i];
        if (!off) continue;
        int ok = 0;
        uint32_t count = entry_sector_count(r, off, &ok);
        uint32_t sector = off >> 8;
        if (!ok || sector < 2) continue;
        if ((uint64_t)sector * SECTOR > r->file_size) continue;
        used_mark(r, sector, count, 1);
    }
}

static uint32_t allocate_sectors(cs_region *r, uint32_t need) {
    if (need == 0) return 0;
    size_t file_sectors = (size_t)((r->file_size + SECTOR - 1) / SECTOR);
    if (used_reserve(r, file_sectors + need + 64) != 0) return 0;
    /* first-fit free run starting at sector 2 (header sectors 0..1 stay reserved) */
    size_t limit = r->used_cap;
    size_t run_start = 2, run_len = 0;
    for (size_t s = 2; s < limit; s++) {
        if (!used_get(r, s)) {
            if (run_len == 0) run_start = s;
            run_len++;
            if (run_len >= need) {
                used_mark(r, run_start, need, 1);
                return (uint32_t)run_start;
            }
        } else {
            run_len = 0;
        }
    }
    return 0;
}

static int write_header(cs_region *r) {
    uint8_t *buf = (uint8_t *)malloc(HEADER);
    if (!buf) return -1;
    for (int i = 0; i < 1024; i++) be32_write(buf + i * 4, r->offsets[i]);
    for (int i = 0; i < 1024; i++) be32_write(buf + 4096 + i * 4, r->timestamps[i]);
    int rc = write_full_at(r->fd, buf, HEADER, 0);
    free(buf);
    if (rc == 0 && r->file_size < HEADER) r->file_size = HEADER;
    return rc;
}

uint32_t cs_region_abi_version(void) {
    return CS_REGION_ABI_VERSION;
}

int cs_region_file_exists(const char *path) {
    struct stat st;
    return path != NULL && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

uint64_t cs_region_open(const char *path, const char *folder, int sync, int version_id) {
    if (path == NULL || folder == NULL) return 0;
    cs_region *r = (cs_region *)calloc(1, sizeof(cs_region));
    if (!r) return 0;
    r->fd = -1;
    r->sync = sync;
    r->version_id = version_id;
    pthread_mutex_init(&r->lock, NULL);
    r->path = strdup(path);
    r->folder = strdup(folder);
    if (!r->path || !r->folder) goto fail;

    int flags = O_RDWR | O_CREAT;
#ifdef O_DSYNC
    if (sync) flags |= O_DSYNC;
#endif
    r->fd = open(path, flags, 0666);
    if (r->fd < 0) goto fail;

    struct stat st;
    if (fstat(r->fd, &st) != 0) goto fail;
    r->file_size = (uint64_t)st.st_size;

    uint8_t header[HEADER];
    memset(header, 0, sizeof(header));
    ssize_t got = read_full_at(r->fd, header, HEADER, 0);
    if (got < 0) got = 0;
    for (int i = 0; i < 1024; i++) r->offsets[i] = be32_read(header + i * 4);
    for (int i = 0; i < 1024; i++) r->timestamps[i] = be32_read(header + 4096 + i * 4);
    if (ensure_used_capacity_for_file(r) != 0) goto fail;
    mark_header_sectors(r);
    return (uint64_t)(uintptr_t)r;

fail:
    if (r->fd >= 0) close(r->fd);
    free(r->used);
    free(r->path);
    free(r->folder);
    pthread_mutex_destroy(&r->lock);
    free(r);
    return 0;
}

int cs_region_close(uint64_t handle) {
    cs_region *r = (cs_region *)(uintptr_t)handle;
    if (!r) return CS_ERR_INVALID_ARG;
    pthread_mutex_lock(&r->lock);
    int rc = CS_OK;
    if (r->fd >= 0) {
        struct stat st;
        if (fstat(r->fd, &st) == 0) {
            uint64_t size = (uint64_t)st.st_size;
            uint64_t padded = (size + SECTOR - 1) / SECTOR * SECTOR;
            if (size != padded && padded > 0) {
                uint8_t zero = 0;
                if (write_full_at(r->fd, &zero, 1, (off_t)(padded - 1)) != 0) rc = CS_ERR_IO;
            }
        }
        if (fsync(r->fd) != 0) rc = CS_ERR_IO;
        if (close(r->fd) != 0) rc = CS_ERR_IO;
        r->fd = -1;
    }
    pthread_mutex_unlock(&r->lock);
    pthread_mutex_destroy(&r->lock);
    free(r->used);
    free(r->path);
    free(r->folder);
    free(r);
    return rc;
}

static int read_chunk_locked(cs_region *r, int32_t x, int32_t z,
                             uint8_t *out, size_t out_cap, size_t *out_len,
                             uint8_t *out_version, int *out_external) {
    uint32_t idx = region_index(x, z);
    uint32_t off = r->offsets[idx];
    if (off == 0) return CS_ERR_NOT_FOUND;
    uint32_t sector = off >> 8;
    uint32_t count = off & 0xFFu;
    if (sector < 2) return CS_ERR_CORRUPT;
    if (count == 255) {
        uint8_t lenbuf[4];
        if (read_full_at(r->fd, lenbuf, 4, (off_t)sector * SECTOR) != 4) return CS_ERR_IO;
        uint32_t len = be32_read(lenbuf);
        count = (len + 4u) / SECTOR + 1u;
    }
    if (count == 0 || count > 1024) return CS_ERR_CORRUPT;

    size_t sectors_bytes = (size_t)count * SECTOR;
    uint8_t *tmp = (uint8_t *)malloc(sectors_bytes);
    if (!tmp) return CS_ERR_INTERNAL;
    ssize_t got = read_full_at(r->fd, tmp, sectors_bytes, (off_t)sector * SECTOR);
    if (got < 5) {
        free(tmp);
        return CS_ERR_CORRUPT;
    }
    uint32_t length = be32_read(tmp);
    uint8_t version = tmp[4];
    if (length == 0) {
        free(tmp);
        return CS_ERR_NOT_FOUND;
    }
    if (version & 0x80u) {
        uint8_t ev = (uint8_t)(version & 0x7Fu);
        if (!valid_compression_id(ev) && ev != 127) {
            free(tmp);
            return CS_ERR_CORRUPT;
        }
        char *ext = join_external(r, x, z);
        if (!ext) {
            free(tmp);
            return CS_ERR_INTERNAL;
        }
        uint64_t esize = 0;
        if (file_size_of(ext, &esize) != 0) {
            free(ext);
            free(tmp);
            return CS_ERR_NOT_FOUND;
        }
        if (out_len) *out_len = (size_t)esize;
        if (out_version) *out_version = ev;
        if (out_external) *out_external = 1;
        if (out == NULL || out_cap < esize) {
            free(ext);
            free(tmp);
            return CS_ERR_TOO_LARGE;
        }
        int fd = open(ext, O_RDONLY);
        free(ext);
        if (fd < 0) {
            free(tmp);
            return CS_ERR_IO;
        }
        ssize_t n = read_full_at(fd, out, (size_t)esize, 0);
        close(fd);
        free(tmp);
        return (n == (ssize_t)esize) ? CS_OK : CS_ERR_IO;
    }

    if (!valid_compression_id(version) && version != 127) {
        free(tmp);
        return CS_ERR_CORRUPT;
    }
    int64_t stream_len = (int64_t)length - 1;
    if (stream_len < 0 || (size_t)stream_len > sectors_bytes - 5) {
        free(tmp);
        return CS_ERR_CORRUPT;
    }
    if (out_len) *out_len = (size_t)stream_len;
    if (out_version) *out_version = version;
    if (out_external) *out_external = 0;
    if (out == NULL || out_cap < (size_t)stream_len) {
        free(tmp);
        return CS_ERR_TOO_LARGE;
    }
    if (stream_len > 0) memcpy(out, tmp + 5, (size_t)stream_len);
    free(tmp);
    return CS_OK;
}

int cs_region_get(uint64_t handle, int32_t x, int32_t z,
                  uint8_t *out, size_t out_cap, size_t *out_len,
                  uint8_t *out_version, int *out_external) {
    cs_region *r = (cs_region *)(uintptr_t)handle;
    if (!r || !out_len) return CS_ERR_INVALID_ARG;
    pthread_mutex_lock(&r->lock);
    int rc = read_chunk_locked(r, x, z, out, out_cap, out_len, out_version, out_external);
    pthread_mutex_unlock(&r->lock);
    return rc;
}

static int write_external_temp(const cs_region *r, const uint8_t *payload, size_t len, char **out_tmp) {
    size_t n = strlen(r->folder) + 32;
    char *tmp = (char *)malloc(n);
    if (!tmp) return -1;
    snprintf(tmp, n, "%s/tmp-region-XXXXXX", r->folder);
    int fd = mkstemp(tmp);
    if (fd < 0) {
        free(tmp);
        return -1;
    }
    int rc = 0;
    if (write_full_at(fd, payload, len, 0) != 0) rc = -1;
    if (rc == 0 && fsync(fd) != 0) rc = -1;
    if (close(fd) != 0) rc = -1;
    if (rc != 0) {
        unlink(tmp);
        free(tmp);
        return -1;
    }
    *out_tmp = tmp;
    return 0;
}

int cs_region_put(uint64_t handle, int32_t x, int32_t z, const uint8_t *data, size_t len) {
    cs_region *r = (cs_region *)(uintptr_t)handle;
    if (!r || data == NULL || len < 5) return CS_ERR_INVALID_ARG;
    pthread_mutex_lock(&r->lock);
    uint32_t idx = region_index(x, z);
    uint32_t old_off = r->offsets[idx];
    uint32_t old_sector = old_off >> 8;
    uint32_t old_count = 0;
    if (old_off != 0) {
        int ok = 0;
        old_count = entry_sector_count(r, old_off, &ok);
        if (!ok) old_count = 0;
    }

    uint32_t sectors_needed = (uint32_t)((len + SECTOR - 1) / SECTOR);
    int external = sectors_needed >= EXTERNAL_THRESHOLD;
    uint32_t alloc_sectors = external ? 1u : sectors_needed;
    uint32_t new_sector = allocate_sectors(r, alloc_sectors);
    int rc = CS_OK;
    if (new_sector == 0) {
        rc = CS_ERR_IO;
        goto done;
    }

    char *tmp_ext = NULL;
    char *ext_path = NULL;
    if (external) {
        if (write_external_temp(r, data + 5, len - 5, &tmp_ext) != 0) {
            rc = CS_ERR_IO;
            goto fail_alloc;
        }
        uint8_t stub[5];
        stub[0] = 0; stub[1] = 0; stub[2] = 0; stub[3] = 1;
        stub[4] = (uint8_t)(data[4] | 0x80u);
        if (write_full_at(r->fd, stub, 5, (off_t)new_sector * SECTOR) != 0) {
            rc = CS_ERR_IO;
            goto fail_alloc;
        }
        uint64_t end = (uint64_t)new_sector * SECTOR + 5;
        if (end > r->file_size) r->file_size = end;
        ext_path = join_external(r, x, z);
        if (!ext_path) {
            rc = CS_ERR_INTERNAL;
            goto fail_alloc;
        }
    } else {
        if (write_full_at(r->fd, data, len, (off_t)new_sector * SECTOR) != 0) {
            rc = CS_ERR_IO;
            goto fail_alloc;
        }
        uint64_t end = (uint64_t)new_sector * SECTOR + len;
        if (end > r->file_size) r->file_size = end;
        ext_path = join_external(r, x, z);
    }

    r->offsets[idx] = (new_sector << 8) | (alloc_sectors & 0xFFu);
    r->timestamps[idx] = (uint32_t)now_seconds();
    if (write_header(r) != 0) {
        rc = CS_ERR_IO;
        goto fail_alloc;
    }

    if (external) {
        if (rename(tmp_ext, ext_path) != 0) {
            rc = CS_ERR_IO;
        }
        if (tmp_ext) {
            unlink(tmp_ext);
            free(tmp_ext);
            tmp_ext = NULL;
        }
    } else {
        unlink(ext_path);
    }
    if (old_sector >= 2 && old_count > 0) used_mark(r, old_sector, old_count, 0);
    free(ext_path);
    goto done;

fail_alloc:
    if (tmp_ext) {
        unlink(tmp_ext);
        free(tmp_ext);
    }
    free(ext_path);
    used_mark(r, new_sector, alloc_sectors, 0);
done:
    pthread_mutex_unlock(&r->lock);
    return rc;
}

int cs_region_clear(uint64_t handle, int32_t x, int32_t z) {
    cs_region *r = (cs_region *)(uintptr_t)handle;
    if (!r) return CS_ERR_INVALID_ARG;
    pthread_mutex_lock(&r->lock);
    uint32_t idx = region_index(x, z);
    uint32_t off = r->offsets[idx];
    int rc = CS_OK;
    if (off != 0) {
        int ok = 0;
        uint32_t count = entry_sector_count(r, off, &ok);
        uint32_t sector = off >> 8;
        r->offsets[idx] = 0;
        r->timestamps[idx] = (uint32_t)now_seconds();
        if (write_header(r) != 0) rc = CS_ERR_IO;
        char *ext = join_external(r, x, z);
        if (ext) {
            unlink(ext);
            free(ext);
        }
        if (ok && sector >= 2 && count > 0) used_mark(r, sector, count, 0);
    }
    pthread_mutex_unlock(&r->lock);
    return rc;
}

int cs_region_has(uint64_t handle, int32_t x, int32_t z) {
    cs_region *r = (cs_region *)(uintptr_t)handle;
    if (!r) return 0;
    pthread_mutex_lock(&r->lock);
    int has = r->offsets[region_index(x, z)] != 0;
    pthread_mutex_unlock(&r->lock);
    return has;
}

int cs_region_exists(uint64_t handle, int32_t x, int32_t z) {
    cs_region *r = (cs_region *)(uintptr_t)handle;
    if (!r) return 0;
    pthread_mutex_lock(&r->lock);
    int result = 0;
    uint32_t idx = region_index(x, z);
    uint32_t off = r->offsets[idx];
    if (off != 0) {
        uint32_t sector = off >> 8;
        uint32_t count = off & 0xFFu;
        if (sector >= 2 && count > 0) {
            uint8_t hdr[5];
            if (read_full_at(r->fd, hdr, 5, (off_t)sector * SECTOR) == 5) {
                uint32_t length = be32_read(hdr);
                uint8_t version = hdr[4];
                if (version & 0x80u) {
                    uint8_t ev = (uint8_t)(version & 0x7Fu);
                    char *ext = join_external(r, x, z);
                    uint64_t esize = 0;
                    if (ext && (valid_compression_id(ev) || ev == 127) && file_size_of(ext, &esize) == 0) {
                        result = 1;
                    }
                    free(ext);
                } else if (valid_compression_id(version) || version == 127) {
                    if (length != 0) {
                        int64_t stream_len = (int64_t)length - 1;
                        if (stream_len >= 0 && (uint64_t)stream_len <= (uint64_t)count * SECTOR) result = 1;
                    }
                }
            }
        }
    }
    pthread_mutex_unlock(&r->lock);
    return result;
}

int cs_region_flush(uint64_t handle) {
    cs_region *r = (cs_region *)(uintptr_t)handle;
    if (!r) return CS_ERR_INVALID_ARG;
    pthread_mutex_lock(&r->lock);
    int rc = (r->fd >= 0 && fsync(r->fd) == 0) ? CS_OK : CS_ERR_IO;
    pthread_mutex_unlock(&r->lock);
    return rc;
}
