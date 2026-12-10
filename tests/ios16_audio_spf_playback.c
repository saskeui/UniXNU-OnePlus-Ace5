/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11/C++14 ASan+UBSan verification for SM8650 Ace 5 AudioReach SPF/GPR
 * PCM playback graph builder, pure-integer -24 dBFS 48 kHz 440 Hz tone
 * generator, and Dual SIA9177 (0x6c/0x6d, id=0x5890) safe enable & teardown.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ios16/audio/giulia_audio_graph.h"
#include "../ios16/audio/giulia_audio_sia9177.h"
#include "../ios16/audio/giulia_audio_transport.h"
#include "../ios16/audio/giulia_audio_spf_playback.h"

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void make_basic_rsp(uint8_t out[GSPF_PKT_BASIC_RSP_BYTES],
    uint32_t dst_port, uint32_t token, uint32_t cmd_opcode, uint32_t status)
{
    memset(out, 0, GSPF_PKT_BASIC_RSP_BYTES);
    gspf_put32(out + 0u, (GSPF_PKT_BASIC_RSP_BYTES << 8) | (GSPF_GPR_HDR_WORDS << 4));
    out[4] = (uint8_t)GSPF_DOMAIN_APPS;
    out[5] = (uint8_t)GSPF_DOMAIN_ADSP;
    gspf_put32(out + 8u, GSPF_APM_PORT);
    gspf_put32(out + 12u, dst_port);
    gspf_put32(out + 16u, token);
    gspf_put32(out + 20u, GSPF_OP_BASIC_RSP);
    gspf_put32(out + 24u, cmd_opcode);
    gspf_put32(out + 28u, status);
}

static void make_wr_done_v2_rsp(uint8_t out[GSPF_PKT_WR_DONE_V2_BYTES],
    uint32_t shmem_inst, uint32_t dst_port, uint32_t token,
    uint64_t buf_pa, uint32_t handle, uint32_t status)
{
    memset(out, 0, GSPF_PKT_WR_DONE_V2_BYTES);
    gspf_put32(out + 0u, (GSPF_PKT_WR_DONE_V2_BYTES << 8) | (GSPF_GPR_HDR_WORDS << 4));
    out[4] = (uint8_t)GSPF_DOMAIN_APPS;
    out[5] = (uint8_t)GSPF_DOMAIN_ADSP;
    gspf_put32(out + 8u, shmem_inst);
    gspf_put32(out + 12u, dst_port);
    gspf_put32(out + 16u, token);
    gspf_put32(out + 20u, GSPF_OP_RSP_WR_SHMEM_DONE_V2);
    gspf_put32(out + 24u, (uint32_t)(buf_pa & 0xffffffffULL));
    gspf_put32(out + 28u, (uint32_t)(buf_pa >> 32));
    gspf_put32(out + 32u, handle);
    gspf_put32(out + 36u, status);
}

static void test_cross_header_invariants(void)
{
    /* Verify exact agreement with existing repo audio headers. */
    assert(GSPF_OP_GRAPH_OPEN == GAG_OPEN);
    assert(GSPF_OP_GRAPH_PREPARE == GAG_PREPARE);
    assert(GSPF_OP_GRAPH_START == GAG_START);
    assert(GSPF_OP_GRAPH_STOP == GAG_STOP);
    assert(GSPF_OP_GRAPH_CLOSE == GAG_CLOSE);
    assert(GSPF_OP_SET_CFG == GAG_SET_CFG);
    assert(GSPF_OP_BASIC_RSP == GAG_BASIC_RSP);
    assert(GSPF_OP_GET_SPF_STATE == GAT_SPF_GET);
    assert(GSPF_OP_RSP_SPF_STATE == GAT_SPF_RESPONSE);
    assert(GSPF_MAX_PACKET_BYTES == GAT_PACKET_MAX);

    assert(GSPF_AMP_ADDR_LEFT == GSIA9177_ADDR_LEFT);
    assert(GSPF_AMP_ADDR_RIGHT == GSIA9177_ADDR_RIGHT);
    assert(GSPF_AMP_GPIO_RST_LEFT == GSIA9177_GPIO_RST_LEFT);
    assert(GSPF_AMP_GPIO_RST_RIGHT == GSIA9177_GPIO_RST_RIGHT);
    assert(GSPF_AMP_REG_BOOST_VOLT == GSIA9177_REG_BOOST_VOLT);
    assert(GSPF_AMP_REG_CHIP_ID == GSIA9177_REG_CHIP_ID);
    assert(GSPF_AMP_REG_INT_STAT == GSIA9177_REG_INT_STAT);
    assert(GSPF_AMP_REG_INT_WC == GSIA9177_REG_INT_WC);
    assert(GSPF_AMP_REG_INT_REG == GSIA9177_REG_INT_REG);
    assert(GSPF_AMP_ID_REVB_MIN == 0x5890u); /* live Wave 7B Ace 5 silicon */
    assert(GSPF_TONE_SAFE_MAX_PEAK == gsia9177_volume_q15(30u)); /* -24 dBFS */
}

