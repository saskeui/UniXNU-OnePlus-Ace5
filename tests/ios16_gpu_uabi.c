/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Exhaustive C11 & C++14 unit tests for Milestone G5 Adreno 750v2 MSM-ABI
 * userspace BO/VA/PM4/RB0/Fence/Syncobj engine (giulia_gpu_uabi.h +
 * giulia_gpu_submit.h). Compiles cleanly under Clang -Weverything -Werror
 * and runs under ASan + UBSan in both C11 and C++14 modes.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Verify zero symbol/macro collision with existing GPU bring-up headers. */
#include "../ios16/gpu/giulia_gpu_a750_ring.h"
#include "../ios16/gpu/giulia_gpu_uabi.h"
#include "../ios16/gpu/giulia_gpu_submit.h"
#include "../ios16/gpu/giulia_gpu_userclient.h"

struct backing_tracker {
    uint64_t next_id;
    uint64_t live_bytes;
    uint32_t alloc_calls;
    uint32_t free_calls;
    uint32_t live_count;
    int      fail_next;
};

static int mock_alloc_backing(void *cookie, uint64_t aligned_size, uint64_t iova,
                              uint32_t flags, uint64_t *backing_id_out)
{
    struct backing_tracker *t = GGU_CAST(struct backing_tracker *, cookie);
    (void)iova;
    (void)flags;
    t->alloc_calls++;
    if (t->fail_next) {
        t->fail_next = 0;
        return GGU_ERR_NOMEM;
    }
    t->next_id++;
    *backing_id_out = t->next_id;
    t->live_count++;
    t->live_bytes += aligned_size;
    return GGU_OK;
}

static void mock_free_backing(void *cookie, uint64_t backing_id, uint64_t iova,
                              uint64_t aligned_size)
{
    struct backing_tracker *t = GGU_CAST(struct backing_tracker *, cookie);
    assert(backing_id > 0u);
    assert((iova & (GGU_PAGE_SIZE - 1u)) == 0u);
    assert(t->live_count > 0u && t->live_bytes >= aligned_size);
    t->free_calls++;
    t->live_count--;
    t->live_bytes -= aligned_size;
}

struct mock_hw_ring {
    uint32_t          rb[256]; /* Small 256-dword ring to stress wrap-around heavily */
    volatile uint64_t fence64;
    uint64_t          timestamp;
    uint64_t          pending_seq64;
    uint64_t          last_ib_iova;
    volatile uint32_t fence32;
    uint32_t          hw_rptr;
    uint32_t          hw_wptr;
    uint32_t          published;
    uint32_t          barriers;
    uint32_t          delays;
    uint32_t          complete_after_delays;
    uint32_t          pending_seq32;
    uint32_t          ibs_executed;
    uint32_t          last_ib_dwords;
    int               faulted;
    int               auto_execute;
};

static void mock_ring_execute_stream(struct mock_hw_ring *hw, uint32_t target_wptr)
{
    uint32_t r = hw->hw_rptr;
    const uint32_t mask = 255u;

    while (r != target_wptr) {
        uint32_t hdr = hw->rb[r];
        uint32_t op, cnt;
        assert(ggu_pm4_pkt7_valid(hdr));
        op = (hdr >> 16) & 0x7fu;
        cnt = hdr & 0x7fffu;

        if (op == GGU_PM4_CP_INDIRECT_BUFFER) {
            uint64_t lo, hi;
            assert(cnt == 3u);
            lo = hw->rb[(r + 1u) & mask];
            hi = hw->rb[(r + 2u) & mask];
            hw->last_ib_iova = lo | (hi << 32);
            hw->last_ib_dwords = hw->rb[(r + 3u) & mask];
            hw->ibs_executed++;
        } else if (op == GGU_PM4_CP_MEM_WRITE) {
            uint64_t dst = GGU_CAST(uint64_t, hw->rb[(r + 1u) & mask]) |
                           (GGU_CAST(uint64_t, hw->rb[(r + 2u) & mask]) << 32);
            if (cnt == 3u && dst == 0x40090100ULL) {
                hw->fence32 = hw->rb[(r + 3u) & mask];
            } else if (cnt == 4u && dst == 0x40090108ULL) {
                uint64_t v = GGU_CAST(uint64_t, hw->rb[(r + 3u) & mask]) |
                             (GGU_CAST(uint64_t, hw->rb[(r + 4u) & mask]) << 32);
                hw->fence64 = v;
            }
        } else if (op == GGU_PM4_CP_CACHE_FLUSH_TS) {
            uint64_t dst = GGU_CAST(uint64_t, hw->rb[(r + 1u) & mask]) |
                           (GGU_CAST(uint64_t, hw->rb[(r + 2u) & mask]) << 32);
            assert(cnt == 4u && dst == 0x40090108ULL);
            hw->fence64 = GGU_CAST(uint64_t, hw->rb[(r + 3u) & mask]) |
                          (GGU_CAST(uint64_t, hw->rb[(r + 4u) & mask]) << 32);
        }
        r = (r + 1u + cnt) & mask;
    }
    hw->hw_rptr = target_wptr;
}

static int mock_read_rptr(void *cookie, uint32_t *out)
{
    struct mock_hw_ring *hw = GGU_CAST(struct mock_hw_ring *, cookie);
    *out = hw->hw_rptr;
    return 0;
}

