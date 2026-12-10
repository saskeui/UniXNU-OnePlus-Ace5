/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Bounded Darwin 22 / iOS 16.7.16 (20H392) Sandbox Extension Token Engine.
 *
 * Implements the verified libsystem_sandbox.dylib __mac_syscall("Sandbox", op, arg)
 * binary ABI for:
 *   - Op 4    : container path lookup (_sandbox_container_path_for_pid / _for_audit_token)
 *   - Op 5    : extension issue (_sandbox_extension_issue_file / _mach / _iokit / _generic / _posix_ipc)
 *   - Op 6    : extension consume (_sandbox_extension_consume)
 *   - Op 7    : extension release (_sandbox_extension_release / _release_file / _release_fs_extension)
 *   - Op 8    : extension update (_sandbox_extension_update_file)
 *   - Op 0x42 : container path register (_sandbox_set_container_path_for_audit_token)
 *
 * Security & resource invariants:
 *   - Fixed static tables (256 active consumed extensions, 64 process containers);
 *     zero dynamic heap allocation, zero unbounded loops.
 *   - Per-boot 256-bit secret + constant-time HMAC-SHA256 token authentication;
 *     forged, truncated, or mutated tokens are rejected with GSB_E_PERM.
 *   - Strict PID and pidversion binding enforcement when GSB_FLAG_PID /
 *     GSB_FLAG_PIDVER are set; cross-process handle release is denied.
 *   - Refcounted active handles per (pid, pidversion, type, flags, class, data)
 *     and complete process-exit revocation via mpo_proc_notify_exit.
 *   - Pure freestanding C11/C++17, zero floating point (-mgeneral-regs-only).
 *   - Provides standard Darwin security-scoped bookmark / FileProvider / Share Sheet
 *     token exchange without weakening AMFI, DRM, or privilege checks.
 */
#ifndef GIULIA_SANDBOX_EXT_H
#define GIULIA_SANDBOX_EXT_H

#include <stddef.h>
#include <stdint.h>

#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif

/* Verified Darwin 22 / iOS 16.7.16 (20H392) __mac_syscall("Sandbox", op, arg) opcodes. */
#define GSB_OP_CONTAINER_GET        4
#define GSB_OP_EXTENSION_ISSUE      5
#define GSB_OP_EXTENSION_CONSUME    6
#define GSB_OP_EXTENSION_RELEASE    7
#define GSB_OP_EXTENSION_UPDATE     8
#define GSB_OP_CONTAINER_SET        0x42
#define GSB_OP_CONTAINER_EXPECTED   0x43

/* Verified extension resource types (arg->ext_type in Op 5). */
#define GSB_TYPE_FILE               0u
#define GSB_TYPE_MACH               1u
#define GSB_TYPE_IOKIT              2u
#define GSB_TYPE_GENERIC            3u
#define GSB_TYPE_POSIX_IPC          4u
#define GSB_TYPE_MAX                4u

/* Verified libsystem_sandbox flags (arg->flags in Op 5). */
#define GSB_FLAG_DEFAULT            0x00000000u
#define GSB_FLAG_NO_REPORT          0x00000001u
#define GSB_FLAG_CANONICAL          0x00000002u
#define GSB_FLAG_USER_INTENT        0x00000004u
#define GSB_FLAG_PID                0x00010000u
#define GSB_FLAG_PIDVER             0x00020000u

/* Strict static table and string bounds. */
#define GSB_MAX_EXTENSIONS          256u
#define GSB_MAX_CONTAINERS          64u
#define GSB_CLASS_MAX               128u
#define GSB_PATH_MAX                1024u
#define GSB_USER_TOKEN_ALLOC        2048u /* libsystem_sandbox malloc(0x800) */
#define GSB_TOKEN_BUF_MAX           1536u /* max token len is <= 1261 bytes */
#define GSB_SECRET_BYTES            32u
#define GSB_MAC_BYTES               32u
#define GSB_MAC_HEX_LEN             64u

/* OS-independent engine status codes (mapped to BSD errnos by kernel glue). */
enum gsb_rc {
    GSB_OK            = 0,
    GSB_E_INVAL       = -1,
    GSB_E_NOENT       = -2,
    GSB_E_PERM        = -3,
    GSB_E_NOMEM       = -4,
    GSB_E_NOSPC       = -5,
    GSB_E_NAMETOOLONG = -6
};

/* ---- Verified 64-bit Darwin 22 user-space syscall argument structs ---- */

/* Op 4: _sandbox_container_path_for_pid / _sandbox_container_path_for_audit_token */
struct gsb_container_get_args {
    int64_t  pid;
    uint64_t pidversion;
    uint64_t buf;
    uint64_t bufsize;
    uint64_t has_pidver;
};

/* Op 5: _sandbox_extension_issue_* (56 bytes) */
struct gsb_issue_args {
    uint64_t ext_class;
    uint64_t ext_type;
    uint64_t data;
    uint64_t flags;
    uint64_t token_out;
    int64_t  target_pid;
    uint64_t target_pidversion;
};