static void test_gpr_packet_builders(void)
{
    struct gspf_graph_ids ids;
    struct gspf_media_cfg media;
    uint8_t pkt[1024];
    size_t len = 0u;

    gspf_default_ids(&ids);
    gspf_default_media(&media);

    /* 1. APM_CMD_GRAPH_OPEN (520 B = 40B prefix + 480B 5-section payload). */
    assert(gspf_build_graph_open(pkt, GSPF_PKT_OPEN_BYTES - 1u, &ids, 0x2010u, 1u, &len) == GSPF_EBUF);
    assert(gspf_build_graph_open(pkt, sizeof(pkt), &ids, 0x2000u, 1u, &len) == GSPF_EINVAL);
    assert(gspf_build_graph_open(pkt, sizeof(pkt), &ids, 0x2010u, 0u, &len) == GSPF_EINVAL);
    assert(gspf_build_graph_open(pkt, sizeof(pkt), &ids, 0x2010u, 100u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_OPEN_BYTES);
    assert(rd_le32(pkt + 0u) == ((GSPF_PKT_OPEN_BYTES << 8) | (6u << 4)));
    assert(pkt[4] == GSPF_DOMAIN_ADSP && pkt[5] == GSPF_DOMAIN_APPS);
    assert(rd_le32(pkt + 8u) == 0x2010u && rd_le32(pkt + 12u) == GSPF_APM_PORT);
    assert(rd_le32(pkt + 16u) == 100u && rd_le32(pkt + 20u) == GSPF_OP_GRAPH_OPEN);
    assert(rd_le32(pkt + 36u) == GSPF_PKT_OPEN_BYTES - GSPF_APM_PREFIX_BYTES);
    /* Independent cross-check using existing giulia_audio_graph.h parameter validator! */
    assert(gag_parameters(pkt + GSPF_APM_PREFIX_BYTES,
                          len - GSPF_APM_PREFIX_BYTES, GAG_MAX_PAYLOAD) == GAG_OK);
    /* Verify exact section PIDs, APM_CONTAINER_TYPE_ID_GC, & Ace 5 module topology. */
    assert(rd_le32(pkt + 40u + 4u) == GSPF_PID_SUB_GRAPH_CFG);
    assert(rd_le32(pkt + 40u + 112u + 4u) == GSPF_PID_CONTAINER_CFG);
    assert(rd_le32(pkt + 40u + 112u + 20u + 20u) == GSPF_CONT_TYPE_GC);
    assert(rd_le32(pkt + 40u + 112u + 20u + 60u + 20u) == GSPF_CONT_TYPE_GC);
    assert(rd_le32(pkt + 40u + 256u + 4u) == GSPF_PID_MODULE_LIST);
    assert(rd_le32(pkt + 40u + 256u + 32u) == GSPF_MOD_WR_SHMEM_EP);
    assert(rd_le32(pkt + 40u + 256u + 40u) == GSPF_MOD_PCM_CONVERTER);
    assert(rd_le32(pkt + 40u + 256u + 60u) == GSPF_MOD_I2S_SINK);
    assert(rd_le32(pkt + 40u + 328u + 4u) == GSPF_PID_MODULE_PROP);
    assert(rd_le32(pkt + 40u + 424u + 4u) == GSPF_PID_MODULE_CONN);
    assert(rd_le32(pkt + 40u + 424u + 20u) == ids.shmem_inst_id);
    assert(rd_le32(pkt + 40u + 424u + 28u) == ids.pcm_cnv_inst_id);
    assert(rd_le32(pkt + 40u + 424u + 36u) == ids.pcm_cnv_inst_id);
    assert(rd_le32(pkt + 40u + 424u + 44u) == ids.i2s_sink_inst_id);

    /* 2. APM_CMD_SET_CFG (176 B) for PCM_CONVERTER + Secondary MI2S I2S_SINK. */
    assert(gspf_build_media_set_cfg(pkt, sizeof(pkt), &ids, &media, 0x2010u, 101u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_SET_CFG_BYTES);
    assert(rd_le32(pkt + 20u) == GSPF_OP_SET_CFG);
    assert(gag_parameters(pkt + GSPF_APM_PREFIX_BYTES,
                          len - GSPF_APM_PREFIX_BYTES, GAG_MAX_PAYLOAD) == GAG_OK);
    /* Verify PCM_CONVERTER outputs PCM_DEINTERLEAVED_UNPACKED (required by I2S_SINK). */
    assert(rd_le16(pkt + 40u + 38u) == GSPF_PCM_DEINTERLEAVED_UNPACKED);
    /* Verify Secondary MI2S interface params (LPAIF=0, SECONDARY=1, SD0=1, WS_INTERNAL=1). */
    assert(rd_le32(pkt + 40u + 48u + 0u) == ids.i2s_sink_inst_id);
    assert(rd_le32(pkt + 40u + 48u + 4u) == GSPF_PID_I2S_INTF_CFG);
    assert(rd_le32(pkt + 40u + 48u + 16u) == GSPF_LPAIF_TYPE_LPAIF);
    assert(rd_le32(pkt + 40u + 48u + 20u) == GSPF_I2S_INTF_SECONDARY);
    assert(rd_le16(pkt + 40u + 48u + 24u) == GSPF_I2S_SD0);
    assert(rd_le16(pkt + 40u + 48u + 26u) == GSPF_I2S_WS_SRC_INTERNAL);
    assert(rd_le32(pkt + 40u + 80u + 4u) == GSPF_PID_HW_EP_MF_CFG);
    assert(rd_le32(pkt + 40u + 80u + 16u) == 48000u);
    assert(rd_le16(pkt + 40u + 80u + 20u) == 32u);
    assert(rd_le16(pkt + 40u + 80u + 22u) == 2u);

    /* Reject non-Ace-5 DAI (e.g. Primary MI2S = 0). */
    media.i2s_intf_idx = 0u;
    assert(gspf_build_media_set_cfg(pkt, sizeof(pkt), &ids, &media, 0x2010u, 102u, &len) == GSPF_EINVAL);
    gspf_default_media(&media);

    /* 3. DATA_CMD_WR_SH_MEM_EP_MEDIA_FORMAT (56 B, direct to SH_MEM_EP). */
    assert(gspf_build_shmem_media_fmt(pkt, sizeof(pkt), ids.shmem_inst_id, &media, 0x2010u, 103u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_SHMEM_MF_BYTES);
    assert(rd_le32(pkt + 12u) == ids.shmem_inst_id);
    assert(rd_le32(pkt + 20u) == GSPF_OP_WR_SHMEM_MEDIA_FMT);
    assert(rd_le32(pkt + 24u + 4u) == GSPF_MEDIA_FMT_PCM);
    assert(rd_le32(pkt + 24u + 12u) == 48000u);
    assert(rd_le16(pkt + 24u + 16u) == 16u);
    assert(pkt[24u + 18u] == GSPF_PCM_LSB_ALIGNED);
    assert(pkt[24u + 19u] == GSPF_PCM_INTERLEAVED);
    assert(pkt[24u + 28u] == GSPF_PCM_CH_FL && pkt[24u + 29u] == GSPF_PCM_CH_FR);

    /* 4. APM_CMD_SHARED_MEM_MAP/UNMAP_REGIONS (44 B / 28 B) + alignment checks. */
    assert(gspf_build_shmem_map(pkt, sizeof(pkt), 0x8c000100ULL, 4096u, 1u, 0x2010u, 104u, &len) == GSPF_EINVAL);
    assert(gspf_build_shmem_map(pkt, sizeof(pkt), 0x8c000000ULL, 4000u, 1u, 0x2010u, 104u, &len) == GSPF_EINVAL);
    assert(gspf_build_shmem_map(pkt, sizeof(pkt), 0x000000018c400000ULL, 16384u, 1u, 0x2010u, 104u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_SHMEM_MAP_BYTES);
    assert(rd_le32(pkt + 20u) == GSPF_OP_SHMEM_MAP);
    assert(rd_le16(pkt + 24u) == GSPF_MEM_POOL_SHMEM8_4K && rd_le16(pkt + 26u) == 1u);
    assert(rd_le32(pkt + 28u) == GSPF_MEM_FLAG_UNCACHED);
    assert(rd_le32(pkt + 32u) == 0x8c400000u && rd_le32(pkt + 36u) == 1u && rd_le32(pkt + 40u) == 16384u);

    assert(gspf_build_shmem_unmap(pkt, sizeof(pkt), 0x40001234u, 0x2010u, 105u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_SHMEM_UNMAP_BYTES && rd_le32(pkt + 24u) == 0x40001234u);

    /* 5. PREPARE / START / STOP / CLOSE (72 B each). */
    assert(gspf_build_graph_prepare(pkt, sizeof(pkt), &ids, 0x2010u, 106u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_GRAPH_MGMT_BYTES && rd_le32(pkt + 20u) == GSPF_OP_GRAPH_PREPARE);
    assert(gag_parameters(pkt + GSPF_APM_PREFIX_BYTES, len - GSPF_APM_PREFIX_BYTES, GAG_MAX_PAYLOAD) == GAG_OK);

    assert(gspf_build_graph_start(pkt, sizeof(pkt), &ids, 0x2010u, 107u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_GRAPH_MGMT_BYTES && rd_le32(pkt + 20u) == GSPF_OP_GRAPH_START);

    assert(gspf_build_graph_stop(pkt, sizeof(pkt), &ids, 0x2010u, 108u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_GRAPH_MGMT_BYTES && rd_le32(pkt + 20u) == GSPF_OP_GRAPH_STOP);

    assert(gspf_build_graph_close(pkt, sizeof(pkt), &ids, 0x2010u, 109u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_GRAPH_MGMT_BYTES && rd_le32(pkt + 20u) == GSPF_OP_GRAPH_CLOSE);

    /* 6. DATA_CMD_WR_SH_MEM_EP_DATA_BUFFER_V2 (68 B, direct to SH_MEM_EP). */
    assert(gspf_build_wr_data_buffer_v2(pkt, sizeof(pkt), ids.shmem_inst_id,
                                        0x000000018c400000ULL, 0x40001234u, 3842u,
                                        1000ULL, GSPF_WR_FLAG_TS_VALID,
                                        0x2010u, 110u, &len) == GSPF_EINVAL); /* not 4B aligned */
    assert(gspf_build_wr_data_buffer_v2(pkt, sizeof(pkt), ids.shmem_inst_id,
                                        0x000000018c400000ULL, 0x40001234u, 3840u,
                                        0x0000000200001234ULL, GSPF_WR_FLAG_TS_VALID,
                                        0x2010u, 110u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_WR_BUF_V2_BYTES);
    assert(rd_le32(pkt + 0u) == ((GSPF_PKT_WR_BUF_V2_BYTES << 8) | (6u << 4)));
    assert(rd_le32(pkt + 12u) == ids.shmem_inst_id);
    assert(rd_le32(pkt + 20u) == GSPF_OP_WR_SHMEM_BUF_V2);
    assert(rd_le32(pkt + 24u) == 0x8c400000u && rd_le32(pkt + 28u) == 1u);
    assert(rd_le32(pkt + 32u) == 0x40001234u && rd_le32(pkt + 36u) == 3840u);
    assert(rd_le32(pkt + 40u) == 0x00001234u && rd_le32(pkt + 44u) == 2u);
    assert(rd_le32(pkt + 48u) == GSPF_WR_FLAG_TS_VALID);
    assert(rd_le32(pkt + 52u) == 0u && rd_le32(pkt + 64u) == 0u);

    /* 7. PRM_CMD_REQUEST_HW_RSC (76 B) & PRM_CMD_RELEASE_HW_RSC (64 B) for Secondary MI2S IBIT. */
    assert(gspf_build_prm_clk_req(pkt, GSPF_PKT_PRM_CLK_REQ_BYTES - 1u,
                                  GSPF_CLK_ID_SEC_MI2S_IBIT, GSPF_SEC_MI2S_IBIT_3P072M,
                                  GSPF_CLK_ATTR_COUPLE_NO, GSPF_CLK_ROOT_DEFAULT,
                                  0x2010u, 111u, &len) == GSPF_EBUF);
    assert(gspf_build_prm_clk_req(pkt, sizeof(pkt),
                                  GSPF_CLK_ID_SEC_MI2S_IBIT, GSPF_SEC_MI2S_IBIT_3P072M,
                                  GSPF_CLK_ATTR_COUPLE_NO, GSPF_CLK_ROOT_DEFAULT,
                                  0x2010u, 111u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_PRM_CLK_REQ_BYTES);
    assert(rd_le32(pkt + 12u) == GSPF_PRM_PORT && rd_le32(pkt + 20u) == GSPF_OP_PRM_REQ_HW_RSC);
    assert(rd_le32(pkt + 36u) == 36u && rd_le32(pkt + 40u) == GSPF_PRM_PORT);
    assert(rd_le32(pkt + 44u) == GSPF_PID_PRM_AUDIO_HW_CLK && rd_le32(pkt + 48u) == 20u);
    assert(rd_le32(pkt + 56u) == 1u && rd_le32(pkt + 60u) == GSPF_CLK_ID_SEC_MI2S_IBIT);
    assert(rd_le32(pkt + 64u) == GSPF_SEC_MI2S_IBIT_3P072M && rd_le32(pkt + 68u) == GSPF_CLK_ATTR_COUPLE_NO);
    assert(rd_le32(pkt + 72u) == GSPF_CLK_ROOT_DEFAULT);

    assert(gspf_build_prm_clk_rel(pkt, sizeof(pkt), GSPF_CLK_ID_SEC_MI2S_IBIT,
                                  0x2010u, 112u, &len) == GSPF_OK);
    assert(len == GSPF_PKT_PRM_CLK_REL_BYTES);
    assert(rd_le32(pkt + 12u) == GSPF_PRM_PORT && rd_le32(pkt + 20u) == GSPF_OP_PRM_REL_HW_RSC);
    assert(rd_le32(pkt + 36u) == 24u && rd_le32(pkt + 48u) == 8u);
    assert(rd_le32(pkt + 56u) == 1u && rd_le32(pkt + 60u) == GSPF_CLK_ID_SEC_MI2S_IBIT);

    /* 8. Extended GPR header (hs=28B), non-zero client_data/reserved, src_port=0, token=0,
     *    GPR_IBASIC_EVT_ACCEPTED, and PRM response parsing (success + BASIC_RSP error). */
    {
        uint8_t ext[40];
        uint32_t st = 0xffffffffu;
        memset(ext, 0, sizeof(ext));
        /* 28B extended header (7 words) + 8B basic_rsp = 36B total, client_data=0x5, reserved=0x2. */
        gspf_put32(ext + 0u, (36u << 8) | (7u << 4));
        ext[4] = (uint8_t)GSPF_DOMAIN_APPS;
        ext[5] = (uint8_t)GSPF_DOMAIN_ADSP;
        ext[6] = 0x05u;
        ext[7] = 0x02u;
        gspf_put32(ext + 8u, 0u); /* src_port=0 tolerated on BASIC_RSP */
        gspf_put32(ext + 12u, 0x2010u);
        gspf_put32(ext + 16u, 0u); /* token=0 tolerated on BASIC_RSP */
        gspf_put32(ext + 20u, GSPF_OP_BASIC_RSP);
        gspf_put32(ext + 24u, 0xdeadbeefu); /* 4B optional GPR header extension */
        gspf_put32(ext + 28u, GSPF_OP_GRAPH_OPEN);
        gspf_put32(ext + 32u, 0u);
        assert(gspf_parse_basic_rsp(ext, 36u, GSPF_APM_PORT, 0x2010u, 100u, GSPF_OP_GRAPH_OPEN, &st) == GSPF_OK && st == 0u);
        /* Non-zero wrong token MUST still be rejected! */
        gspf_put32(ext + 16u, 777u);
        assert(gspf_parse_basic_rsp(ext, 36u, GSPF_APM_PORT, 0x2010u, 100u, GSPF_OP_GRAPH_OPEN, &st) == GSPF_EINVAL);

        /* GPR_IBASIC_EVT_ACCEPTED (0x02001006). */
        memset(ext, 0, sizeof(ext));
        gspf_put32(ext + 0u, (28u << 8) | (6u << 4));
        ext[4] = (uint8_t)GSPF_DOMAIN_APPS;
        ext[5] = (uint8_t)GSPF_DOMAIN_ADSP;
        gspf_put32(ext + 8u, GSPF_APM_PORT);
        gspf_put32(ext + 12u, 0x2010u);
        gspf_put32(ext + 16u, 100u);
        gspf_put32(ext + 20u, GSPF_OP_BASIC_EVT_ACCEPTED);
        gspf_put32(ext + 24u, GSPF_OP_GRAPH_OPEN);
        assert(gspf_parse_basic_evt_accepted(ext, 28u, GSPF_APM_PORT, 0x2010u, 100u, GSPF_OP_GRAPH_OPEN) == GSPF_OK);

        /* PRM_CMD_RSP_REQUEST_HW_RSC (0x02001002) success & remote error + BASIC_RSP fallback. */
        memset(ext, 0, sizeof(ext));
        gspf_put32(ext + 0u, (32u << 8) | (6u << 4));
        ext[4] = (uint8_t)GSPF_DOMAIN_APPS;
        ext[5] = (uint8_t)GSPF_DOMAIN_ADSP;
        ext[6] = 0x03u;
        gspf_put32(ext + 8u, GSPF_PRM_PORT);
        gspf_put32(ext + 12u, 0x2010u);
        gspf_put32(ext + 16u, 111u);
        gspf_put32(ext + 20u, GSPF_OP_PRM_RSP_REQ_HW_RSC);
        gspf_put32(ext + 24u, GSPF_PID_PRM_AUDIO_HW_CLK);
        gspf_put32(ext + 28u, 0u);
        assert(gspf_parse_prm_rsp(ext, 32u, 0x2010u, 111u, GSPF_OP_PRM_REQ_HW_RSC,
                                  GSPF_OP_PRM_RSP_REQ_HW_RSC, GSPF_PID_PRM_AUDIO_HW_CLK, &st) == GSPF_OK && st == 0u);
        gspf_put32(ext + 28u, 9u);
        assert(gspf_parse_prm_rsp(ext, 32u, 0x2010u, 111u, GSPF_OP_PRM_REQ_HW_RSC,
                                  GSPF_OP_PRM_RSP_REQ_HW_RSC, GSPF_PID_PRM_AUDIO_HW_CLK, &st) == GSPF_EREMOTE && st == 9u);
        gspf_put32(ext + 20u, GSPF_OP_BASIC_RSP);
        gspf_put32(ext + 24u, GSPF_OP_PRM_REQ_HW_RSC);
        gspf_put32(ext + 28u, 4u);
        assert(gspf_parse_prm_rsp(ext, 32u, 0x2010u, 111u, GSPF_OP_PRM_REQ_HW_RSC,
                                  GSPF_OP_PRM_RSP_REQ_HW_RSC, GSPF_PID_PRM_AUDIO_HW_CLK, &st) == GSPF_EREMOTE && st == 4u);
    }
}

static void test_graph_lifecycle_fsm(void)
{
    struct gspf_playback_fsm fsm;
    uint8_t pkt[1024];
    uint8_t rsp[GSPF_PKT_BASIC_RSP_BYTES];
    uint8_t done_rsp[GSPF_PKT_WR_DONE_V2_BYTES];
    size_t len = 0u;
    uint32_t data_tokens[4];
    unsigned i;

    assert(gspf_fsm_init(&fsm, NULL, NULL, 0x2018u, 10u) == GSPF_OK);
    assert(fsm.state == GSPF_ST_CLOSED);

    /* Out-of-order commands rejected before OPEN. */
    assert(gspf_fsm_begin_config(&fsm, pkt, sizeof(pkt), &len) == GSPF_ESTATE);
    assert(gspf_fsm_begin_prepare(&fsm, pkt, sizeof(pkt), &len) == GSPF_ESTATE);
    assert(gspf_fsm_begin_start(&fsm, pkt, sizeof(pkt), &len) == GSPF_ESTATE);
    assert(gspf_fsm_begin_close(&fsm, pkt, sizeof(pkt), &len) == GSPF_ESTATE);

    /* OPEN -> ACK */
    assert(gspf_fsm_begin_open(&fsm, pkt, sizeof(pkt), &len) == GSPF_OK);
    assert(fsm.state == GSPF_ST_OPENING && fsm.pending_token == 10u);
    /* Wrong token ignored cleanly without corrupting FSM. */
    make_basic_rsp(rsp, 0x2018u, 999u, GSPF_OP_GRAPH_OPEN, 0u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_EINVAL);
    assert(fsm.state == GSPF_ST_OPENING && fsm.pending_token == 10u);
    make_basic_rsp(rsp, 0x2018u, 10u, GSPF_OP_GRAPH_OPEN, 0u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_OK);
    assert(fsm.state == GSPF_ST_OPENED);

    /* SET_CFG -> ACK */
    assert(gspf_fsm_begin_config(&fsm, pkt, sizeof(pkt), &len) == GSPF_OK);
    make_basic_rsp(rsp, 0x2018u, 11u, GSPF_OP_SET_CFG, 0u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_OK);
    assert(fsm.state == GSPF_ST_CONFIGURED);

    /* PREPARE -> ACK */
    assert(gspf_fsm_begin_prepare(&fsm, pkt, sizeof(pkt), &len) == GSPF_OK);
    make_basic_rsp(rsp, 0x2018u, 12u, GSPF_OP_GRAPH_PREPARE, 0u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_OK);
    assert(fsm.state == GSPF_ST_PREPARED);

    /* START -> ACK */
    assert(gspf_fsm_begin_start(&fsm, pkt, sizeof(pkt), &len) == GSPF_OK);
    make_basic_rsp(rsp, 0x2018u, 13u, GSPF_OP_GRAPH_START, 0u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_OK);
    assert(fsm.state == GSPF_ST_STARTED);

    /* Data buffer rejected until shared memory is mapped (mem_map_handle != 0). */
    assert(gspf_fsm_submit_buffer_v2(&fsm, 0x8c500000ULL, 1920u, 0ULL, 0u,
                                     pkt, sizeof(pkt), &len, &data_tokens[0]) == GSPF_ESTATE);
    /* Parse SHMEM map response. */
    {
        uint8_t map_rsp[GSPF_PKT_SHMEM_MAP_RSP_BYTES];
        memset(map_rsp, 0, sizeof(map_rsp));
        gspf_put32(map_rsp + 0u, (GSPF_PKT_SHMEM_MAP_RSP_BYTES << 8) | (6u << 4));
        map_rsp[4] = (uint8_t)GSPF_DOMAIN_APPS;
        map_rsp[5] = (uint8_t)GSPF_DOMAIN_ADSP;
        gspf_put32(map_rsp + 8u, GSPF_APM_PORT);
        gspf_put32(map_rsp + 12u, 0x2018u);
        gspf_put32(map_rsp + 16u, 555u);
        gspf_put32(map_rsp + 20u, GSPF_OP_RSP_SHMEM_MAP);
        gspf_put32(map_rsp + 24u, 0x8000beefu);
        assert(gspf_parse_shmem_map_rsp(map_rsp, sizeof(map_rsp), 0x2018u, 555u, &fsm.mem_map_handle) == GSPF_OK);
        assert(fsm.mem_map_handle == 0x8000beefu);
    }

    /* Submit & complete 4 stereo PCM buffers via DATA_CMD_WR_SH_MEM_EP_DATA_BUFFER_V2. */
    for (i = 0u; i < 4u; i++) {
        uint64_t pa = 0x8c500000ULL + (uint64_t)i * 4096ULL;
        assert(gspf_fsm_submit_buffer_v2(&fsm, pa, 1920u, (uint64_t)i * 10000ULL,
                                         GSPF_WR_FLAG_TS_VALID, pkt, sizeof(pkt),
                                         &len, &data_tokens[i]) == GSPF_OK);
        assert(len == GSPF_PKT_WR_BUF_V2_BYTES);
    }
    assert(fsm.bufs_submitted == 4u && fsm.bufs_in_flight == 4u);
    for (i = 0u; i < 4u; i++) {
        uint64_t pa = 0x8c500000ULL + (uint64_t)i * 4096ULL;
        uint64_t done_pa = 0ULL;
        make_wr_done_v2_rsp(done_rsp, fsm.ids.shmem_inst_id, 0x2018u,
                            data_tokens[i], pa, fsm.mem_map_handle, 0u);
        assert(gspf_fsm_on_wr_done_v2(&fsm, done_rsp, sizeof(done_rsp),
                                      data_tokens[i], &done_pa) == GSPF_OK);
        assert(done_pa == pa);
    }
    assert(fsm.bufs_completed == 4u && fsm.bufs_in_flight == 0u);

    /* STOP -> CLOSE -> CLOSED. */
    assert(gspf_fsm_begin_stop(&fsm, pkt, sizeof(pkt), &len) == GSPF_OK);
    make_basic_rsp(rsp, 0x2018u, fsm.pending_token, GSPF_OP_GRAPH_STOP, 0u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_OK);
    assert(fsm.state == GSPF_ST_CONFIGURED);

    assert(gspf_fsm_begin_close(&fsm, pkt, sizeof(pkt), &len) == GSPF_OK);
    make_basic_rsp(rsp, 0x2018u, fsm.pending_token, GSPF_OP_GRAPH_CLOSE, 0u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_OK);
    assert(fsm.state == GSPF_ST_CLOSED && fsm.open_possible == 0u);

    /* Remote failure -> GSPF_ST_FAILED -> clean CLOSE recovery. */
    assert(gspf_fsm_begin_open(&fsm, pkt, sizeof(pkt), &len) == GSPF_OK);
    make_basic_rsp(rsp, 0x2018u, fsm.pending_token, GSPF_OP_GRAPH_OPEN, 5u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_EREMOTE);
    assert(fsm.state == GSPF_ST_FAILED && fsm.remote_status == 5u && fsm.open_possible == 1u);
    assert(gspf_fsm_begin_close(&fsm, pkt, sizeof(pkt), &len) == GSPF_OK);
    make_basic_rsp(rsp, 0x2018u, fsm.pending_token, GSPF_OP_GRAPH_CLOSE, 0u);
    assert(gspf_fsm_on_basic_rsp(&fsm, rsp, sizeof(rsp)) == GSPF_OK);
    assert(fsm.state == GSPF_ST_CLOSED);
}

static void test_safe_integer_tone_generator(void)
{
    struct gspf_tone_gen gen;
    uint8_t pcm[480u * 4u]; /* 10 ms chunk = 480 frames */
    uint32_t total = 4800u; /* 100 ms @ 48 kHz = 44 full cycles of 440 Hz */
    uint32_t rendered = 0u;
    int32_t max_abs = 0;
    int16_t prev_s = 0;
    unsigned zero_crossings = 0u;
    int16_t first_sample = 12345;
    int16_t last_sample = 12345;

    /* Invalid frequency / frames / channel mask rejected. */
    assert(gspf_tone_init(&gen, 99u, 1000u, 4800u, 240u, GSPF_CH_MASK_STEREO) == GSPF_EINVAL);
    assert(gspf_tone_init(&gen, 2001u, 1000u, 4800u, 240u, GSPF_CH_MASK_STEREO) == GSPF_EINVAL);
    assert(gspf_tone_init(&gen, 440u, 1000u, 0u, 240u, GSPF_CH_MASK_STEREO) == GSPF_EINVAL);
    assert(gspf_tone_init(&gen, 440u, 1000u, GSPF_TONE_MAX_FRAMES + 1u, 240u, GSPF_CH_MASK_STEREO) == GSPF_EINVAL);
    assert(gspf_tone_init(&gen, 440u, 1000u, 4800u, 240u, 0u) == GSPF_EINVAL);

    /* Requesting full-scale 32767 MUST hard-clamp to <= 2067 (-24 dBFS)! */
    assert(gspf_tone_init(&gen, GSPF_TONE_DEFAULT_FREQ_HZ, 32767u, total,
                          GSPF_TONE_DEFAULT_FADE_FRAMES, GSPF_CH_MASK_STEREO) == GSPF_OK);
    assert(gen.peak_amp == GSPF_TONE_SAFE_MAX_PEAK);

    while (rendered < total) {
        uint32_t chunk = 0u;
        uint32_t i;
        assert(gspf_tone_render_s16le(&gen, pcm, sizeof(pcm), &chunk) == GSPF_OK);
        assert(chunk == 480u);
        for (i = 0u; i < chunk; i++) {
            int16_t l = (int16_t)rd_le16(pcm + (size_t)i * 4u);
            int16_t r = (int16_t)rd_le16(pcm + (size_t)i * 4u + 2u);
            int32_t al = l < 0 ? -(int32_t)l : (int32_t)l;
            assert(l == r);
            assert(al <= (int32_t)GSPF_TONE_SAFE_MAX_PEAK);
            if (al > max_abs) {
                max_abs = al;
            }
            if (rendered + i == 0u) {
                first_sample = l;
            }
            if (rendered + i == total - 1u) {
                last_sample = l;
            }
            if ((prev_s <= 0 && l > 0) || (prev_s >= 0 && l < 0)) {
                zero_crossings++;
            }
            prev_s = l;
        }
        rendered += chunk;
    }
    /* Past-end render yields 0 frames cleanly. */
    {
        uint32_t extra = 99u;
        assert(gspf_tone_render_s16le(&gen, pcm, sizeof(pcm), &extra) == GSPF_OK && extra == 0u);
    }
    /* Fade-in/out guarantee click-free 0 endpoints; peak reaches ~2067 (-24 dBFS); ~88 crossings = 440 Hz! */
    assert(first_sample == 0 && last_sample == 0);
    assert(max_abs >= 2060 && max_abs <= (int32_t)GSPF_TONE_SAFE_MAX_PEAK);
    assert(zero_crossings >= 86u && zero_crossings <= 90u);

    /* Left-only and Right-only channel routing isolation. */
    {
        uint8_t small[64];
        uint32_t n = 0u, i;
        assert(gspf_tone_init(&gen, 440u, 1000u, 64u, 0u, GSPF_CH_MASK_LEFT) == GSPF_OK);
        assert(gspf_tone_render_s16le(&gen, small, sizeof(small), &n) == GSPF_OK && n == 16u);
        for (i = 0u; i < n; i++) {
            assert(rd_le16(small + (size_t)i * 4u + 2u) == 0u);
        }
        assert(gspf_tone_init(&gen, 440u, 1000u, 64u, 0u, GSPF_CH_MASK_RIGHT) == GSPF_OK);
        assert(gspf_tone_render_s16le(&gen, small, sizeof(small), &n) == GSPF_OK && n == 16u);
        for (i = 0u; i < n; i++) {
            assert(rd_le16(small + (size_t)i * 4u) == 0u);
        }
    }
}

/* Mock Dual SIA9177 (0x6c Left / 0x6d Right, id=0x5890 Rev B) I2C + GPIO harness */
struct mock_dual_amp {
    uint16_t regs[2][256];
    unsigned reset_level[2];
    unsigned reset_calls[2];
    unsigned fail_write_on_ch;   /* 0=none, 1=Left, 2=Right */
    unsigned fail_mute_all;
    unsigned latch_post_fault_ch; /* 0=none, 1=Left, 2=Right */
    uint16_t post_fault_bits;
    unsigned delay_calls;
};

static void mock_amp_init(struct mock_dual_amp *m)
{
    memset(m, 0, sizeof(*m));
    /* Match live Wave 7B Ace 5 silicon: id=0x5890 (Rev B), stat=0x1 (PORI), rst=0. */
    m->regs[0][GSPF_AMP_REG_CHIP_ID] = 0x5890u;
    m->regs[1][GSPF_AMP_REG_CHIP_ID] = 0x5890u;
    m->regs[0][GSPF_AMP_REG_INT_STAT] = GSPF_AMP_FAULT_PORI;
    m->regs[1][GSPF_AMP_REG_INT_STAT] = GSPF_AMP_FAULT_PORI;
}

static unsigned mock_amp_ch(uint8_t addr7)
{
    assert(addr7 == GSPF_AMP_ADDR_LEFT || addr7 == GSPF_AMP_ADDR_RIGHT);
    return addr7 == GSPF_AMP_ADDR_LEFT ? 0u : 1u;
}

static int mock_amp_read(void *cookie, uint8_t addr7, uint8_t reg, uint16_t *val)
{
    struct mock_dual_amp *m = (struct mock_dual_amp *)cookie;
    unsigned ch = mock_amp_ch(addr7);
    *val = m->regs[ch][reg];
    return 0;
}

static int mock_amp_write(void *cookie, uint8_t addr7, uint8_t reg, uint16_t val)
{
    struct mock_dual_amp *m = (struct mock_dual_amp *)cookie;
    unsigned ch = mock_amp_ch(addr7);
    if (m->fail_mute_all && reg == GSPF_AMP_REG_SYS_CTRL && val == 0x0000u) {
        return -1;
    }
    if (m->fail_write_on_ch == ch + 1u && reg == GSPF_AMP_REG_PWR_CFG) {
        return -1;
    }
    if (reg == GSPF_AMP_REG_INT_WC) {
        m->regs[ch][GSPF_AMP_REG_INT_STAT] &= (uint16_t)(~val);
        return 0;
    }
    m->regs[ch][reg] = val;
    if (m->latch_post_fault_ch == ch + 1u && reg == GSPF_AMP_REG_PWR_CFG) {
        m->regs[ch][GSPF_AMP_REG_INT_STAT] |= m->post_fault_bits;
    }
    return 0;
}

static int mock_amp_reset(void *cookie, unsigned ch, unsigned asserted)
{
    struct mock_dual_amp *m = (struct mock_dual_amp *)cookie;
    assert(ch < GSPF_AMP_CHANNELS);
    m->reset_level[ch] = asserted;
    m->reset_calls[ch]++;
    return 0;
}

static int mock_amp_delay(void *cookie, uint32_t us)
{
    struct mock_dual_amp *m = (struct mock_dual_amp *)cookie;
    (void)us;
    m->delay_calls++;
    return 0;
}

static void test_dual_sia9177_safe_enable_and_mandatory_teardown(void)
{
    static const struct gspf_amp_reg_op safe_enable_ops[3] = {
        { 0xffffu, 0x0040u, 0u,   GSPF_AMP_REG_BOOST_VOLT, 0u, { 0u, 0u } },
        { 0xffffu, 0x0001u, 150u, GSPF_AMP_REG_DAI_CFG,    0u, { 0u, 0u } },
        { 0xffffu, 0x0001u, 150u, GSPF_AMP_REG_PWR_CFG,    0u, { 0u, 0u } }
    };
    static const struct gspf_amp_reg_op high_boost_ops[2] = {
        { 0xffffu, 0x0080u, 0u,   GSPF_AMP_REG_BOOST_VOLT, 0u, { 0u, 0u } }, /* 8.0V exceeds 7.0V cap! */
        { 0xffffu, 0x0001u, 150u, GSPF_AMP_REG_PWR_CFG,    0u, { 0u, 0u } }
    };
    static const struct gspf_amp_reg_op soft_mute_ops[2] = {
        { 0xffffu, 0x0000u, 100u, GSPF_AMP_REG_PWR_CFG,    0u, { 0u, 0u } },
        { 0xffffu, 0x0000u, 100u, GSPF_AMP_REG_SYS_CTRL,   0u, { 0u, 0u } }
    };
    struct gspf_amp_program safe_prog = { safe_enable_ops, soft_mute_ops, 3u, 2u };
    struct gspf_amp_program bad_boost_prog = { high_boost_ops, soft_mute_ops, 2u, 2u };
    struct mock_dual_amp m;
    struct gspf_amp_io io = { &m, mock_amp_read, mock_amp_write, mock_amp_reset, mock_amp_delay };
    struct gspf_amp_cfg cfg;
    struct gspf_amp_state st;

    /* 1. Missing any prerequisite -> refused with ZERO I2C writes. */
    mock_amp_init(&m);
    gspf_amp_default_cfg(&cfg);
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &safe_prog,
                                GSPF_AMP_PREREQ_SPF_READY | GSPF_AMP_PREREQ_GRAPH_STARTED,
                                &st) == GSPF_EPREREQ);
    assert(st.i2c_reads == 0u && st.i2c_writes == 0u && st.active_mask == 0u);

    /* 2. Gain above safe_gain_cap (30% / -24 dBFS) -> refused with ZERO I2C writes. */
    mock_amp_init(&m);
    gspf_amp_default_cfg(&cfg);
    cfg.requested_gain_pct = 31u;
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &safe_prog, GSPF_AMP_PREREQ_ALL, &st) == GSPF_EGAIN_CAP);
    assert(st.i2c_reads == 0u && st.i2c_writes == 0u);

    /* 3. High boost rail write (0x03 = 0x0080 > 0x0040 cap) -> blocked + mandatory teardown! */
    mock_amp_init(&m);
    gspf_amp_default_cfg(&cfg);
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &bad_boost_prog, GSPF_AMP_PREREQ_ALL, &st) == GSPF_EGAIN_CAP);
    assert(st.active_mask == 0u && st.teardown_count == 1u);
    assert(m.regs[0][GSPF_AMP_REG_BOOST_VOLT] == 0u); /* 0x0080 never written! */

    /* 4. Live Ace 5 cold-boot state (id=0x5890, PORI=1) -> clears PORI, enables L+R, then clean mute teardown! */
    mock_amp_init(&m);
    gspf_amp_default_cfg(&cfg);
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &safe_prog, GSPF_AMP_PREREQ_ALL, &st) == GSPF_OK);
    assert(st.active_mask == GSPF_CH_MASK_STEREO);
    assert(st.chip_id[0] == 0x5890u && st.chip_id[1] == 0x5890u);
    assert(st.faults_before[0] == GSPF_AMP_FAULT_PORI && st.faults_after[0] == 0u);
    assert(m.regs[0][GSPF_AMP_REG_BOOST_VOLT] == 0x0040u && m.regs[1][GSPF_AMP_REG_BOOST_VOLT] == 0x0040u);
    assert(gspf_amp_teardown_mute(&io, &safe_prog, &st, GSPF_CH_MASK_STEREO, 0u) == GSPF_OK);
    assert(st.active_mask == 0u && st.hard_reset_mask == 0u && st.teardown_count == 1u);
    assert(m.regs[0][GSPF_AMP_REG_PWR_CFG] == 0u && m.regs[1][GSPF_AMP_REG_PWR_CFG] == 0u);

    /* 5. Mid-enable I2C failure on Right (0x6d) after Left (0x6c) succeeded -> MANDATORY mute of BOTH! */
    mock_amp_init(&m);
    m.fail_write_on_ch = 2u; /* fail Right PWR_CFG */
    gspf_amp_default_cfg(&cfg);
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &safe_prog, GSPF_AMP_PREREQ_ALL, &st) == GSPF_EIO);
    assert(st.active_mask == 0u && st.teardown_count == 1u);
    assert(m.regs[0][GSPF_AMP_REG_PWR_CFG] == 0u); /* Left was muted back down! */

    /* 6. Post-enable NOCLK or OTPI fault on Right -> MANDATORY mute of BOTH! */
    mock_amp_init(&m);
    m.latch_post_fault_ch = 2u;
    m.post_fault_bits = GSPF_AMP_FAULT_NOCLK;
    gspf_amp_default_cfg(&cfg);
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &safe_prog, GSPF_AMP_PREREQ_ALL, &st) == GSPF_EAMP_FAULT);
    assert(st.active_mask == 0u && st.teardown_count == 1u);
    assert((st.faults_after[1] & GSPF_AMP_FAULT_NOCLK) != 0u);

    /* 7. Soft-mute I2C failure -> MANDATORY active-HIGH hardware reset fallback (GPIO 173/178 = 1)! */
    mock_amp_init(&m);
    gspf_amp_default_cfg(&cfg);
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &safe_prog, GSPF_AMP_PREREQ_ALL, &st) == GSPF_OK);
    m.fail_mute_all = 1u;
    assert(gspf_amp_teardown_mute(&io, &safe_prog, &st, GSPF_CH_MASK_STEREO, 0u) == GSPF_EMUTE_RESET);
    assert(st.active_mask == 0u && st.hard_reset_mask == GSPF_CH_MASK_STEREO);
    assert(m.reset_level[0] == GSPF_AMP_RST_ASSERT_LEVEL && m.reset_level[1] == GSPF_AMP_RST_ASSERT_LEVEL);
    assert(m.reset_calls[0] == 1u && m.reset_calls[1] == 1u);

    /* 8. Pre-enable critical OTPI fault or bad chip ID -> aborted with ZERO I2C writes. */
    mock_amp_init(&m);
    m.regs[0][GSPF_AMP_REG_INT_STAT] = GSPF_AMP_FAULT_OTPI;
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &safe_prog, GSPF_AMP_PREREQ_ALL, &st) == GSPF_EAMP_FAULT);
    assert(st.i2c_writes == 0u);

    mock_amp_init(&m);
    m.regs[1][GSPF_AMP_REG_CHIP_ID] = 0x1234u;
    gspf_zero(&st, sizeof(st));
    assert(gspf_amp_enable_safe(&io, &cfg, &safe_prog, GSPF_AMP_PREREQ_ALL, &st) == GSPF_EAMP_ID);
    assert(st.i2c_writes == 0u);
}

int main(void)
{
    test_cross_header_invariants();
    test_gpr_packet_builders();
    test_graph_lifecycle_fsm();
    test_safe_integer_tone_generator();
    test_dual_sia9177_safe_enable_and_mandatory_teardown();
    puts("SM8650 Ace 5 SPF/GPR playback graph, -24 dBFS integer tone, and dual SIA9177 safe teardown tests passed");
    return 0;
}