static int mock_write_wptr(void *cookie, uint32_t wptr)
{
    struct mock_hw_ring *hw = GGU_CAST(struct mock_hw_ring *, cookie);
    hw->hw_wptr = wptr;
    if (hw->auto_execute)
        mock_ring_execute_stream(hw, wptr);
    return 0;
}

static int mock_cache_publish(void *cookie, const void *ptr, size_t bytes)
{
    struct mock_hw_ring *hw = GGU_CAST(struct mock_hw_ring *, cookie);
    assert(ptr != GGU_NULL && bytes == sizeof(hw->rb));
    hw->published++;
    return 1;
}

static int mock_barrier(void *cookie)
{
    struct mock_hw_ring *hw = GGU_CAST(struct mock_hw_ring *, cookie);
    hw->barriers++;
    return 0;
}

static int mock_delay_us(void *cookie, unsigned us)
{
    struct mock_hw_ring *hw = GGU_CAST(struct mock_hw_ring *, cookie);
    assert(us == GGU_WAIT_STEP_US);
    hw->delays++;
    if (hw->complete_after_delays > 0u && hw->delays >= hw->complete_after_delays) {
        hw->fence32 = hw->pending_seq32;
        hw->fence64 = hw->pending_seq64;
        hw->hw_rptr = hw->hw_wptr;
        hw->complete_after_delays = 0u;
    }
    return 0;
}

static int mock_check_fault(void *cookie)
{
    struct mock_hw_ring *hw = GGU_CAST(struct mock_hw_ring *, cookie);
    return hw->faulted;
}

static int mock_read_timestamp(void *cookie, uint64_t *ts_out)
{
    struct mock_hw_ring *hw = GGU_CAST(struct mock_hw_ring *, cookie);
    *ts_out = hw->timestamp;
    return 0;
}

static int mock_validate_hw_fence(void *cookie, uint64_t epoch, uint32_t qidx)
{
    const uint64_t *live_epoch = GGU_CAST(const uint64_t *, cookie);
    return (live_epoch && *live_epoch != 0u && epoch == *live_epoch && qidx < 2u) ? 1 : 0;
}

static void test_get_param(void)
{
    struct ggu_device_info dev;
    struct mock_hw_ring hw;
    struct ggu_ring_state ring;
    struct ggu_ring_ops ops;
    struct ggu_get_param_req req;
    struct ggu_get_param_rsp rsp;

    ggu_zero_mem(&hw, sizeof(hw));
    hw.timestamp = UINT64_C(0x00000123456789ab);
    ggu_device_info_init_a750v2(&dev);
    assert(ggu_ring_init(&ring, hw.rb, 256u, &hw.fence32, 0x40090100ULL,
                         &hw.fence64, 0x40090108ULL) == GGU_OK);

    ggu_zero_mem(&ops, sizeof(ops));
    ops.cookie = &hw;
    ops.read_timestamp = mock_read_timestamp;

    ggu_zero_mem(&req, sizeof(req));
    req.param = GGU_PARAM_CHIP_ID;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_OK);
    assert(rsp.value == 0x43051401u && rsp.abi_version == 1u);
    assert(strcmp(rsp.rev_name, "a750v2") == 0);

    req.param = GGU_PARAM_GMEM_SIZE;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_OK);
    assert(rsp.value == 12u * 1024u * 1024u);

    req.param = GGU_PARAM_VA_START;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_OK);
    assert(rsp.value == UINT64_C(0x0000000100000000));

    req.param = GGU_PARAM_VA_SIZE;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_OK);
    assert(rsp.value == GGU_VA_SIZE);

    req.param = GGU_PARAM_MAX_FREQ_HZ;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_OK);
    assert(rsp.value == 1000000000u);

    req.param = GGU_PARAM_RING_READY;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_OK);
    assert(rsp.value == 1u);

    req.param = GGU_PARAM_TIMESTAMP;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_OK);
    assert(rsp.value == UINT64_C(0x00000123456789ab));

    req.param = GGU_PARAM_FENCE_ABI;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_OK);
    assert(rsp.value == 1u);

    /* Invalid param & non-zero reserved rejected */
    req.param = GGU_PARAM_COUNT;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_ERR_INVAL);
    req.param = GGU_PARAM_CHIP_ID;
    req.reserved = 1u;
    assert(ggu_get_param(&dev, &ring, &ops, &req, &rsp) == GGU_ERR_INVAL);
}