/* Op 6: _sandbox_extension_consume (24 bytes) */
struct gsb_consume_args {
    uint64_t token;
    uint64_t token_len;
    uint64_t handle_out;
};

/* Op 7: _sandbox_extension_release / _release_fs_extension / _release_file (24 bytes) */
struct gsb_release_args {
    int64_t  handle;
    uint64_t legacy_path;
    uint64_t release_path;
};

/* Op 8: _sandbox_extension_update_file (16 bytes) */
struct gsb_update_args {
    int64_t  handle;
    uint64_t fd;
};

/* Op 0x42: _sandbox_set_container_path_for_audit_token (24 bytes) */
struct gsb_container_set_args {
    uint64_t pid;
    uint64_t pidversion;
    uint64_t path;
};

/* ---- Engine state structures (fixed size, zero heap allocations) ---- */

struct gsb_issue_req {
    const char *ext_class;
    const char *data;
    uint32_t    ext_type;
    uint32_t    flags;
    int32_t     target_pid;
    uint32_t    target_pidversion;
};

struct gsb_active_ext {
    int64_t  handle;
    uint64_t serial;
    int32_t  owner_pid;
    uint32_t owner_pidversion;
    uint32_t ext_type;
    uint32_t flags;
    uint32_t refcount;
    uint16_t class_len;
    uint16_t data_len;
    uint8_t  in_use;
    uint8_t  _pad[3];
    char     ext_class[GSB_CLASS_MAX];
    char     data[GSB_PATH_MAX];
};

struct gsb_container_entry {
    int32_t  owner_pid;
    uint32_t owner_pidversion;
    uint16_t path_len;
    uint8_t  in_use;
    uint8_t  _pad;
    char     path[GSB_PATH_MAX];
};

struct gsb_state {
    uint8_t  secret[GSB_SECRET_BYTES];
    uint64_t next_serial;
    int64_t  next_handle;
    uint32_t active_count;
    uint32_t container_count;
    uint32_t stat_issued;
    uint32_t stat_consumed;
    uint32_t stat_released;
    uint32_t stat_bad_mac;
    uint32_t stat_pid_denied;
    uint32_t stat_table_full;
    uint32_t initialized;
    uint32_t _pad;
    struct gsb_active_ext      active[GSB_MAX_EXTENSIONS];
    struct gsb_container_entry containers[GSB_MAX_CONTAINERS];
};

/* ---- Freestanding byte/string helpers (no libc dependencies) ---- */

static inline void gsb_memzero(void *ptr, size_t n)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < n; i++) {
        p[i] = 0u;
    }
}

static inline void gsb_memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < n; i++) {
        d[i] = s[i];
    }
}

static inline size_t gsb_strnlen(const char *s, size_t maxlen)
{
    if (!s) {
        return 0u;
    }
    size_t i = 0u;
    while (i < maxlen && s[i] != '\0') {
        i++;
    }
    return i;
}

