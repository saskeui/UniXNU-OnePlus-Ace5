/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host unit & adversarial test suite for ios16/platform/giulia_sandbox_ext.h.
 * Build with:
 *   clang -std=c11 -Wall -Wextra -Werror -Wshorten-64-to-32 \
 *         -fsanitize=address,undefined -I ios16/platform tests/ios16_sandbox_ext.c
 */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "giulia_sandbox_ext.h"

/* Exact Darwin 22 / iOS 16.7.16 (20H392) libsystem_sandbox.dylib ABI layout checks. */
_Static_assert(sizeof(struct gsb_container_get_args) == 40u, "Op 4 ABI size");
_Static_assert(offsetof(struct gsb_container_get_args, pid) == 0u, "Op 4 pid");
_Static_assert(offsetof(struct gsb_container_get_args, pidversion) == 8u, "Op 4 pidversion");
_Static_assert(offsetof(struct gsb_container_get_args, buf) == 16u, "Op 4 buf");
_Static_assert(offsetof(struct gsb_container_get_args, bufsize) == 24u, "Op 4 bufsize");
_Static_assert(offsetof(struct gsb_container_get_args, has_pidver) == 32u, "Op 4 has_pidver");

_Static_assert(sizeof(struct gsb_issue_args) == 56u, "Op 5 ABI size");
_Static_assert(offsetof(struct gsb_issue_args, ext_class) == 0u, "Op 5 ext_class");
_Static_assert(offsetof(struct gsb_issue_args, ext_type) == 8u, "Op 5 ext_type");
_Static_assert(offsetof(struct gsb_issue_args, data) == 16u, "Op 5 data");
_Static_assert(offsetof(struct gsb_issue_args, flags) == 24u, "Op 5 flags");
_Static_assert(offsetof(struct gsb_issue_args, token_out) == 32u, "Op 5 token_out");
_Static_assert(offsetof(struct gsb_issue_args, target_pid) == 40u, "Op 5 target_pid");
_Static_assert(offsetof(struct gsb_issue_args, target_pidversion) == 48u, "Op 5 target_pidversion");

_Static_assert(sizeof(struct gsb_consume_args) == 24u, "Op 6 ABI size");
_Static_assert(offsetof(struct gsb_consume_args, token) == 0u, "Op 6 token");
_Static_assert(offsetof(struct gsb_consume_args, token_len) == 8u, "Op 6 token_len");
_Static_assert(offsetof(struct gsb_consume_args, handle_out) == 16u, "Op 6 handle_out");

_Static_assert(sizeof(struct gsb_release_args) == 24u, "Op 7 ABI size");
_Static_assert(offsetof(struct gsb_release_args, handle) == 0u, "Op 7 handle");
_Static_assert(offsetof(struct gsb_release_args, legacy_path) == 8u, "Op 7 legacy_path");
_Static_assert(offsetof(struct gsb_release_args, release_path) == 16u, "Op 7 release_path");

_Static_assert(sizeof(struct gsb_update_args) == 16u, "Op 8 ABI size");
_Static_assert(offsetof(struct gsb_update_args, handle) == 0u, "Op 8 handle");
_Static_assert(offsetof(struct gsb_update_args, fd) == 8u, "Op 8 fd");

_Static_assert(sizeof(struct gsb_container_set_args) == 24u, "Op 0x42 ABI size");
_Static_assert(offsetof(struct gsb_container_set_args, pid) == 0u, "Op 0x42 pid");
_Static_assert(offsetof(struct gsb_container_set_args, pidversion) == 8u, "Op 0x42 pidversion");
_Static_assert(offsetof(struct gsb_container_set_args, path) == 16u, "Op 0x42 path");