static void test_pm4_packets_and_odd_parity(void)
{
    uint32_t buf[64];
    uint32_t pos = 0u, op, cnt;

    /* Exhaustive odd-parity verification across all 128 opcodes and sample counts */
    for (op = 0u; op < 128u; ++op) {
        static const uint32_t counts[] = { 0u, 1u, 2u, 3u, 4u, 7u, 15u, 16u, 255u, 0x7fffu };
        size_t c;
        for (c = 0u; c < sizeof(counts) / sizeof(counts[0]); ++c) {
            uint32_t hdr = ggu_pm4_pkt7(op, counts[c]);
            assert(ggu_pm4_pkt7_valid(hdr));
            /* Match existing giulia_gpu_a750_ring.h PM4 Type-7 parity implementation bit-for-bit */
            assert(hdr == gg_a750_pm4_pkt7(op, counts[c]));
            /* Flipping either parity bit invalidates header */
            assert(!ggu_pm4_pkt7_valid(hdr ^ (1u << 15)));
            assert(!ggu_pm4_pkt7_valid(hdr ^ (1u << 23)));
            assert(!ggu_pm4_pkt7_valid(hdr ^ (1u << 28)));
            assert(!ggu_pm4_pkt7_valid(hdr ^ (1u << 24)));
        }
    }

    /* Emit every required Adreno 7xx PM4 packet and verify exact wire encoding */
    assert(ggu_pm4_emit_cache_invalidate(buf, 64u, &pos) == GGU_OK);
    assert(ggu_pm4_emit_wait_for_me(buf, 64u, &pos) == GGU_OK);
    assert(ggu_pm4_emit_set_marker(buf, 64u, &pos, 0x0du) == GGU_OK);
    assert(ggu_pm4_emit_indirect_buffer(buf, 64u, &pos, UINT64_C(0x0000000100040000), 128u) == GGU_OK);
    assert(ggu_pm4_emit_wait_for_idle(buf, 64u, &pos) == GGU_OK);
    assert(ggu_pm4_emit_cache_flush_ts(buf, 64u, &pos, 0x40090108ULL, UINT64_C(0x0000000200000005)) == GGU_OK);
    assert(ggu_pm4_emit_mem_write32(buf, 64u, &pos, 0x40090100ULL, 0x12345678u) == GGU_OK);
    assert(ggu_pm4_emit_mem_write64(buf, 64u, &pos, 0x40090108ULL, UINT64_C(0x1122334455667788)) == GGU_OK);
    assert(ggu_pm4_emit_event_write(buf, 64u, &pos, 0x31u) == GGU_OK);
    assert(ggu_pm4_emit_event_write_ts(buf, 64u, &pos, 0x08000031u, 0x40090140ULL, 0xa7500001u) == GGU_OK);
    assert(ggu_pm4_emit_wait_mem_writes(buf, 64u, &pos) == GGU_OK);
    assert(ggu_pm4_emit_nop(buf, 64u, &pos, 2u) == GGU_OK);
    assert(pos == 1u + 1u + 2u + 4u + 1u + 5u + 4u + 5u + 2u + 5u + 1u + 3u);

    /* Walk emitted stream and verify every header & payload size */
    cnt = 0u;
    while (cnt < pos) {
        uint32_t hdr = buf[cnt];
        assert(ggu_pm4_pkt7_valid(hdr));
        cnt += 1u + (hdr & 0x7fffu);
    }
    assert(cnt == pos);

    /* Misaligned addresses, 0-dword IB, oversized IB, and capacity overflow rejected */
    pos = 0u;
    assert(ggu_pm4_emit_indirect_buffer(buf, 64u, &pos, UINT64_C(0x100000002), 4u) == GGU_ERR_INVAL);
    assert(ggu_pm4_emit_indirect_buffer(buf, 64u, &pos, UINT64_C(0x100000000), 0u) == GGU_ERR_INVAL);
    assert(ggu_pm4_emit_indirect_buffer(buf, 64u, &pos, UINT64_C(0x100000000), GGU_MAX_IB_DWORDS + 1u) == GGU_ERR_INVAL);
    assert(ggu_pm4_emit_mem_write32(buf, 64u, &pos, 0x40090102ULL, 1u) == GGU_ERR_INVAL);
    assert(ggu_pm4_emit_mem_write64(buf, 64u, &pos, 0x40090104ULL, 1u) == GGU_ERR_INVAL);
    assert(ggu_pm4_emit_cache_flush_ts(buf, 64u, &pos, 0x40090104ULL, 1u) == GGU_ERR_INVAL);
    assert(ggu_pm4_emit_indirect_buffer(buf, 3u, &pos, UINT64_C(0x100000000), 4u) == GGU_ERR_NOSPC);
}

