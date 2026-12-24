/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Unit tests for ios16/media/giulia_iris_vpu_hevc.h (SM8650 Iris v3.3 HEVC/P010).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "giulia_iris_vpu_hevc.h"

int main(void)
{
    uint32_t persist0 = givp_hevc_persist_bytes(0u);
    uint32_t persist1 = givp_hevc_persist_bytes(1u);
    uint32_t comv_320 = givp_hevc_comv_bytes(320u, 240u, 4u);
    uint32_t comv_4k = givp_hevc_comv_bytes(3840u, 2160u, 16u);
    uint32_t bin_320 = givp_hevc_bin_bytes(320u, 240u, 4u);
    uint32_t bin_4k = givp_hevc_bin_bytes(3840u, 2160u, 4u);
    uint32_t nc_320 = givp_hevc_non_comv_bytes(320u, 240u);
    uint32_t nc_4k = givp_hevc_non_comv_bytes(3840u, 2160u);
    uint32_t p010_s_320 = givp_hevc_raw_p010_stride(320u);
    uint32_t p010_b_320 = givp_hevc_raw_p010_bytes(320u, 240u);
    uint32_t p010_s_4k = givp_hevc_raw_p010_stride(3840u);
    uint32_t p010_b_4k = givp_hevc_raw_p010_bytes(3840u, 2160u);

    /* Exact upstream hfi_buffer_persist_h265d(0) = ALIGN(102400 + 147456 + 16388 + 131072, 256) = 397568 */
    assert(persist0 == UINT32_C(397568));
    assert(persist1 == persist0 + UINT32_C(32 * 41984));

    /* Exact upstream hfi_buffer_comv_h265d(320, 240, 4): (20*15)<<8 = 76800 -> aligned 512 = 76800; *4 + 512 = 307712 */
    assert(comv_320 == UINT32_C(307712));
    assert(comv_4k > comv_320);

    /* BIN buffers aligned to 256*4 = 1024 */
    assert(bin_320 > UINT32_C(500000));
    assert((bin_320 & 255u) == 0u);
    assert(bin_4k > UINT32_C(40000000));
    assert((bin_4k & 255u) == 0u);

    /* NON_COMV buffers aligned to 256 */
    assert(nc_320 > UINT32_C(100000));
    assert((nc_320 & 255u) == 0u);
    assert(nc_4k > nc_320);
    assert((nc_4k & 255u) == 0u);

    /* P010 stride & plane sizing:
     * 320 -> ALIGN(320,128)=384 -> *2=768 -> ALIGN(768,256)=768; scan_y=256, scan_uv=128 -> Y=196608, UV=98304 -> 294912
     * 3840 -> ALIGN(3840,128)=3840 -> *2=7680 -> ALIGN(7680,256)=7680; scan_y=2176, scan_uv=1088 -> Y=16711680, UV=8355840 -> 25067520 */
    assert(p010_s_320 == UINT32_C(768));
    assert(p010_b_320 == UINT32_C(294912));
    assert(p010_s_4k == UINT32_C(7680));
    assert(p010_b_4k == UINT32_C(25067520));

    printf("ios16_iris_vpu_hevc: ALL PASS (persist=%u comv320=%u bin320=%u p010_4k=%u)\n",
           persist0, comv_320, bin_320, p010_b_4k);
    return 0;
}