static void test_canonicalize_and_match(void)
{
    char out[GSB_PATH_MAX];
    size_t len = 0u;

    assert(gsb_canonicalize_path("///private/var//mobile/./Documents/../Documents/report.pdf/",
        out, sizeof(out), &len) == GSB_OK);
    assert(strcmp(out, "/private/var/mobile/Documents/report.pdf") == 0);
    assert(len == strlen(out));

    assert(gsb_canonicalize_path("/", out, sizeof(out), &len) == GSB_OK);
    assert(strcmp(out, "/") == 0 && len == 1u);

    assert(gsb_canonicalize_path("/../../../etc/./hosts", out, sizeof(out), &len) == GSB_OK);
    assert(strcmp(out, "/etc/hosts") == 0);

    assert(gsb_canonicalize_path("/a/b/..", out, sizeof(out), &len) == GSB_OK);
    assert(strcmp(out, "/a") == 0);

    assert(gsb_canonicalize_path("/a/..", out, sizeof(out), &len) == GSB_OK);
    assert(strcmp(out, "/") == 0);

    /* Reject relative, empty, NULL, and overlong paths. */
    assert(gsb_canonicalize_path("relative/file", out, sizeof(out), &len) == GSB_E_INVAL);
    assert(gsb_canonicalize_path("", out, sizeof(out), &len) == GSB_E_INVAL);
    assert(gsb_canonicalize_path(NULL, out, sizeof(out), &len) == GSB_E_INVAL);

    char overlong[GSB_PATH_MAX + 32u];
    overlong[0] = '/';
    memset(overlong + 1u, 'a', sizeof(overlong) - 2u);
    overlong[sizeof(overlong) - 1u] = '\0';
    assert(gsb_canonicalize_path(overlong, out, sizeof(out), &len) == GSB_E_NAMETOOLONG);

    /* Path boundary matching prevents sibling prefix confusion. */
    assert(gsb_path_matches("/private/var/mobile/Documents", "/private/var/mobile/Documents") == 1);
    assert(gsb_path_matches("/private/var/mobile/Documents", "/private/var/mobile/Documents/a.txt") == 1);
    assert(gsb_path_matches("/private/var/mobile/Documents", "/private/var/mobile/DocumentsEvil") == 0);
    assert(gsb_path_matches("/private/var/mobile/Documents", "/private/var/mobile/Doc") == 0);
    assert(gsb_path_matches("/", "/private/var/mobile") == 1);
}

static void test_files_app_cross_process_handoff(void)
{
    static struct gsb_state st;
    static const uint8_t seed[32] = {
        0x10,0x21,0x32,0x43,0x54,0x65,0x76,0x87,
        0x98,0xa9,0xba,0xcb,0xdc,0xed,0xfe,0x0f,
        0x55,0xaa,0x33,0xcc,0x01,0x02,0x03,0x04,
        0xde,0xad,0xbe,0xef,0xca,0xfe,0xba,0xbe
    };
    gsb_init(&st, seed, sizeof(seed));

    /* fileproviderd issues unbound read-write token for CJK + semicolon path. */
    struct gsb_issue_req req = {
        .ext_class = "com.apple.app-sandbox.read-write",
        .data = "/private/var/mobile/Documents//\xe6\xb5\x8b\xe8\xaf\x95;\xe6\x96\x87\xe6\xa1\xa3/",
        .ext_type = GSB_TYPE_FILE,
        .flags = GSB_FLAG_CANONICAL | GSB_FLAG_USER_INTENT,
        .target_pid = 0,
        .target_pidversion = 0u
    };
    char token[GSB_TOKEN_BUF_MAX];
    size_t tok_len = 0u;
    assert(gsb_issue(&st, &req, token, sizeof(token), &tok_len) == GSB_OK);
    assert(tok_len > 114u && tok_len + 1u < GSB_USER_TOKEN_ALLOC);
    assert(st.stat_issued == 1u);

    /* Files.app (pid 202) and SaveToFiles.appex (pid 303) both consume the token. */
    int64_t h_files = -1;
    int64_t h_share = -1;
    assert(gsb_consume(&st, 202, 7u, token, &h_files) == GSB_OK);
    assert(gsb_consume(&st, 303, 9u, token, &h_share) == GSB_OK);
    assert(h_files > 0 && h_share > 0 && h_files != h_share);
    assert(st.active_count == 2u);

    /* Both read-write and read checks succeed inside the granted directory. */
    assert(gsb_check_access(&st, 202, 7u, GSB_TYPE_FILE,
        "com.apple.app-sandbox.read-write",
        "/private/var/mobile/Documents/\xe6\xb5\x8b\xe8\xaf\x95;\xe6\x96\x87\xe6\xa1\xa3/note.txt") == 1);
    assert(gsb_check_access(&st, 303, 9u, GSB_TYPE_FILE,
        "com.apple.app-sandbox.read",
        "/private/var/mobile/Documents/\xe6\xb5\x8b\xe8\xaf\x95;\xe6\x96\x87\xe6\xa1\xa3") == 1);
    /* Sibling path and unrelated PID are denied. */
    assert(gsb_check_access(&st, 202, 7u, GSB_TYPE_FILE,
        "com.apple.app-sandbox.read",
        "/private/var/mobile/Documents/other.txt") == 0);
    assert(gsb_check_access(&st, 404, 1u, GSB_TYPE_FILE,
        "com.apple.app-sandbox.read",
        "/private/var/mobile/Documents/\xe6\xb5\x8b\xe8\xaf\x95;\xe6\x96\x87\xe6\xa1\xa3") == 0);

    /* Op 8 update validates owned file handle and denies foreign process. */
    assert(gsb_update_handle(&st, 202, 7u, h_files) == GSB_OK);
    assert(gsb_update_handle(&st, 303, 9u, h_files) == GSB_E_NOENT);

    /* Cross-process release is denied; SaveToFiles cannot release Files.app handle. */
    assert(gsb_release_handle(&st, 303, 9u, h_files) == GSB_E_NOENT);
    assert(st.active_count == 2u);

    /* Duplicate consume in Files.app deduplicates via refcount. */
    int64_t h_files_dup = -1;
    assert(gsb_consume(&st, 202, 7u, token, &h_files_dup) == GSB_OK);
    assert(h_files_dup == h_files);
    assert(st.active_count == 2u);

    /* First release drops refcount 2->1 (access persists); second drops 1->0. */
    assert(gsb_release_handle(&st, 202, 7u, h_files) == GSB_OK);
    assert(gsb_check_access(&st, 202, 7u, GSB_TYPE_FILE,
        "com.apple.app-sandbox.read",
        "/private/var/mobile/Documents/\xe6\xb5\x8b\xe8\xaf\x95;\xe6\x96\x87\xe6\xa1\xa3") == 1);
    assert(gsb_release_handle(&st, 202, 7u, h_files) == GSB_OK);
    assert(st.active_count == 1u);
    assert(gsb_check_access(&st, 202, 7u, GSB_TYPE_FILE,
        "com.apple.app-sandbox.read",
        "/private/var/mobile/Documents/\xe6\xb5\x8b\xe8\xaf\x95;\xe6\x96\x87\xe6\xa1\xa3") == 0);
    /* Double-release fails cleanly. */
    assert(gsb_release_handle(&st, 202, 7u, h_files) == GSB_E_NOENT);

    /* Handle 0 (from userspace "invalid") is a safe no-op; negative fails. */
    assert(gsb_release_handle(&st, 202, 7u, 0LL) == GSB_OK);
    assert(gsb_release_handle(&st, 202, 7u, -1LL) == GSB_E_INVAL);

    /* Release-by-file path releases SaveToFiles.appex's handle cleanly. */
    assert(gsb_release_file(&st, 202, 7u,
        "/private/var/mobile/Documents/\xe6\xb5\x8b\xe8\xaf\x95;\xe6\x96\x87\xe6\xa1\xa3") == GSB_E_NOENT);
    assert(gsb_release_file(&st, 303, 9u,
        "/private/var/mobile/Documents/./\xe6\xb5\x8b\xe8\xaf\x95;\xe6\x96\x87\xe6\xa1\xa3/") == GSB_OK);
    assert(st.active_count == 0u);
}