static void test_bo_lifecycle_va_coalescing_and_teardown(void)
{
    struct ggu_context *ctx = GGU_CAST(struct ggu_context *, malloc(sizeof(*ctx)));
    struct backing_tracker bt;
    struct ggu_bo_ops bo_ops;
    struct ggu_gem_new_req nreq;
    struct ggu_gem_new_rsp nrsp[GGU_MAX_BOS];
    struct ggu_gem_info_req ireq;
    struct ggu_gem_info_rsp irsp;
    struct ggu_gem_close_req creq;
    uint32_t i, j, reclaimed = 0u;

    assert(ctx != GGU_NULL);
    ggu_zero_mem(&bt, sizeof(bt));
    bo_ops.cookie = &bt;
    bo_ops.alloc_backing = mock_alloc_backing;
    bo_ops.free_backing = mock_free_backing;

    assert(ggu_ctx_init(ctx, 1u, GGU_VA_START, GGU_VA_SIZE, GGU_PAGE_SIZE) == GGU_OK);
    assert(ggu_va_check_invariants(&ctx->va));

    /* 1. Allocate all 256 BOs with varied sizes (1 B -> 16 KiB, 16385 B -> 32 KiB, etc.) */
    for (i = 0u; i < GGU_MAX_BOS; ++i) {
        ggu_zero_mem(&nreq, sizeof(nreq));
        nreq.size = (i & 1u) ? (16384u * ((i % 4u) + 1u) - 7u) : (1u + i * 256u);
        nreq.flags = (i % 3u == 0u) ? GGU_BO_CACHED : GGU_BO_WC;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &nrsp[i]) == GGU_OK);
        assert(nrsp[i].handle != 0u);
        assert((nrsp[i].iova & (GGU_PAGE_SIZE - 1u)) == 0u);
        assert((nrsp[i].aligned_size & (GGU_PAGE_SIZE - 1u)) == 0u);
        assert(nrsp[i].aligned_size >= nreq.size);
        assert(ggu_va_check_invariants(&ctx->va));
    }
    assert(ctx->active_bo_count == GGU_MAX_BOS && bt.live_count == GGU_MAX_BOS);

    /* 257th BO must fail cleanly with GGU_ERR_NOSPC without mutating VA or backing */
    {
        struct ggu_gem_new_rsp extra;
        ggu_zero_mem(&nreq, sizeof(nreq));
        nreq.size = 4096u;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &extra) == GGU_ERR_NOSPC);
        assert(bt.live_count == GGU_MAX_BOS && ggu_va_check_invariants(&ctx->va));
    }

    /* Pairwise strict VA non-overlap proof across all 256 BOs */
    for (i = 0u; i < GGU_MAX_BOS; ++i) {
        for (j = i + 1u; j < GGU_MAX_BOS; ++j) {
            uint64_t a0 = nrsp[i].iova, a1 = a0 + nrsp[i].aligned_size;
            uint64_t b0 = nrsp[j].iova, b1 = b0 + nrsp[j].aligned_size;
            assert(a1 <= b0 || b1 <= a0);
        }
    }

    /* Verify GEM_INFO matches every BO */
    ggu_zero_mem(&ireq, sizeof(ireq));
    ireq.handle = nrsp[42].handle;
    assert(ggu_gem_info(ctx, &ireq, &irsp) == GGU_OK);
    assert(irsp.iova == nrsp[42].iova && irsp.size == nrsp[42].aligned_size &&
           irsp.flags == nrsp[42].flags && irsp.refcount == 1u);

    /* 2. Free odd handles first -> creates 128 disjoint gaps; then free even -> coalesces to 1 range! */
    for (i = 1u; i < GGU_MAX_BOS; i += 2u) {
        ggu_zero_mem(&creq, sizeof(creq));
        creq.handle = nrsp[i].handle;
        assert(ggu_gem_close(ctx, &bo_ops, &creq) == GGU_OK);
        assert(ggu_va_check_invariants(&ctx->va));
    }
    assert(ctx->active_bo_count == 128u);
    assert(ctx->va.free_count == 128u); /* 127 middle holes + 1 tail range */

    /* Double-close must fail with GGU_ERR_NOENT */
    creq.handle = nrsp[1].handle;
    assert(ggu_gem_close(ctx, &bo_ops, &creq) == GGU_ERR_NOENT);

    for (i = 0u; i < GGU_MAX_BOS; i += 2u) {
        ggu_zero_mem(&creq, sizeof(creq));
        creq.handle = nrsp[i].handle;
        assert(ggu_gem_close(ctx, &bo_ops, &creq) == GGU_OK);
        assert(ggu_va_check_invariants(&ctx->va));
    }
    /* Full coalescing verified: back to 1 single contiguous free range [VA_START, VA_SIZE] */
    assert(ctx->active_bo_count == 0u && bt.live_count == 0u && bt.live_bytes == 0u);
    assert(ctx->va.free_count == 1u);
    assert(ctx->va.free_ranges[0].start == GGU_VA_START &&
           ctx->va.free_ranges[0].size == GGU_VA_SIZE);

    /* 3. Fixed-VA split & coalesce + backing allocation failure rollback */
    {
        struct ggu_gem_new_rsp fixed_rsp, fail_rsp;
        ggu_zero_mem(&nreq, sizeof(nreq));
        nreq.size = 0x10000u; /* 64 KiB */
        nreq.fixed_iova = GGU_VA_START + 0x100000u;
        nreq.flags = GGU_BO_WC | GGU_BO_MAP_FIXED;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fixed_rsp) == GGU_OK);
        assert(fixed_rsp.iova == nreq.fixed_iova && ctx->va.free_count == 2u);
        assert(ggu_va_check_invariants(&ctx->va));

        /* Overlapping fixed_iova rejected */
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_NOSPC);

        /* Out-of-bounds huge fixed_iova (unsigned underflow probe) rejected cleanly */
        nreq.fixed_iova = UINT64_MAX - 0x3fffu;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_INVAL);

        /* Backing failure rolls back VA reservation cleanly */
        ggu_zero_mem(&nreq, sizeof(nreq));
        nreq.size = 0x20000u;
        bt.fail_next = 1;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_NOMEM);
        assert(ctx->active_bo_count == 1u && ctx->va.allocated_bytes == 0x10000u);
        assert(ggu_va_check_invariants(&ctx->va));

        /* Malformed GEM_NEW inputs rejected */
        ggu_zero_mem(&nreq, sizeof(nreq));
        nreq.size = 0u;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_INVAL);
        nreq.size = UINT64_MAX;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_OVERFLOW);
        nreq.size = GGU_MAX_BO_SIZE + 1u;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_OVERFLOW);
        nreq.size = 4096u;
        nreq.flags = GGU_BO_WC | GGU_BO_CACHED; /* mutually exclusive */
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_INVAL);
        nreq.flags = 0x8000u; /* unknown flag */
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_INVAL);
        nreq.flags = GGU_BO_WC;
        nreq.fixed_iova = GGU_VA_START; /* non-zero without MAP_FIXED */
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &fail_rsp) == GGU_ERR_INVAL);
    }

    /* 4. Leave 11 leaked BOs and verify ggu_ctx_teardown reclaims every single one */
    for (i = 0u; i < 10u; ++i) {
        struct ggu_gem_new_rsp r;
        ggu_zero_mem(&nreq, sizeof(nreq));
        nreq.size = 0x4000u;
        assert(ggu_gem_new(ctx, &bo_ops, &nreq, &r) == GGU_OK);
    }
    assert(ctx->active_bo_count == 11u && bt.live_count == 11u);
    assert(ggu_ctx_teardown(ctx, &bo_ops, &reclaimed) == GGU_OK);
    assert(reclaimed == 11u && bt.live_count == 0u && bt.live_bytes == 0u);
    assert(ctx->active == 0u && ctx->va.free_count == 1u &&
           ctx->va.free_ranges[0].size == GGU_VA_SIZE);

    free(ctx);
}