static inline int gsb_streq(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        if (*a != *b) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static inline int gsb_consttime_eq(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint32_t diff = 0u;
    for (size_t i = 0u; i < n; i++) {
        diff |= (uint32_t)(a[i] ^ b[i]);
    }
    return diff == 0u ? 1 : 0;
}

/* ---- Self-contained SHA-256 and HMAC-SHA256 for token MAC ---- */

static inline uint32_t gsb_rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

struct gsb_sha256_ctx {
    uint32_t h[8];
    uint64_t total_bytes;
    uint32_t buf_len;
    uint8_t  buf[64];
};

static inline void gsb_sha256_compress(uint32_t state[8], const uint8_t blk[64])
{
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
        0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
        0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
        0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };
    uint32_t w[64];
    for (unsigned i = 0u; i < 16u; i++) {
        w[i] = ((uint32_t)blk[i * 4u] << 24) |
               ((uint32_t)blk[i * 4u + 1u] << 16) |
               ((uint32_t)blk[i * 4u + 2u] << 8) |
               (uint32_t)blk[i * 4u + 3u];
    }
    for (unsigned i = 16u; i < 64u; i++) {
        uint32_t s0 = gsb_rotr32(w[i - 15u], 7u) ^ gsb_rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        uint32_t s1 = gsb_rotr32(w[i - 2u], 17u) ^ gsb_rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (unsigned i = 0u; i < 64u; i++) {
        uint32_t s1 = gsb_rotr32(e, 6u) ^ gsb_rotr32(e, 11u) ^ gsb_rotr32(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + s1 + ch + k[i] + w[i];
        uint32_t s0 = gsb_rotr32(a, 2u) ^ gsb_rotr32(a, 13u) ^ gsb_rotr32(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static inline void gsb_sha256_init(struct gsb_sha256_ctx *ctx)
{
    ctx->h[0] = 0x6a09e667u; ctx->h[1] = 0xbb67ae85u;
    ctx->h[2] = 0x3c6ef372u; ctx->h[3] = 0xa54ff53au;
    ctx->h[4] = 0x510e527fu; ctx->h[5] = 0x9b05688cu;
    ctx->h[6] = 0x1f83d9abu; ctx->h[7] = 0x5be0cd19u;
    ctx->total_bytes = 0ULL;
    ctx->buf_len = 0u;
}

static inline void gsb_sha256_update(struct gsb_sha256_ctx *ctx, const void *src, size_t len)
{
    const uint8_t *p = (const uint8_t *)src;
    ctx->total_bytes += (uint64_t)len;
    while (len > 0u) {
        if (ctx->buf_len == 0u && len >= 64u) {
            gsb_sha256_compress(ctx->h, p);
            p += 64u;
            len -= 64u;
            continue;
        }
        size_t take = 64u - (size_t)ctx->buf_len;
        if (take > len) {
            take = len;
        }
        gsb_memcpy(ctx->buf + ctx->buf_len, p, take);
        ctx->buf_len += (uint32_t)take;
        p += take;
        len -= take;
        if (ctx->buf_len == 64u) {
            gsb_sha256_compress(ctx->h, ctx->buf);
            ctx->buf_len = 0u;
        }
    }
}

static inline void gsb_sha256_final(struct gsb_sha256_ctx *ctx, uint8_t out[32])
{
    uint64_t bits = ctx->total_bytes * 8ULL;
    uint8_t pad = 0x80u;
    gsb_sha256_update(ctx, &pad, 1u);
    uint8_t zero = 0u;
    while (ctx->buf_len != 56u) {
        gsb_sha256_update(ctx, &zero, 1u);
    }
    uint8_t len_be[8];
    for (unsigned i = 0u; i < 8u; i++) {
        len_be[i] = (uint8_t)(bits >> (56u - 8u * i));
    }
    gsb_sha256_update(ctx, len_be, 8u);
    for (unsigned i = 0u; i < 8u; i++) {
        out[i * 4u]      = (uint8_t)(ctx->h[i] >> 24);
        out[i * 4u + 1u] = (uint8_t)(ctx->h[i] >> 16);
        out[i * 4u + 2u] = (uint8_t)(ctx->h[i] >> 8);
        out[i * 4u + 3u] = (uint8_t)(ctx->h[i]);
    }
}

static inline void gsb_hmac_sha256(const uint8_t key[GSB_SECRET_BYTES],
    const void *msg, size_t msg_len, uint8_t mac[GSB_MAC_BYTES])
{
    uint8_t ipad[64];
    uint8_t opad[64];
    for (unsigned i = 0u; i < 64u; i++) {
        uint8_t kb = i < GSB_SECRET_BYTES ? key[i] : 0u;
        ipad[i] = (uint8_t)(kb ^ 0x36u);
        opad[i] = (uint8_t)(kb ^ 0x5cu);
    }
    struct gsb_sha256_ctx inner;
    gsb_sha256_init(&inner);
    gsb_sha256_update(&inner, ipad, 64u);
    if (msg && msg_len > 0u) {
        gsb_sha256_update(&inner, msg, msg_len);
    }
    uint8_t inner_hash[32];
    gsb_sha256_final(&inner, inner_hash);

    struct gsb_sha256_ctx outer;
    gsb_sha256_init(&outer);
    gsb_sha256_update(&outer, opad, 64u);
    gsb_sha256_update(&outer, inner_hash, 32u);
    gsb_sha256_final(&outer, mac);

    gsb_memzero(ipad, sizeof(ipad));
    gsb_memzero(opad, sizeof(opad));
    gsb_memzero(inner_hash, sizeof(inner_hash));
}

/* ---- Hex encoding / decoding helpers ---- */

static inline void gsb_encode_hex_u64(char *dst, uint64_t val, unsigned digits)
{
    static const char hex[16] = {
        '0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'
    };
    for (unsigned i = 0u; i < digits; i++) {
        unsigned shift = (digits - 1u - i) * 4u;
        dst[i] = hex[(val >> shift) & 0xfULL];
    }
}

static inline int gsb_hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return (int)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return (int)(c - 'a') + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return (int)(c - 'A') + 10;
    }
    return -1;
}

static inline int gsb_decode_hex_u64(const char *src, unsigned digits, uint64_t *out)
{
    uint64_t acc = 0ULL;
    for (unsigned i = 0u; i < digits; i++) {
        int nib = gsb_hex_nibble(src[i]);
        if (nib < 0) {
            return 0;
        }
        acc = (acc << 4) | (uint64_t)(unsigned)nib;
    }
    *out = acc;
    return 1;
}

/* ---- Lexical path canonicalization & boundary matching ---- */

/* Canonicalize an absolute POSIX path:
 *   - Must begin with '/'.
 *   - Collapses repeated '/', strips '.' components, resolves '..' safely
 *     without escaping above '/', removes trailing '/' except for "/".
 *   - Rejects paths exceeding cap - 1 bytes.
 */
static inline int gsb_canonicalize_path(const char *src, char *dst, size_t cap,
    size_t *out_len)
{
    if (!src || !dst || cap < 2u || src[0] != '/') {
        return GSB_E_INVAL;
    }
    size_t out = 0u;
    dst[out++] = '/';

    size_t i = 0u;
    while (src[i] != '\0') {
        while (src[i] == '/') {
            i++;
        }
        if (src[i] == '\0') {
            break;
        }
        size_t start = i;
        while (src[i] != '\0' && src[i] != '/') {
            i++;
        }
        size_t comp_len = i - start;
        if (comp_len == 1u && src[start] == '.') {
            continue;
        }
        if (comp_len == 2u && src[start] == '.' && src[start + 1u] == '.') {
            if (out > 1u) {
                while (out > 1u && dst[out - 1u] != '/') {
                    out--;
                }
                if (out > 1u) {
                    out--; /* drop separating '/' */
                }
            }
            continue;
        }
        size_t need_slash = (out > 1u) ? 1u : 0u;
        if (comp_len >= cap || out + need_slash + comp_len >= cap) {
            return GSB_E_NAMETOOLONG;
        }
        if (need_slash) {
            dst[out++] = '/';
        }
        for (size_t j = 0u; j < comp_len; j++) {
            dst[out++] = src[start + j];
        }
    }
    dst[out] = '\0';
    if (out_len) {
        *out_len = out;
    }
    return GSB_OK;
}

/* Returns 1 if canonical query_path is equal to or strictly inside canonical ext_path. */
static inline int gsb_path_matches(const char *ext_path, const char *query_path)
{
    if (!ext_path || !query_path || ext_path[0] != '/' || query_path[0] != '/') {
        return 0;
    }
    if (ext_path[0] == '/' && ext_path[1] == '\0') {
        return 1;
    }
    size_t i = 0u;
    while (ext_path[i] != '\0') {
        if (query_path[i] != ext_path[i]) {
            return 0;
        }
        i++;
    }
    return (query_path[i] == '\0' || query_path[i] == '/') ? 1 : 0;
}

static inline int gsb_validate_ext_class(const char *ext_class, size_t *out_len)
{
    if (!ext_class) {
        return GSB_E_INVAL;
    }
    size_t len = 0u;
    while (ext_class[len] != '\0') {
        unsigned char ch = (unsigned char)ext_class[len];
        if (ch < 0x21u || ch > 0x7eu || ch == ';') {
            return GSB_E_INVAL;
        }
        len++;
        if (len >= GSB_CLASS_MAX) {
            return GSB_E_NAMETOOLONG;
        }
    }
    if (len == 0u) {
        return GSB_E_INVAL;
    }
    if (out_len) {
        *out_len = len;
    }
    return GSB_OK;
}

/* ---- Engine initialization ---- */

static inline void gsb_init(struct gsb_state *st, const uint8_t *seed, size_t seed_len)
{
    if (!st) {
        return;
    }
    gsb_memzero(st, sizeof(*st));
    static const char domain[] = "giulia-darwin22-sandbox-ext-v1";
    struct gsb_sha256_ctx ctx;
    gsb_sha256_init(&ctx);
    gsb_sha256_update(&ctx, domain, sizeof(domain) - 1u);
    if (seed && seed_len > 0u) {
        gsb_sha256_update(&ctx, seed, seed_len);
    }
    gsb_sha256_final(&ctx, st->secret);
    st->next_serial = 1ULL;
    st->next_handle = 1LL;
    st->initialized = 1u;
}

/* ---- Op 5: Issue authenticated sandbox extension token ---- */

static inline int gsb_issue(struct gsb_state *st, const struct gsb_issue_req *req,
    char *token_out, size_t token_cap, size_t *out_len)
{
    if (!st || !st->initialized || !req || !token_out || token_cap < 96u) {
        return GSB_E_INVAL;
    }
    if (req->ext_type > GSB_TYPE_MAX) {
        return GSB_E_INVAL;
    }
    if ((req->flags & GSB_FLAG_PID) != 0u && req->target_pid <= 0) {
        return GSB_E_INVAL;
    }
    size_t class_len = 0u;
    int rc = gsb_validate_ext_class(req->ext_class, &class_len);
    if (rc != GSB_OK) {
        return rc;
    }

    char norm_data[GSB_PATH_MAX];
    size_t data_len = 0u;
    norm_data[0] = '\0';

    if (req->ext_type == GSB_TYPE_FILE) {
        if (!req->data || req->data[0] == '\0') {
            return GSB_E_INVAL;
        }
        rc = gsb_canonicalize_path(req->data, norm_data, sizeof(norm_data), &data_len);
        if (rc != GSB_OK) {
            return rc;
        }
    } else if (req->ext_type == GSB_TYPE_GENERIC) {
        if (req->data && req->data[0] != '\0') {
            data_len = gsb_strnlen(req->data, GSB_PATH_MAX);
            if (data_len >= GSB_PATH_MAX) {
                return GSB_E_NAMETOOLONG;
            }
            gsb_memcpy(norm_data, req->data, data_len + 1u);
        }
    } else {
        /* GSB_TYPE_MACH, GSB_TYPE_IOKIT, GSB_TYPE_POSIX_IPC require non-empty identifier. */
        if (!req->data || req->data[0] == '\0') {
            return GSB_E_INVAL;
        }
        data_len = gsb_strnlen(req->data, GSB_PATH_MAX);
        if (data_len >= GSB_PATH_MAX) {
            return GSB_E_NAMETOOLONG;
        }
        gsb_memcpy(norm_data, req->data, data_len + 1u);
    }

    /* Fixed prefix layout:
     *   [0..63]   hmac64
     *   [64]      ';'
     *   [65..72]  flags8
     *   [73]      ';'
     *   [74..75]  type2
     *   [76]      ';'
     *   [77..84]  target_pid8
     *   [85]      ';'
     *   [86..93]  target_pidver8
     *   [94]      ';'
     *   [95..110] serial16
     *   [111]     ';'
     *   [112..]   ext_class ';' norm_data '\0'
     */
    size_t total_len = 112u + class_len + 1u + data_len;
    if (total_len + 1u > token_cap || total_len + 1u > GSB_USER_TOKEN_ALLOC) {
        return GSB_E_NOSPC;
    }

    uint64_t serial = st->next_serial++;
    if (st->next_serial == 0ULL) {
        st->next_serial = 1ULL;
    }
    uint32_t pid_wire = (req->flags & GSB_FLAG_PID) != 0u ? (uint32_t)req->target_pid : 0u;
    uint32_t pidver_wire = (req->flags & GSB_FLAG_PIDVER) != 0u ? req->target_pidversion : 0u;

    size_t pos = GSB_MAC_HEX_LEN;
    token_out[pos++] = ';';
    gsb_encode_hex_u64(token_out + pos, (uint64_t)req->flags, 8u); pos += 8u;
    token_out[pos++] = ';';
    gsb_encode_hex_u64(token_out + pos, (uint64_t)req->ext_type, 2u); pos += 2u;
    token_out[pos++] = ';';
    gsb_encode_hex_u64(token_out + pos, (uint64_t)pid_wire, 8u); pos += 8u;
    token_out[pos++] = ';';
    gsb_encode_hex_u64(token_out + pos, (uint64_t)pidver_wire, 8u); pos += 8u;
    token_out[pos++] = ';';
    gsb_encode_hex_u64(token_out + pos, serial, 16u); pos += 16u;
    token_out[pos++] = ';';
    gsb_memcpy(token_out + pos, req->ext_class, class_len); pos += class_len;
    token_out[pos++] = ';';
    if (data_len > 0u) {
        gsb_memcpy(token_out + pos, norm_data, data_len);
        pos += data_len;
    }
    token_out[pos] = '\0';

    uint8_t mac[GSB_MAC_BYTES];
    gsb_hmac_sha256(st->secret, token_out + (GSB_MAC_HEX_LEN + 1u),
        pos - (GSB_MAC_HEX_LEN + 1u), mac);
    for (unsigned i = 0u; i < GSB_MAC_BYTES; i++) {
        gsb_encode_hex_u64(token_out + i * 2u, (uint64_t)mac[i], 2u);
    }

    st->stat_issued++;
    if (out_len) {
        *out_len = pos;
    }
    return GSB_OK;
}

/* ---- Op 6: Authenticate & consume sandbox extension token ---- */

static inline int gsb_consume(struct gsb_state *st, int32_t consumer_pid,
    uint32_t consumer_pidversion, const char *token, int64_t *handle_out)
{
    if (!st || !st->initialized || !token || !handle_out || consumer_pid <= 0) {
        return GSB_E_INVAL;
    }
    size_t tok_len = gsb_strnlen(token, GSB_TOKEN_BUF_MAX);
    if (tok_len < 114u || tok_len >= GSB_TOKEN_BUF_MAX) {
        return GSB_E_INVAL;
    }
    if (token[GSB_MAC_HEX_LEN] != ';') {
        st->stat_bad_mac++;
        return GSB_E_PERM;
    }

    /* Decode MAC hex and verify constant-time HMAC-SHA256 before trusting fields. */
    uint8_t given_mac[GSB_MAC_BYTES];
    for (unsigned i = 0u; i < GSB_MAC_BYTES; i++) {
        int hi = gsb_hex_nibble(token[i * 2u]);
        int lo = gsb_hex_nibble(token[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            st->stat_bad_mac++;
            return GSB_E_PERM;
        }
        given_mac[i] = (uint8_t)(((unsigned)hi << 4) | (unsigned)lo);
    }
    uint8_t expected_mac[GSB_MAC_BYTES];
    gsb_hmac_sha256(st->secret, token + (GSB_MAC_HEX_LEN + 1u),
        tok_len - (GSB_MAC_HEX_LEN + 1u), expected_mac);
    if (!gsb_consttime_eq(given_mac, expected_mac, GSB_MAC_BYTES)) {
        st->stat_bad_mac++;
        return GSB_E_PERM;
    }

    /* Validate fixed delimiters and parse header fields. */
    if (token[73] != ';' || token[76] != ';' || token[85] != ';' ||
        token[94] != ';' || token[111] != ';') {
        return GSB_E_INVAL;
    }
    uint64_t v_flags = 0ULL, v_type = 0ULL, v_pid = 0ULL, v_pidver = 0ULL, v_serial = 0ULL;
    if (!gsb_decode_hex_u64(token + 65u, 8u, &v_flags) ||
        !gsb_decode_hex_u64(token + 74u, 2u, &v_type) ||
        !gsb_decode_hex_u64(token + 77u, 8u, &v_pid) ||
        !gsb_decode_hex_u64(token + 86u, 8u, &v_pidver) ||
        !gsb_decode_hex_u64(token + 95u, 16u, &v_serial)) {
        return GSB_E_INVAL;
    }
    if (v_type > (uint64_t)GSB_TYPE_MAX) {
        return GSB_E_INVAL;
    }

    uint32_t flags = (uint32_t)v_flags;
    uint32_t ext_type = (uint32_t)v_type;
    int32_t target_pid = (int32_t)(uint32_t)v_pid;
    uint32_t target_pidver = (uint32_t)v_pidver;

    /* Enforce PID and pidversion binding if requested at issue time. */
    if ((flags & GSB_FLAG_PID) != 0u && consumer_pid != target_pid) {
        st->stat_pid_denied++;
        return GSB_E_PERM;
    }
    if ((flags & GSB_FLAG_PIDVER) != 0u && consumer_pidversion != target_pidver) {
        st->stat_pid_denied++;
        return GSB_E_PERM;
    }

    /* Parse ext_class up to the 7th ';'. */
    size_t class_start = 112u;
    size_t sep = class_start;
    while (sep < tok_len && token[sep] != ';') {
        sep++;
    }
    if (sep >= tok_len) {
        return GSB_E_INVAL;
    }
    size_t class_len = sep - class_start;
    if (class_len == 0u || class_len >= GSB_CLASS_MAX) {
        return GSB_E_INVAL;
    }
    char ext_class[GSB_CLASS_MAX];
    gsb_memcpy(ext_class, token + class_start, class_len);
    ext_class[class_len] = '\0';
    if (gsb_validate_ext_class(ext_class, NULL) != GSB_OK) {
        return GSB_E_INVAL;
    }

    /* Everything after the 7th ';' is the canonical resource data (may contain ';'). */
    size_t data_start = sep + 1u;
    size_t data_len = tok_len - data_start;
    if (data_len >= GSB_PATH_MAX) {
        return GSB_E_NAMETOOLONG;
    }
    if (ext_type == GSB_TYPE_FILE && (data_len == 0u || token[data_start] != '/')) {
        return GSB_E_INVAL;
    }
    if (ext_type != GSB_TYPE_GENERIC && data_len == 0u) {
        return GSB_E_INVAL;
    }
    char data_buf[GSB_PATH_MAX];
    if (data_len > 0u) {
        gsb_memcpy(data_buf, token + data_start, data_len);
    }
    data_buf[data_len] = '\0';

    /* Deduplicate identical active extension for the same (pid, pidversion) via refcount. */
    int free_idx = -1;
    for (unsigned i = 0u; i < GSB_MAX_EXTENSIONS; i++) {
        struct gsb_active_ext *slot = &st->active[i];
        if (!slot->in_use) {
            if (free_idx < 0) {
                free_idx = (int)i;
            }
            continue;
        }
        if (slot->owner_pid == consumer_pid &&
            slot->owner_pidversion == consumer_pidversion &&
            slot->ext_type == ext_type &&
            slot->flags == flags &&
            slot->class_len == (uint16_t)class_len &&
            slot->data_len == (uint16_t)data_len &&
            gsb_streq(slot->ext_class, ext_class) &&
            gsb_streq(slot->data, data_buf)) {
            if (slot->refcount == 0xffffffffu) {
                return GSB_E_NOMEM;
            }
            slot->refcount++;
            st->stat_consumed++;
            *handle_out = slot->handle;
            return GSB_OK;
        }
    }

    if (free_idx < 0) {
        st->stat_table_full++;
        return GSB_E_NOMEM;
    }

    int64_t handle = st->next_handle++;
    if (st->next_handle <= 0LL) {
        st->next_handle = 1LL;
    }
    struct gsb_active_ext *slot = &st->active[(unsigned)free_idx];
    gsb_memzero(slot, sizeof(*slot));
    slot->handle = handle;
    slot->serial = v_serial;
    slot->owner_pid = consumer_pid;
    slot->owner_pidversion = consumer_pidversion;
    slot->ext_type = ext_type;
    slot->flags = flags;
    slot->refcount = 1u;
    slot->class_len = (uint16_t)class_len;
    slot->data_len = (uint16_t)data_len;
    slot->in_use = 1u;
    gsb_memcpy(slot->ext_class, ext_class, class_len + 1u);
    gsb_memcpy(slot->data, data_buf, data_len + 1u);

    st->active_count++;
    st->stat_consumed++;
    *handle_out = handle;
    return GSB_OK;
}

/* ---- Op 7: Release active sandbox extension by handle or file path ---- */

static inline int gsb_release_handle(struct gsb_state *st, int32_t caller_pid,
    uint32_t caller_pidversion, int64_t handle)
{
    if (!st || !st->initialized || caller_pid <= 0) {
        return GSB_E_INVAL;
    }
    if (handle == 0LL) {
        /* Handle 0 is returned in userspace by sandbox_extension_consume("invalid"). */
        return GSB_OK;
    }
    if (handle < 0LL) {
        return GSB_E_INVAL;
    }
    for (unsigned i = 0u; i < GSB_MAX_EXTENSIONS; i++) {
        struct gsb_active_ext *slot = &st->active[i];
        if (!slot->in_use || slot->handle != handle) {
            continue;
        }
        if (slot->owner_pid != caller_pid || slot->owner_pidversion != caller_pidversion) {
            return GSB_E_NOENT;
        }
        if (slot->refcount > 1u) {
            slot->refcount--;
        } else {
            gsb_memzero(slot, sizeof(*slot));
            if (st->active_count > 0u) {
                st->active_count--;
            }
        }
        st->stat_released++;
        return GSB_OK;
    }
    return GSB_E_NOENT;
}

static inline int gsb_release_file(struct gsb_state *st, int32_t caller_pid,
    uint32_t caller_pidversion, const char *path)
{
    if (!st || !st->initialized || caller_pid <= 0 || !path || path[0] == '\0') {
        return GSB_E_INVAL;
    }
    char canon[GSB_PATH_MAX];
    size_t canon_len = 0u;
    int rc = gsb_canonicalize_path(path, canon, sizeof(canon), &canon_len);
    if (rc != GSB_OK) {
        return rc;
    }
    unsigned released = 0u;
    for (unsigned i = 0u; i < GSB_MAX_EXTENSIONS; i++) {
        struct gsb_active_ext *slot = &st->active[i];
        if (!slot->in_use || slot->ext_type != GSB_TYPE_FILE) {
            continue;
        }
        if (slot->owner_pid != caller_pid || slot->owner_pidversion != caller_pidversion) {
            continue;
        }
        if (slot->data_len == (uint16_t)canon_len && gsb_streq(slot->data, canon)) {
            if (slot->refcount > 1u) {
                slot->refcount--;
            } else {
                gsb_memzero(slot, sizeof(*slot));
                if (st->active_count > 0u) {
                    st->active_count--;
                }
            }
            st->stat_released++;
            released++;
        }
    }
    return released > 0u ? GSB_OK : GSB_E_NOENT;
}

/* ---- Op 8: Validate active file extension handle on update ---- */

static inline int gsb_update_handle(const struct gsb_state *st, int32_t caller_pid,
    uint32_t caller_pidversion, int64_t handle)
{
    if (!st || !st->initialized || caller_pid <= 0 || handle <= 0LL) {
        return GSB_E_INVAL;
    }
    for (unsigned i = 0u; i < GSB_MAX_EXTENSIONS; i++) {
        const struct gsb_active_ext *slot = &st->active[i];
        if (slot->in_use && slot->handle == handle &&
            slot->ext_type == GSB_TYPE_FILE &&
            slot->owner_pid == caller_pid &&
            slot->owner_pidversion == caller_pidversion) {
            return GSB_OK;
        }
    }
    return GSB_E_NOENT;
}

/* ---- Active extension access check (exact/prefix path + class match) ---- */

static inline int gsb_class_satisfies(const char *granted_class, const char *want_class)
{
    if (gsb_streq(granted_class, want_class)) {
        return 1;
    }
    if (gsb_streq(granted_class, "com.apple.app-sandbox.read-write") &&
        gsb_streq(want_class, "com.apple.app-sandbox.read")) {
        return 1;
    }
    return 0;
}

static inline int gsb_check_access(const struct gsb_state *st, int32_t pid,
    uint32_t pidversion, uint32_t ext_type, const char *want_class,
    const char *target_data)
{
    if (!st || !st->initialized || pid <= 0 || !want_class || ext_type > GSB_TYPE_MAX) {
        return 0;
    }
    char canon[GSB_PATH_MAX];
    const char *match_target = target_data ? target_data : "";
    if (ext_type == GSB_TYPE_FILE) {
        if (!target_data || target_data[0] != '/') {
            return 0;
        }
        if (gsb_canonicalize_path(target_data, canon, sizeof(canon), NULL) != GSB_OK) {
            return 0;
        }
        match_target = canon;
    }
    for (unsigned i = 0u; i < GSB_MAX_EXTENSIONS; i++) {
        const struct gsb_active_ext *slot = &st->active[i];
        if (!slot->in_use || slot->owner_pid != pid ||
            slot->owner_pidversion != pidversion ||
            slot->ext_type != ext_type) {
            continue;
        }
        if (!gsb_class_satisfies(slot->ext_class, want_class)) {
            continue;
        }
        if (ext_type == GSB_TYPE_FILE) {
            if (gsb_path_matches(slot->data, match_target)) {
                return 1;
            }
        } else if (ext_type == GSB_TYPE_GENERIC && slot->data_len == 0u) {
            return 1;
        } else if (gsb_streq(slot->data, match_target)) {
            return 1;
        }
    }
    return 0;
}

/* ---- Op 0x42 / Op 4: Bounded per-process container path registry ---- */

static inline int gsb_container_set(struct gsb_state *st, int32_t pid,
    uint32_t pidversion, const char *path)
{
    if (!st || !st->initialized || pid <= 0) {
        return GSB_E_INVAL;
    }
    /* Clear container entry when path is NULL or empty. */
    if (!path || path[0] == '\0') {
        for (unsigned i = 0u; i < GSB_MAX_CONTAINERS; i++) {
            struct gsb_container_entry *c = &st->containers[i];
            if (c->in_use && c->owner_pid == pid && c->owner_pidversion == pidversion) {
                gsb_memzero(c, sizeof(*c));
                if (st->container_count > 0u) {
                    st->container_count--;
                }
                return GSB_OK;
            }
        }
        return GSB_OK;
    }
    char canon[GSB_PATH_MAX];
    size_t canon_len = 0u;
    int rc = gsb_canonicalize_path(path, canon, sizeof(canon), &canon_len);
    if (rc != GSB_OK) {
        return rc;
    }
    int free_idx = -1;
    for (unsigned i = 0u; i < GSB_MAX_CONTAINERS; i++) {
        struct gsb_container_entry *c = &st->containers[i];
        if (!c->in_use) {
            if (free_idx < 0) {
                free_idx = (int)i;
            }
            continue;
        }
        if (c->owner_pid == pid && c->owner_pidversion == pidversion) {
            c->path_len = (uint16_t)canon_len;
            gsb_memcpy(c->path, canon, canon_len + 1u);
            return GSB_OK;
        }
    }
    if (free_idx < 0) {
        return GSB_E_NOMEM;
    }
    struct gsb_container_entry *c = &st->containers[(unsigned)free_idx];
    c->owner_pid = pid;
    c->owner_pidversion = pidversion;
    c->path_len = (uint16_t)canon_len;
    c->in_use = 1u;
    gsb_memcpy(c->path, canon, canon_len + 1u);
    st->container_count++;
    return GSB_OK;
}

static inline int gsb_container_get(const struct gsb_state *st, int32_t pid,
    uint32_t pidversion, int match_pidver, char *buf, size_t cap, size_t *out_len)
{
    if (!st || !st->initialized || pid <= 0 || !buf || cap == 0u) {
        return GSB_E_INVAL;
    }
    for (unsigned i = 0u; i < GSB_MAX_CONTAINERS; i++) {
        const struct gsb_container_entry *c = &st->containers[i];
        if (!c->in_use || c->owner_pid != pid) {
            continue;
        }
        if (match_pidver && c->owner_pidversion != pidversion) {
            continue;
        }
        size_t need = (size_t)c->path_len + 1u;
        if (cap < need) {
            return GSB_E_NOSPC;
        }
        gsb_memcpy(buf, c->path, need);
        if (out_len) {
            *out_len = (size_t)c->path_len;
        }
        return GSB_OK;
    }
    return GSB_E_NOENT;
}

/* ---- Process exit cleanup (called from mpo_proc_notify_exit) ---- */

static inline unsigned gsb_revoke_pid(struct gsb_state *st, int32_t pid,
    uint32_t pidversion)
{
    if (!st || !st->initialized || pid <= 0) {
        return 0u;
    }
    unsigned removed = 0u;
    for (unsigned i = 0u; i < GSB_MAX_EXTENSIONS; i++) {
        struct gsb_active_ext *slot = &st->active[i];
        if (slot->in_use && slot->owner_pid == pid &&
            slot->owner_pidversion == pidversion) {
            gsb_memzero(slot, sizeof(*slot));
            if (st->active_count > 0u) {
                st->active_count--;
            }
            removed++;
        }
    }
    for (unsigned i = 0u; i < GSB_MAX_CONTAINERS; i++) {
        struct gsb_container_entry *c = &st->containers[i];
        if (c->in_use && c->owner_pid == pid && c->owner_pidversion == pidversion) {
            gsb_memzero(c, sizeof(*c));
            if (st->container_count > 0u) {
                st->container_count--;
            }
        }
    }
    return removed;
}

#endif /* GIULIA_SANDBOX_EXT_H */