static void test_mac_tamper_and_pid_binding(void)
{
    static struct gsb_state st1, st2;
    const uint8_t seed1[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
    const uint8_t seed2[16] = { 16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1 };
    gsb_init(&st1, seed1, sizeof(seed1));
    gsb_init(&st2, seed2, sizeof(seed2));

    /* Reject PID-bound issue with invalid target_pid <= 0. */
    struct gsb_issue_req bad_pid = {
        .ext_class = "com.apple.app-sandbox.read",
        .data = "/private/var/mobile/Documents",
        .ext_type = GSB_TYPE_FILE,
        .flags = GSB_FLAG_PID,
        .target_pid = 0,
        .target_pidversion = 0u
    };
    char tok[GSB_TOKEN_BUF_MAX];
    assert(gsb_issue(&st1, &bad_pid, tok, sizeof(tok), NULL) == GSB_E_INVAL);

    /* Issue PID + pidversion bound token (audit_token style). */
    struct gsb_issue_req req = {
        .ext_class = "com.apple.app-sandbox.read",
        .data = "/private/var/mobile/Documents/secret.txt",
        .ext_type = GSB_TYPE_FILE,
        .flags = GSB_FLAG_PID | GSB_FLAG_PIDVER,
        .target_pid = 505,
        .target_pidversion = 42u
    };
    size_t tok_len = 0u;
    assert(gsb_issue(&st1, &req, tok, sizeof(tok), &tok_len) == GSB_OK);

    int64_t h = -1;
    /* Wrong PID rejected. */
    assert(gsb_consume(&st1, 506, 42u, tok, &h) == GSB_E_PERM);
    /* Recycled PID with wrong pidversion rejected. */
    assert(gsb_consume(&st1, 505, 43u, tok, &h) == GSB_E_PERM);
    assert(st1.stat_pid_denied == 2u);
    /* Token rejected under different boot secret. */
    assert(gsb_consume(&st2, 505, 42u, tok, &h) == GSB_E_PERM);
    assert(st2.stat_bad_mac == 1u);

    /* Tamper 1 char in MAC hex -> rejected. */
    char tampered[GSB_TOKEN_BUF_MAX];
    memcpy(tampered, tok, tok_len + 1u);
    tampered[0] = (tampered[0] == 'a') ? 'b' : 'a';
    assert(gsb_consume(&st1, 505, 42u, tampered, &h) == GSB_E_PERM);

    /* Tamper 1 char in payload path -> rejected. */
    memcpy(tampered, tok, tok_len + 1u);
    tampered[tok_len - 1u] = 'x';
    assert(gsb_consume(&st1, 505, 42u, tampered, &h) == GSB_E_PERM);

    /* Truncated / garbage tokens rejected. */
    assert(gsb_consume(&st1, 505, 42u, "invalid", &h) == GSB_E_INVAL);
    assert(gsb_consume(&st1, 505, 42u, "", &h) == GSB_E_INVAL);

    /* Matching (pid, pidversion) succeeds. */
    assert(gsb_consume(&st1, 505, 42u, tok, &h) == GSB_OK);
    assert(h > 0);
}

static void test_all_extension_types_and_bounds(void)
{
    static struct gsb_state st;
    const uint8_t seed[8] = { 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x11, 0x22 };
    gsb_init(&st, seed, sizeof(seed));

    char tok[GSB_TOKEN_BUF_MAX];
    int64_t h = -1;

    /* Generic with NULL data (exact _sandbox_extension_issue_generic ABI). */
    struct gsb_issue_req gen = {
        .ext_class = "com.apple.tcc.kTCCServicePhotos",
        .data = NULL,
        .ext_type = GSB_TYPE_GENERIC,
        .flags = 0u,
        .target_pid = 0,
        .target_pidversion = 0u
    };
    assert(gsb_issue(&st, &gen, tok, sizeof(tok), NULL) == GSB_OK);
    assert(gsb_consume(&st, 10, 1u, tok, &h) == GSB_OK);
    assert(gsb_check_access(&st, 10, 1u, GSB_TYPE_GENERIC,
        "com.apple.tcc.kTCCServicePhotos", NULL) == 1);
    assert(gsb_update_handle(&st, 10, 1u, h) == GSB_E_NOENT); /* non-file handle */

    /* Mach, IOKit, POSIX IPC types. */
    struct gsb_issue_req mach_req = {
        .ext_class = "com.apple.app-sandbox.mach",
        .data = "com.apple.FileProvider",
        .ext_type = GSB_TYPE_MACH,
        .flags = 0u, .target_pid = 0, .target_pidversion = 0u
    };
    assert(gsb_issue(&st, &mach_req, tok, sizeof(tok), NULL) == GSB_OK);
    assert(gsb_consume(&st, 10, 1u, tok, &h) == GSB_OK);
    assert(gsb_check_access(&st, 10, 1u, GSB_TYPE_MACH,
        "com.apple.app-sandbox.mach", "com.apple.FileProvider") == 1);

    struct gsb_issue_req iokit_req = {
        .ext_class = "com.apple.app-sandbox.iokit-client",
        .data = "IOSurfaceRootUserClient",
        .ext_type = GSB_TYPE_IOKIT,
        .flags = 0u, .target_pid = 0, .target_pidversion = 0u
    };
    assert(gsb_issue(&st, &iokit_req, tok, sizeof(tok), NULL) == GSB_OK);
    assert(gsb_consume(&st, 10, 1u, tok, &h) == GSB_OK);

    struct gsb_issue_req ipc_req = {
        .ext_class = "com.apple.app-sandbox.posix-ipc",
        .data = "group.com.apple.notes",
        .ext_type = GSB_TYPE_POSIX_IPC,
        .flags = 0u, .target_pid = 0, .target_pidversion = 0u
    };
    assert(gsb_issue(&st, &ipc_req, tok, sizeof(tok), NULL) == GSB_OK);
    assert(gsb_consume(&st, 10, 1u, tok, &h) == GSB_OK);

    /* Invalid ext_type and invalid ext_class rejected. */
    struct gsb_issue_req bad_type = mach_req;
    bad_type.ext_type = GSB_TYPE_MAX + 1u;
    assert(gsb_issue(&st, &bad_type, tok, sizeof(tok), NULL) == GSB_E_INVAL);
    struct gsb_issue_req bad_cls = mach_req;
    bad_cls.ext_class = "bad;class";
    assert(gsb_issue(&st, &bad_cls, tok, sizeof(tok), NULL) == GSB_E_INVAL);

    /* Revoke PID 10 -> frees all 4 slots cleanly. */
    assert(gsb_revoke_pid(&st, 10, 1u) == 4u);
    assert(st.active_count == 0u);

    /* Fill all 256 active slots and verify strict bounded cap (257th -> GSB_E_NOMEM). */
    int64_t handles[GSB_MAX_EXTENSIONS];
    for (unsigned i = 0u; i < GSB_MAX_EXTENSIONS; i++) {
        char path[64];
        (void)snprintf(path, sizeof(path), "/private/var/mobile/Documents/file_%u.dat", i);
        struct gsb_issue_req freq = {
            .ext_class = "com.apple.app-sandbox.read",
            .data = path,
            .ext_type = GSB_TYPE_FILE,
            .flags = 0u, .target_pid = 0, .target_pidversion = 0u
        };
        assert(gsb_issue(&st, &freq, tok, sizeof(tok), NULL) == GSB_OK);
        assert(gsb_consume(&st, 77, 1u, tok, &handles[i]) == GSB_OK);
    }
    assert(st.active_count == GSB_MAX_EXTENSIONS);

    struct gsb_issue_req overflow_req = {
        .ext_class = "com.apple.app-sandbox.read",
        .data = "/private/var/mobile/Documents/file_overflow.dat",
        .ext_type = GSB_TYPE_FILE,
        .flags = 0u, .target_pid = 0, .target_pidversion = 0u
    };
    assert(gsb_issue(&st, &overflow_req, tok, sizeof(tok), NULL) == GSB_OK);
    assert(gsb_consume(&st, 77, 1u, tok, &h) == GSB_E_NOMEM);
    assert(st.stat_table_full == 1u);

    /* Release one slot -> next consume succeeds. */
    assert(gsb_release_handle(&st, 77, 1u, handles[123]) == GSB_OK);
    assert(gsb_consume(&st, 77, 1u, tok, &h) == GSB_OK);
    assert(st.active_count == GSB_MAX_EXTENSIONS);

    /* Revoking wrong pidversion does not touch live PID 77 (ver 1). */
    assert(gsb_revoke_pid(&st, 77, 2u) == 0u);
    assert(st.active_count == GSB_MAX_EXTENSIONS);
    assert(gsb_revoke_pid(&st, 77, 1u) == GSB_MAX_EXTENSIONS);
    assert(st.active_count == 0u);
}

static void test_container_registry(void)
{
    static struct gsb_state st;
    const uint8_t seed[4] = { 1, 2, 3, 4 };
    gsb_init(&st, seed, sizeof(seed));

    char buf[GSB_PATH_MAX];
    size_t len = 0u;
    /* Unregistered PID returns GSB_E_NOENT (preserves 0050 default). */
    assert(gsb_container_get(&st, 1, 1u, 0, buf, sizeof(buf), &len) == GSB_E_NOENT);

    assert(gsb_container_set(&st, 202, 11u,
        "/private/var/mobile/Containers/Data/Application/UUID-1//") == GSB_OK);
    assert(st.container_count == 1u);

    assert(gsb_container_get(&st, 202, 11u, 1, buf, sizeof(buf), &len) == GSB_OK);
    assert(strcmp(buf, "/private/var/mobile/Containers/Data/Application/UUID-1") == 0);
    assert(gsb_container_get(&st, 202, 12u, 1, buf, sizeof(buf), &len) == GSB_E_NOENT);
    assert(gsb_container_get(&st, 202, 0u, 0, buf, 16u, &len) == GSB_E_NOSPC);

    /* Process exit clears container path automatically. */
    (void)gsb_revoke_pid(&st, 202, 11u);
    assert(st.container_count == 0u);
    assert(gsb_container_get(&st, 202, 11u, 1, buf, sizeof(buf), &len) == GSB_E_NOENT);
}

int main(void)
{
    test_canonicalize_and_match();
    test_files_app_cross_process_handoff();
    test_mac_tamper_and_pid_binding();
    test_all_extension_types_and_bounds();
    test_container_registry();
    printf("PASS: ios16_sandbox_ext (Darwin 22 Op 4/5/6/7/8/0x42 ABI, HMAC-SHA256, 256-slot cap, PID revocation)\n");
    return 0;
}