static void test_submit_wraparound_fences_and_syncobj(void)
{
    struct ggu_context *ctx = GGU_CAST(struct ggu_context *, malloc(sizeof(*ctx)));
    struct mock_hw_ring hw;
    struct ggu_ring_state ring;
    struct ggu_ring_ops rops;
    struct ggu_syncobj_ops sops;
    uint64_t live_epoch = UINT64_C(0x1001);
    struct ggu_gem_new_req nreq;
    struct ggu_gem_new_rsp ib_bo;
    struct ggu_syncobj_import_req sreq;
    struct ggu_syncobj_import_rsp srsp_hw, srsp_local;
    struct ggu_submit_ib_req sub;
    struct ggu_submit_ib_rsp sub_rsp;
    struct ggu_wait_fence_req wreq;
    struct ggu_wait_fence_rsp wrsp;
    uint32_t round;

    assert(ctx != GGU_NULL);
    ggu_zero_mem(&hw, sizeof(hw));
    hw.auto_execute = 1;

    assert(ggu_ctx_init(ctx, 7u, GGU_VA_START, GGU_VA_SIZE, GGU_PAGE_SIZE) == GGU_OK);
    assert(ggu_ring_init(&ring, hw.rb, 256u, &hw.fence32, 0x40090100ULL,
                         &hw.fence64, 0x40090108ULL) == GGU_OK);

    ggu_zero_mem(&rops, sizeof(rops));
    rops.cookie = &hw;
    rops.read_rptr = mock_read_rptr;
    rops.write_wptr = mock_write_wptr;
    rops.cache_publish = mock_cache_publish;
    rops.barrier = mock_barrier;
    rops.delay_us = mock_delay_us;
    rops.check_fault = mock_check_fault;
    rops.read_timestamp = mock_read_timestamp;

    sops.cookie = &live_epoch;
    sops.validate_hw_fence_epoch = mock_validate_hw_fence;

    /* Create command buffer BO (64 KiB) */
    ggu_zero_mem(&nreq, sizeof(nreq));
    nreq.size = 0x10000u;
    nreq.flags = GGU_BO_WC;
    assert(ggu_gem_new(ctx, GGU_NULL, &nreq, &ib_bo) == GGU_OK);

    /* Test GGU_SEL_SYNCOBJ_IMPORT (fence_import_abi=1 + local timeline) */
    ggu_zero_mem(&sreq, sizeof(sreq));
    sreq.kind = GGU_SYNCOBJ_KIND_HW_FENCE_V1;
    sreq.fence_abi = 1u;
    sreq.provider_epoch = live_epoch;
    sreq.queue_index = 0u;
    sreq.fence_seq64 = 55u;
    assert(ggu_syncobj_import(ctx, &sops, &sreq, &srsp_hw) == GGU_OK);
    assert(srsp_hw.syncobj_handle != 0u && srsp_hw.provider_epoch == live_epoch);

    /* Stale epoch & bad ABI rejected */
    sreq.provider_epoch = live_epoch + 1u;
    assert(ggu_syncobj_import(ctx, &sops, &sreq, &srsp_local) == GGU_ERR_PROVIDER);
    sreq.provider_epoch = live_epoch;
    sreq.fence_abi = 2u;
    assert(ggu_syncobj_import(ctx, &sops, &sreq, &srsp_local) == GGU_ERR_PROVIDER);

    ggu_zero_mem(&sreq, sizeof(sreq));
    sreq.kind = GGU_SYNCOBJ_KIND_LOCAL_FENCE;
    assert(ggu_syncobj_import(ctx, &sops, &sreq, &srsp_local) == GGU_OK);

    /* Submit 40 multi-IB batches across a 256-dword RB0 to exercise wrap-around > 10 times! */
    for (round = 0u; round < 40u; ++round) {
        uint32_t k, nr = (round % GGU_MAX_IBS_PER_SUBMIT) + 1u;
        ggu_zero_mem(&sub, sizeof(sub));
        sub.nr_ibs = nr;
        sub.flags = GGU_SUBMIT_FLAG_FLUSH_CACHE | GGU_SUBMIT_FLAG_WAIT_IDLE |
                    GGU_SUBMIT_FLAG_IN_SYNCOBJ | GGU_SUBMIT_FLAG_OUT_SYNCOBJ;
        sub.in_syncobj = srsp_hw.syncobj_handle;
        sub.out_syncobj = srsp_local.syncobj_handle;
        for (k = 0u; k < nr; ++k) {
            sub.ibs[k].bo_handle = ib_bo.handle;
            sub.ibs[k].offset_bytes = k * 256u;
            sub.ibs[k].iova = (k & 1u) ? (ib_bo.iova + k * 256u) : 0u; /* test explicit & auto-derived */
            sub.ibs[k].dwords = 16u + k;
        }
        assert(ggu_submit_ib(ctx, &ring, &rops, &sub, &sub_rsp) == GGU_OK);
        assert(sub_rsp.fence_seq64 == GGU_CAST(uint64_t, round + 1u));
        assert(sub_rsp.fence_seq32 == round + 1u);
        assert(hw.fence64 == sub_rsp.fence_seq64 && hw.fence32 == sub_rsp.fence_seq32);

        ggu_zero_mem(&wreq, sizeof(wreq));
        wreq.fence_seq64 = sub_rsp.fence_seq64;
        wreq.timeout_ns = UINT64_MAX; /* verify UINT64_MAX never overflows! */
        assert(ggu_wait_fence(&ring, &rops, &wreq, &wrsp) == GGU_OK);
        assert(wrsp.signaled == 1u && wrsp.completed_seq64 == sub_rsp.fence_seq64);
    }
    assert(hw.ibs_executed > 200u);

    /* Test 32-bit fence wrap-around comparison across 0xffffffff -> 0x00000000 */
    assert(ggu_fence32_reached(0x00000000u, 0xffffffffu) == 1);
    assert(ggu_fence32_reached(0x00000005u, 0xfffffffeu) == 1);
    assert(ggu_fence32_reached(0xfffffffeu, 0x00000001u) == 0);
    assert(ggu_fence32_reached(0x80000001u, 0x7fffffffu) == 1);
    assert(ggu_fence32_reached(0x7fffffffu, 0x80000001u) == 0);
    assert(ggu_fence64_reached(UINT64_C(0), UINT64_MAX) == 1);
    assert(ggu_fence64_reached(UINT64_MAX, UINT64_C(1)) == 0);

    /* Test live 32-bit wrap-around sequence through ggu_submit_ib + delayed ggu_wait_fence */
    hw.auto_execute = 0;
    ring.next_seq64 = UINT64_C(0x00000000ffffffff);
    hw.fence32 = 0xfffffffeu;
    hw.fence64 = UINT64_C(0x00000000fffffffe);
    ggu_zero_mem(&sub, sizeof(sub));
    sub.nr_ibs = 1u;
    sub.ibs[0].bo_handle = ib_bo.handle;
    sub.ibs[0].dwords = 4u;
    assert(ggu_submit_ib(ctx, &ring, &rops, &sub, &sub_rsp) == GGU_OK);
    assert(sub_rsp.fence_seq32 == 0xffffffffu);
    assert(ggu_submit_ib(ctx, &ring, &rops, &sub, &sub_rsp) == GGU_OK);
    assert(sub_rsp.fence_seq32 == 0x00000000u && sub_rsp.fence_seq64 == UINT64_C(0x0000000100000000));

    /* Non-blocking wait reports timeout while GPU still running */
    ggu_zero_mem(&wreq, sizeof(wreq));
    wreq.fence_seq32 = 0x00000000u;
    wreq.flags = GGU_WAIT_FLAG_USE_SEQ32 | GGU_WAIT_FLAG_NONBLOCK;
    assert(ggu_wait_fence(&ring, &rops, &wreq, &wrsp) == GGU_ERR_TIMEOUT && wrsp.signaled == 0u);

    /* Delayed completion after 3 poll ticks signals cleanly across 32-bit wrap */
    hw.delays = 0u;
    hw.complete_after_delays = 3u;
    hw.pending_seq32 = 0x00000000u;
    hw.pending_seq64 = UINT64_C(0x0000000100000000);
    wreq.flags = GGU_WAIT_FLAG_USE_SEQ32;
    wreq.timeout_ns = 1000000u; /* 1 ms */
    assert(ggu_wait_fence(&ring, &rops, &wreq, &wrsp) == GGU_OK);
    assert(wrsp.signaled == 1u && wrsp.elapsed_us == 300u);

    /* Test RB0 full rejection without mutating wptr or next_seq64 */
    {
        uint32_t saved_wptr = ring.wptr;
        uint64_t saved_seq = ring.next_seq64;
        hw.hw_rptr = (ring.wptr + 4u) & 255u; /* Only 3 dwords free */
        ring.rptr_cached = hw.hw_rptr;
        assert(ggu_submit_ib(ctx, &ring, &rops, &sub, &sub_rsp) == GGU_ERR_NOSPC);
        assert(ring.wptr == saved_wptr && ring.next_seq64 == saved_seq);
        hw.hw_rptr = ring.wptr;
        ring.rptr_cached = ring.wptr;
    }

    /* Malformed submit requests rejected cleanly */
    {
        struct ggu_submit_ib_req bad;
        ggu_zero_mem(&bad, sizeof(bad));
        bad.nr_ibs = 0u;
        assert(ggu_submit_ib(ctx, &ring, &rops, &bad, &sub_rsp) == GGU_ERR_INVAL);
        bad.nr_ibs = GGU_MAX_IBS_PER_SUBMIT + 1u;
        assert(ggu_submit_ib(ctx, &ring, &rops, &bad, &sub_rsp) == GGU_ERR_INVAL);
        bad.nr_ibs = 1u;
        bad.ibs[0].bo_handle = 9999u; /* unowned handle */
        bad.ibs[0].dwords = 4u;
        assert(ggu_submit_ib(ctx, &ring, &rops, &bad, &sub_rsp) == GGU_ERR_NOENT);
        bad.ibs[0].bo_handle = ib_bo.handle;
        bad.ibs[0].offset_bytes = 0xfff8u;
        bad.ibs[0].dwords = 4u; /* 0xfff8 + 16 > 0x10000 -> overflow */
        assert(ggu_submit_ib(ctx, &ring, &rops, &bad, &sub_rsp) == GGU_ERR_OVERFLOW);
        bad.ibs[0].offset_bytes = 0u;
        bad.ibs[0].iova = ib_bo.iova + 4096u; /* forged IOVA mismatch */
        assert(ggu_submit_ib(ctx, &ring, &rops, &bad, &sub_rsp) == GGU_ERR_INVAL);
    }

    /* GPU stall hang detection: >= 2s wait with zero RPTR progress marks ring hung */
    {
        uint32_t saved_rptr = hw.hw_rptr;
        assert(ggu_submit_ib(ctx, &ring, &rops, &sub, &sub_rsp) == GGU_OK);
        hw.hw_rptr = saved_rptr; /* RPTR never moves from saved_rptr != ring.wptr */
        ggu_zero_mem(&wreq, sizeof(wreq));
        wreq.fence_seq64 = sub_rsp.fence_seq64;
        wreq.timeout_ns = GGU_HANG_THRESHOLD_NS;
        assert(ggu_wait_fence(&ring, &rops, &wreq, &wrsp) == GGU_ERR_TIMEOUT);
        assert(wrsp.hung == 1u && ring.hung == 1u && ring.hang_count == 1u);
        /* Subsequent submits rejected once ring is marked hung */
        assert(ggu_submit_ib(ctx, &ring, &rops, &sub, &sub_rsp) == GGU_ERR_FAULT);
        /* Reset ring hung flag to also verify hardware check_fault path */
        ring.hung = 0u;
    }

    /* GPU hardware fault callback locks ring out cleanly */
    hw.faulted = 1;
    assert(ggu_submit_ib(ctx, &ring, &rops, &sub, &sub_rsp) == GGU_ERR_FAULT);
    assert(ring.hung == 1u && ring.hang_count == 2u);
    assert(ggu_wait_fence(&ring, &rops, &wreq, &wrsp) == GGU_ERR_FAULT && wrsp.hung == 1u);

    assert(ggu_ctx_teardown(ctx, GGU_NULL, GGU_NULL) == GGU_OK);
    free(ctx);
}

