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
    uint32_t p010_s_1080 = givp_hevc_raw_p010_stride(1920u);
    uint32_t p010_b_1080 = givp_hevc_raw_p010_bytes(1920u, 1080u);
    uint32_t p010_s_4k = givp_hevc_raw_p010_stride(3840u);
    uint32_t p010_b_4k = givp_hevc_raw_p010_bytes(3840u, 2160u);
    uint32_t line_320_8 = givp_hevc_line_bytes(320u, 240u, 0u, 4u);
    uint32_t line_320_10 = givp_hevc_line_bytes(320u, 240u, 1u, 4u);
    uint32_t line_1080_10 = givp_hevc_line_bytes(1920u, 1080u, 1u, 4u);
    uint32_t line_4k_10 = givp_hevc_line_bytes(3840u, 2160u, 1u, 4u);

    static const uint8_t syn_idr_radl[] = {
        0x00u, 0x00u, 0x01u, 0x40u, 0x01u, 0x0cu, /* VPS (32) */
        0x00u, 0x00u, 0x01u, 0x42u, 0x01u, 0x01u, /* SPS (33) */
        0x00u, 0x00u, 0x01u, 0x44u, 0x01u, 0xc1u, /* PPS (34) */
        0x00u, 0x00u, 0x01u, 0x26u, 0x01u, 0xafu  /* IDR_W_RADL (19) */
    };
    static const uint8_t syn_no_idr[] = {
        0x00u, 0x00u, 0x00u, 0x01u, 0x40u, 0x01u,
        0x00u, 0x00u, 0x00u, 0x01u, 0x42u, 0x01u,
        0x00u, 0x00u, 0x00u, 0x01u, 0x44u, 0x01u
    };
    static const uint8_t syn_no_sc[] = {
        0x40u, 0x01u, 0x0cu, 0x01u, 0x42u, 0x01u, 0x44u, 0x01u, 0x26u, 0x01u
    };
    static const uint8_t syn_bad_fbit[] = {
        0x00u, 0x00u, 0x00u, 0x01u, 0xc0u, 0x01u, /* forbidden_zero_bit=1 */
        0x00u, 0x00u, 0x00u, 0x01u, 0x42u, 0x01u,
        0x00u, 0x00u, 0x00u, 0x01u, 0x44u, 0x01u,
        0x00u, 0x00u, 0x00u, 0x01u, 0x28u, 0x01u
    };
    static const uint8_t syn_bad_tid[] = {
        0x00u, 0x00u, 0x00u, 0x01u, 0x40u, 0x00u, /* tid_plus1=0 */
        0x00u, 0x00u, 0x00u, 0x01u, 0x42u, 0x01u,
        0x00u, 0x00u, 0x00u, 0x01u, 0x44u, 0x01u,
        0x00u, 0x00u, 0x00u, 0x01u, 0x28u, 0x01u
    };
    static const uint8_t syn_trunc_nal[] = {
        0x00u, 0x00u, 0x01u, 0x40u, 0x01u,
        0x00u, 0x00u, 0x01u, 0x42u, 0x01u,
        0x00u, 0x00u, 0x01u, 0x44u, 0x01u,
        0x00u, 0x00u, 0x01u, 0x28u /* 1-byte NAL */
    };

    /* HFIv2 HEVC codec & 10-bit pixel format constants */
    assert(GIVP_HFI_CODEC_DECODE_HEVC == UINT32_C(3));
    assert(GIVP_HFI_COLOR_FMT_P010 == UINT32_C(3));
    assert(GIVP_HFI_COLOR_FMT_TP10_UBWC == UINT32_C(4));

    /* Embedded 320x240 Annex-B IDR test bitstream & validator */
    assert(sizeof(givp_hfi_dec_hevc_idr_320x240) == GIVP_HFI_DEC_HEVC_IDR_320X240_BYTES);
    assert(GIVP_HFI_DEC_HEVC_IDR_320X240_BYTES == UINT32_C(771));
    assert(givp_hevc_validate_annexb_idr(givp_hfi_dec_hevc_idr_320x240,
                                         GIVP_HFI_DEC_HEVC_IDR_320X240_BYTES) == 1);
    assert(givp_hevc_validate_annexb_idr(syn_idr_radl, (uint32_t)sizeof(syn_idr_radl)) == 1);
    assert(givp_hevc_validate_annexb_idr(NULL, 100u) == 0);
    assert(givp_hevc_validate_annexb_idr(givp_hfi_dec_hevc_idr_320x240, 0u) == 0);
    assert(givp_hevc_validate_annexb_idr(givp_hfi_dec_hevc_idr_320x240, 5u) == 0);
    assert(givp_hevc_validate_annexb_idr(givp_hfi_dec_hevc_idr_320x240, 75u) == 0);
    assert(givp_hevc_validate_annexb_idr(syn_no_idr, (uint32_t)sizeof(syn_no_idr)) == 0);
    assert(givp_hevc_validate_annexb_idr(syn_no_sc, (uint32_t)sizeof(syn_no_sc)) == 0);
    assert(givp_hevc_validate_annexb_idr(syn_bad_fbit, (uint32_t)sizeof(syn_bad_fbit)) == 0);
    assert(givp_hevc_validate_annexb_idr(syn_bad_tid, (uint32_t)sizeof(syn_bad_tid)) == 0);
    assert(givp_hevc_validate_annexb_idr(syn_trunc_nal, (uint32_t)sizeof(syn_trunc_nal)) == 0);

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

    /* LINE buffers matching upstream hfi_buffer_line_h265d */
    assert(line_320_8 == UINT32_C(474624));
    assert(givp_hevc_line_bytes(320u, 240u, 0u, 0u) == line_320_8);
    assert(line_320_10 == UINT32_C(510976));
    assert(line_1080_10 == UINT32_C(2919424));
    assert(line_4k_10 == UINT32_C(5956096));
    assert((line_320_8 & 255u) == 0u);
    assert((line_1080_10 & 255u) == 0u);
    assert((line_4k_10 & 255u) == 0u);
    assert(line_4k_10 > line_1080_10 && line_1080_10 > line_320_10 && line_320_10 > line_320_8);

    /* P010 stride & plane sizing:
     * 320  -> ALIGN(320,128)=384  -> *2=768  -> stride=768;  scan_y=256,  scan_uv=128  -> Y=196608,   UV=98304   -> 294912
     * 1920 -> ALIGN(1920,128)=1920 -> *2=3840 -> stride=3840; scan_y=1088, scan_uv=544  -> Y=4177920,  UV=2088960 -> 6266880
     * 3840 -> ALIGN(3840,128)=3840 -> *2=7680 -> stride=7680; scan_y=2176, scan_uv=1088 -> Y=16711680, UV=8355840 -> 25067520 */
    assert(p010_s_320 == UINT32_C(768));
    assert(p010_b_320 == UINT32_C(294912));
    assert(p010_s_1080 == UINT32_C(3840));
    assert(p010_b_1080 == UINT32_C(6266880));
    assert(p010_s_4k == UINT32_C(7680));
    assert(p010_b_4k == UINT32_C(25067520));

    printf("ios16_iris_vpu_hevc: ALL PASS (bs=%u persist=%u comv320=%u bin320=%u line320=%u line4k=%u p010_4k=%u)\n",
           GIVP_HFI_DEC_HEVC_IDR_320X240_BYTES, persist0, comv_320, bin_320,
           line_320_8, line_4k_10, p010_b_4k);
    return 0;
}