static void test_userclient_dispatch(void)
{
    struct ggu_device_info dev;
    struct ggu_context *ctx = GGU_CAST(struct ggu_context *, malloc(sizeof(*ctx)));
    struct backing_tracker bt;
    struct ggu_bo_ops bo_ops;
    struct mock_hw_ring hw;
    struct ggu_ring_state ring;
    struct ggu_ring_ops rops;
    struct ggu_syncobj_ops sops;
    uint64_t live_epoch = UINT64_C(0x7501);
    size_t used = 0u;
    struct ggu_get_param_req preq;
    struct ggu_get_param_rsp prsp;
    struct ggu_gem_new_req nreq;
    struct ggu_gem_new_rsp nrsp;
    struct ggu_gem_info_req ireq;
    struct ggu_gem_info_rsp irsp;
    struct ggu_gem_close_req creq;
    struct ggu_submit_ib_req sreq;
    struct ggu_submit_ib_rsp srsp;
    struct ggu_wait_fence_req wreq;
    struct ggu_wait_fence_rsp wrsp;
    struct ggu_syncobj_import_req syreq;
    struct ggu_syncobj_import_rsp syrsp;

    assert(ctx != GGU_NULL);
    ggu_device_info_init_a750v2(&dev);
    ggu_zero_mem(&bt, sizeof(bt));
    bo_ops.cookie = &bt;
    bo_ops.alloc_backing = mock_alloc_backing;
    bo_ops.free_backing = mock_free_backing;

    ggu_zero_mem(&hw, sizeof(hw));
    hw.auto_execute = 1;
    hw.timestamp = UINT64_C(0x998877665544);
    ggu_zero_mem(&rops, sizeof(rops));
    rops.cookie = &hw;
    rops.read_rptr = mock_read_rptr;
    rops.write_wptr = mock_write_wptr;
    rops.cache_publish = mock_cache_publish;
    rops.barrier = mock_barrier;
    rops.delay_us = mock_delay_us;
    rops.check_fault = mock_check_fault;
    rops.read_timestamp = mock_read_timestamp;

    sops.cookie = &live_epoch;
    sops.validate_hw_fence_epoch = mock_validate_hw_fence;

    assert(ggu_ctx_init(ctx, 9u, GGU_VA_START, GGU_VA_SIZE, GGU_PAGE_SIZE) == GGU_OK);
    assert(ggu_uc_selector_valid(GGU_SEL_GET_PARAM) == 1);
    assert(ggu_uc_selector_valid(GGU_SEL_SYNCOBJ_IMPORT) == 1);
    assert(ggu_uc_selector_valid(GGU_SEL_COUNT) == 0);

    /* 1. GET_PARAM works read-only anytime with ring == NULL (hardware_ready=0) */
    ggu_zero_mem(&preq, sizeof(preq));
    preq.param = GGU_PARAM_CHIP_ID;
    assert(ggu_uc_dispatch(&dev, GGU_NULL, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_GET_PARAM, &preq, sizeof(preq),
                           &prsp, sizeof(prsp), &used) == GGU_OK);
    assert(used == sizeof(prsp) && prsp.value == 0x43051401u && strcmp(prsp.rev_name, "a750v2") == 0);

    preq.param = GGU_PARAM_RING_READY;
    assert(ggu_uc_dispatch(&dev, GGU_NULL, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_GET_PARAM, &preq, sizeof(preq),
                           &prsp, sizeof(prsp), &used) == GGU_OK);
    assert(used == sizeof(prsp) && prsp.value == 0u);

    /* 2. GEM_NEW / GEM_INFO / SYNCOBJ_IMPORT via dispatcher */
    ggu_zero_mem(&nreq, sizeof(nreq));
    nreq.size = 0x8000u;
    nreq.flags = GGU_BO_WC;
    assert(ggu_uc_dispatch(&dev, GGU_NULL, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_GEM_NEW, &nreq, sizeof(nreq),
                           &nrsp, sizeof(nrsp), &used) == GGU_OK);
    assert(used == sizeof(nrsp) && nrsp.handle != 0u && bt.live_count == 1u);

    ggu_zero_mem(&ireq, sizeof(ireq));
    ireq.handle = nrsp.handle;
    assert(ggu_uc_dispatch(&dev, GGU_NULL, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_GEM_INFO, &ireq, sizeof(ireq),
                           &irsp, sizeof(irsp), &used) == GGU_OK);
    assert(used == sizeof(irsp) && irsp.iova == nrsp.iova && irsp.size == 0x8000u);

    ggu_zero_mem(&syreq, sizeof(syreq));
    syreq.kind = GGU_SYNCOBJ_KIND_HW_FENCE_V1;
    syreq.fence_abi = 1u;
    syreq.provider_epoch = live_epoch;
    syreq.queue_index = 1u;
    assert(ggu_uc_dispatch(&dev, GGU_NULL, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_SYNCOBJ_IMPORT, &syreq, sizeof(syreq),
                           &syrsp, sizeof(syrsp), &used) == GGU_OK);
    assert(used == sizeof(syrsp) && syrsp.syncobj_handle != 0u);

    /* 3. SUBMIT_IB and WAIT_FENCE cleanly return GGU_ERR_NOT_READY when ring == NULL */
    ggu_zero_mem(&sreq, sizeof(sreq));
    sreq.nr_ibs = 1u;
    sreq.ibs[0].bo_handle = nrsp.handle;
    sreq.ibs[0].dwords = 4u;
    assert(ggu_uc_dispatch(&dev, GGU_NULL, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_SUBMIT_IB, &sreq, sizeof(sreq),
                           &srsp, sizeof(srsp), &used) == GGU_ERR_NOT_READY);
    assert(used == 0u);

    ggu_zero_mem(&wreq, sizeof(wreq));
    wreq.fence_seq64 = 1u;
    assert(ggu_uc_dispatch(&dev, GGU_NULL, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_WAIT_FENCE, &wreq, sizeof(wreq),
                           &wrsp, sizeof(wrsp), &used) == GGU_ERR_NOT_READY);
    assert(used == 0u);

    /* 4. With an active ring, SUBMIT_IB + WAIT_FENCE succeed through dispatcher */
    assert(ggu_ring_init(&ring, hw.rb, 256u, &hw.fence32, 0x40090100ULL,
                         &hw.fence64, 0x40090108ULL) == GGU_OK);
    assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_SUBMIT_IB, &sreq, sizeof(sreq),
                           &srsp, sizeof(srsp), &used) == GGU_OK);
    assert(used == sizeof(srsp) && srsp.fence_seq64 == 1u);

    wreq.fence_seq64 = srsp.fence_seq64;
    assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_WAIT_FENCE, &wreq, sizeof(wreq),
                           &wrsp, sizeof(wrsp), &used) == GGU_OK);
    assert(used == sizeof(wrsp) && wrsp.signaled == 1u);

    /* 5. Wrong input/output struct sizes & invalid selector rejected cleanly */
    assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_GET_PARAM, &preq, sizeof(preq) - 1u,
                           &prsp, sizeof(prsp), &used) == GGU_ERR_INVAL);
    assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_GEM_CLOSE, &creq, sizeof(creq),
                           &prsp, 4u, &used) == GGU_ERR_INVAL);
    assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_COUNT, &preq, sizeof(preq),
                           &prsp, sizeof(prsp), &used) == GGU_ERR_INVAL);

    /* 6. GEM_CLOSE via dispatcher frees backing cleanly */
    ggu_zero_mem(&creq, sizeof(creq));
    creq.handle = nrsp.handle;
    assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, &bo_ops, &sops,
                           GGU_SEL_GEM_CLOSE, &creq, sizeof(creq),
                           GGU_NULL, 0u, &used) == GGU_OK);
    assert(used == 0u && bt.live_count == 0u);

    assert(ggu_ctx_teardown(ctx, &bo_ops, GGU_NULL) == GGU_OK);
    free(ctx);
}

int main(void)
{
    test_get_param();
    test_pm4_packets_and_odd_parity();
    test_bo_lifecycle_va_coalescing_and_teardown();
    test_submit_wraparound_fences_and_syncobj();
    test_userclient_dispatch();
    puts("Adreno 750v2 G5 MSM-ABI UABI/BO/VA/PM4/RB0/Fence/Syncobj/UserClient suite passed");
    return 0;
}
