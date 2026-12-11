/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (giulia / OnePlus Ace 5) AudioReach SPF/GPR PCM Playback Graph Builder,
 * Pure-Integer Safe Low-Volume (-24 dBFS) Stereo 48 kHz Tone Generator, and
 * Dual SIA9177 (0x6c/0x6d, id=0x5890 Rev B) Safe Playback & Teardown Controller.
 *
 * Verified hardware & wire protocol provenance:
 *   - Ace 5 live silicon (Wave 7B): BOTH Left (0x6c) and Right (0x6d) SIA9177
 *     amplifiers verified live on QUPv3 I2C Hub SE7 (0x0099c000) with
 *     chip_id=0x5890 (Rev B), reset GPIO 173/178 active-HIGH (0=enabled, 1=reset).
 *   - Ace 5 runtime.dts & hardware/sm8650-audio-speaker.json:
 *     Speaker DAI backend = MI2S-LPAIF-RX-SECONDARY (oplus,speaker-i2s-id = 1,
 *     LPAIF=0, I2S_INTF_TYPE_SECONDARY=1, I2S_SD0=1, WS_SRC_INTERNAL=1),
 *     48 kHz stereo, I2S slave (CBS_CFS) on SIA9177, physical 32-bit or 16-bit.
 *   - AudioReach/audioreach-graphservices @ 76d04ffb30caa1fe609b94f9f6081210cb962fc1
 *     (spf/api/apm/{apm_api.h,apm_sub_graph_api.h,apm_container_api.h,apm_memmap_api.h},
 *      spf/api/modules/{i2s_api.h,hw_intf_cmn_api.h,wr_sh_mem_ep_api.h,media_fmt_api_basic.h})
 *     & mainline Linux sound/soc/qcom/qdsp6/{audioreach.h,audioreach.c,q6apm.c}.
 *   - OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8650 @ 453d8875:
 *     vendor/oplus/kernel/audio/codecs/sipa/{sipa_91xx.h,sipa_91xx.c,sipa_regmap.c,sipa.c}.
 *
 * Pure freestanding C11/C++14, zero floating point (-mgeneral-regs-only safe),
 * zero heap allocation, zero MMIO. Caller supplies synchronized GPR/I2C/GPIO ops.
 */
#ifndef GIULIA_AUDIO_SPF_PLAYBACK_H
#define GIULIA_AUDIO_SPF_PLAYBACK_H

#include <stddef.h>
#include <stdint.h>

/* ============================================================================
 * 1. AudioReach GPR & APM Wire Constants (SM8650 Ace 5 MI2S-LPAIF-RX-SECONDARY)
 * ============================================================================
 */
#define GSPF_GPR_HDR_BYTES              24u
#define GSPF_GPR_HDR_WORDS              6u
#define GSPF_APM_CMD_HDR_BYTES          16u
#define GSPF_APM_PREFIX_BYTES           40u /* 24B GPR + 16B apm_cmd_header */
#define GSPF_PARAM_HDR_BYTES            16u /* apm_module_param_data */
#define GSPF_MAX_PACKET_BYTES           4096u
#define GSPF_PAGE_BYTES                 4096u

#define GSPF_DOMAIN_ADSP                2u
#define GSPF_DOMAIN_APPS                3u
#define GSPF_APM_PORT                   1u  /* APM_MODULE_INSTANCE_ID */
#define GSPF_PRM_PORT                   2u  /* PRM_MODULE_INSTANCE_ID */
#define GSPF_CLIENT_PORT_MIN            0x2010u
#define GSPF_CLIENT_PORT_MAX            0x2100u

/* AudioReach APM, PRM & SH_MEM_EP Opcodes */
#define GSPF_OP_GRAPH_OPEN              0x01001000u
#define GSPF_OP_GRAPH_PREPARE           0x01001001u
#define GSPF_OP_GRAPH_START             0x01001002u
#define GSPF_OP_GRAPH_STOP              0x01001003u
#define GSPF_OP_GRAPH_CLOSE             0x01001004u
#define GSPF_OP_GRAPH_FLUSH             0x01001005u
#define GSPF_OP_SET_CFG                 0x01001006u
#define GSPF_OP_SHMEM_MAP               0x0100100cu
#define GSPF_OP_SHMEM_UNMAP             0x0100100du
#define GSPF_OP_PRM_REQ_HW_RSC          0x0100100fu
#define GSPF_OP_PRM_REL_HW_RSC          0x01001010u
#define GSPF_OP_GET_SPF_STATE           0x01001021u
#define GSPF_OP_RSP_SHMEM_MAP           0x02001001u
#define GSPF_OP_PRM_RSP_REQ_HW_RSC      0x02001002u
#define GSPF_OP_PRM_RSP_REL_HW_RSC      0x02001003u
#define GSPF_OP_BASIC_RSP               0x02001005u
#define GSPF_OP_BASIC_EVT_ACCEPTED      0x02001006u
#define GSPF_OP_RSP_SPF_STATE           0x02001007u
#define GSPF_OP_WR_SHMEM_MEDIA_FMT      0x04001001u
#define GSPF_OP_WR_SHMEM_EOS            0x04001002u
#define GSPF_OP_WR_SHMEM_BUF_V2         0x0400100au
#define GSPF_OP_RSP_WR_SHMEM_DONE_V2    0x05001004u

/* AudioReach APM, PRM & Module Parameter IDs */
#define GSPF_PID_CONTAINER_CFG          0x08001000u
#define GSPF_PID_SUB_GRAPH_CFG          0x08001001u
#define GSPF_PID_MODULE_LIST            0x08001002u
#define GSPF_PID_MODULE_PROP            0x08001003u
#define GSPF_PID_MODULE_CONN            0x08001004u
#define GSPF_PID_SUB_GRAPH_LIST         0x08001005u
#define GSPF_PID_PCM_OUT_FMT_CFG        0x08001008u
#define GSPF_PID_SG_PERF_MODE           0x0800100eu
#define GSPF_PID_SG_DIRECTION           0x0800100fu
#define GSPF_PID_SG_SCENARIO_ID         0x08001010u
#define GSPF_PID_CONT_CAP_LIST          0x08001011u
#define GSPF_PID_CONT_GRAPH_POS         0x08001012u
#define GSPF_PID_CONT_STACK_SIZE        0x08001013u
#define GSPF_PID_CONT_PROC_DOMAIN       0x08001014u
#define GSPF_PID_MOD_PORT_INFO          0x08001015u
#define GSPF_PID_HW_EP_MF_CFG           0x08001017u
#define GSPF_PID_HW_EP_FRAME_SIZE       0x08001018u
#define GSPF_PID_I2S_INTF_CFG           0x08001019u
#define GSPF_PID_PRM_AUDIO_HW_CLK       0x0800102cu

/* AudioReach PRM Secondary MI2S IBIT Clock Constants (audio_hw_clk_api.h / audio_prm.h) */
#define GSPF_CLK_ID_SEC_MI2S_IBIT       0x00000102u
#define GSPF_CLK_ATTR_COUPLE_NO         0x00000001u
#define GSPF_CLK_ROOT_DEFAULT           0x00000000u
#define GSPF_SEC_MI2S_IBIT_3P072M       3072000u /* 48 kHz * 2 ch * 32 bit */

/* AudioReach Module IDs & Standard Port IDs */
#define GSPF_MOD_WR_SHMEM_EP            0x07001000u
#define GSPF_MOD_PCM_CONVERTER          0x07001003u
#define GSPF_MOD_I2S_SINK               0x0700100au
#define GSPF_PORT_OUTPUT                1u
#define GSPF_PORT_INPUT                 2u

/* AudioReach Subgraph / Container Property Values */
#define GSPF_SG_PERF_LOW_LATENCY        2u
#define GSPF_SG_DIR_RX                  2u
#define GSPF_SG_SID_AUDIO_PLAYBACK      1u
#define GSPF_CONT_CAP_PP                1u          /* Legacy SC (not valid for EP modules) */
#define GSPF_CONT_TYPE_SC               0x0b001000u /* APM_CONTAINER_TYPE_ID_SC */
#define GSPF_CONT_TYPE_GC               0x0b001001u /* APM_CONTAINER_TYPE_ID_GC (WR_SHMEM/PCM/I2S) */
#define GSPF_CONT_POS_STREAM            1u
#define GSPF_CONT_POS_GLOBAL_DEV        4u
#define GSPF_CONT_STACK_BYTES           4096u
#define GSPF_PROC_DOMAIN_ADSP           2u

/* AudioReach Media Format & Secondary MI2S Hardware Interface Constants */
#define GSPF_DATA_FMT_FIXED_POINT       1u
#define GSPF_MEDIA_FMT_PCM              0x09001000u
#define GSPF_PCM_LSB_ALIGNED            1u
#define GSPF_PCM_LITTLE_ENDIAN          1u
#define GSPF_PCM_INTERLEAVED            1u
#define GSPF_PCM_DEINTERLEAVED_PACKED   2u
#define GSPF_PCM_DEINTERLEAVED_UNPACKED 3u /* Required by MODULE_ID_I2S_SINK (i2s_api.h:188) */
#define GSPF_PCM_CH_FL                  1u
#define GSPF_PCM_CH_FR                  2u
#define GSPF_LPAIF_TYPE_LPAIF           0u /* MI2S-LPAIF-RX-SECONDARY */
#define GSPF_I2S_INTF_SECONDARY         1u /* oplus,speaker-i2s-id = 1 */
#define GSPF_I2S_SD0                    1u
#define GSPF_I2S_WS_SRC_INTERNAL        1u /* ADSP drives BCLK/WS, SIA9177 slave */
#define GSPF_MEM_POOL_SHMEM8_4K         3u
#define GSPF_MEM_FLAG_UNCACHED          (1u << 1)
#define GSPF_WR_FLAG_TS_VALID           (1u << 31)
#define GSPF_WR_FLAG_EOF                (1u << 4)

/* Default Ace 5 Playback Graph IDs (matching hardware/sm8650-audio-graph.json) */
#define GSPF_DEFAULT_STREAM_SG_ID       0xb0000023u
#define GSPF_DEFAULT_DEVICE_SG_ID       0xb0000002u
#define GSPF_DEFAULT_STREAM_CONT_ID     0x0c001001u
#define GSPF_DEFAULT_DEVICE_CONT_ID     0x0c001002u
#define GSPF_DEFAULT_SHMEM_INST_ID      0x000040bdu /* 16573 */
#define GSPF_DEFAULT_PCM_CNV_INST_ID    0x000040c0u /* 16576 */
#define GSPF_DEFAULT_I2S_SINK_INST_ID   0x000042c8u /* 17096 */

/* Exact Wire Packet Sizes (verified against audioreach.c, audio_prm.c & gag_parameters) */
#define GSPF_PKT_OPEN_BYTES             520u /* 40B prefix + 480B 5-section open */
#define GSPF_PKT_SET_CFG_BYTES          176u /* 40B prefix + 136B 4-param cfg */
#define GSPF_PKT_SHMEM_MF_BYTES         56u  /* 24B GPR + 32B media_fmt */
#define GSPF_PKT_SHMEM_MAP_BYTES        44u  /* 24B GPR + 8B hdr + 12B region */
#define GSPF_PKT_SHMEM_UNMAP_BYTES      28u  /* 24B GPR + 4B handle */
#define GSPF_PKT_GRAPH_MGMT_BYTES       72u  /* 40B prefix + 32B 2-SG list */
#define GSPF_PKT_WR_BUF_V2_BYTES        68u  /* 24B GPR + 44B wr_buf_v2 */
#define GSPF_PKT_PRM_CLK_REQ_BYTES      76u  /* 40B prefix + 16B param + 4B n + 16B cfg */
#define GSPF_PKT_PRM_CLK_REL_BYTES      64u  /* 40B prefix + 16B param + 4B n + 4B clk_id */
#define GSPF_PKT_BASIC_RSP_BYTES        32u  /* 24B GPR + 8B basic_rsp */
#define GSPF_PKT_PRM_RSP_BYTES          32u  /* 24B GPR + 8B prm_rsp */
#define GSPF_PKT_SHMEM_MAP_RSP_BYTES    28u  /* 24B GPR + 4B handle */
#define GSPF_PKT_WR_DONE_V2_BYTES       56u  /* 24B GPR + 32B done_v2 */

/* ============================================================================
 * 2. Safe Tone Generator Constants (-24 dBFS Hard Ceiling, 48 kHz Integer Q15)
 * ============================================================================
 */
#define GSPF_SAMPLE_RATE_48K            48000u
#define GSPF_CHANNELS_STEREO            2u
#define GSPF_TONE_DEFAULT_FREQ_HZ       440u
#define GSPF_TONE_MIN_FREQ_HZ           100u  /* Ace 5 speaker DT sipa_min_freq */
#define GSPF_TONE_MAX_FREQ_HZ           2000u /* Ace 5 speaker DT sipa_max_freq */
#define GSPF_TONE_SAFE_MAX_PEAK         2067u   /* <= -24.00 dBFS (2067 / 32767) */
#define GSPF_TONE_CHIME_MAX_PEAK        8231u   /* <= -12.00 dBFS (8231 / 32767) */
#define GSPF_TONE_DEFAULT_FADE_FRAMES   240u    /* 5 ms linear ramp at 48 kHz */
#define GSPF_TONE_PERIOD_FRAMES         960u    /* 20 ms = 3840 B stereo 16-bit LE */
#define GSPF_TONE_1500MS_FRAMES         72000u  /* 1.5 s @ 48 kHz (75 x 20 ms) */
#define GSPF_TONE_MAX_FRAMES            144000u /* max 3.0 s per bounded render */
#define GSPF_CH_MASK_LEFT               1u
#define GSPF_CH_MASK_RIGHT              2u
#define GSPF_CH_MASK_STEREO             3u

/* ============================================================================
 * 3. Dual SIA9177 (0x6c/0x6d, id=0x5890) Safe Low-Volume Playback Constants
 * ============================================================================
 */
#define GSPF_AMP_CHANNELS               2u
#define GSPF_AMP_ADDR_LEFT              0x6cu
#define GSPF_AMP_ADDR_RIGHT             0x6du
#define GSPF_AMP_GPIO_RST_LEFT          173u
#define GSPF_AMP_GPIO_RST_RIGHT         178u
#define GSPF_AMP_RST_ENABLED_LEVEL      0u /* SIA91XX_ENABLE_LEVEL */
#define GSPF_AMP_RST_ASSERT_LEVEL       1u /* SIA91XX_DISABLE_LEVEL */
#define GSPF_AMP_RST_DELAY_US           5000u

#define GSPF_AMP_REG_SYS_CTRL           0x00u
#define GSPF_AMP_REG_CLK_CFG            0x01u
#define GSPF_AMP_REG_DAI_CFG            0x02u
#define GSPF_AMP_REG_BOOST_VOLT         0x03u
#define GSPF_AMP_REG_PWR_CFG            0x04u
#define GSPF_AMP_REG_DSP_CFG            0x05u
#define GSPF_AMP_REG_CHIP_ID            0x06u
#define GSPF_AMP_REG_INT_STAT           0x08u
#define GSPF_AMP_REG_INT_WC             0x09u
#define GSPF_AMP_REG_INT_REG            0x0au
#define GSPF_AMP_REG_INT_EN             0x11u
#define GSPF_AMP_MAX_REG_ADDR           0xfeu

#define GSPF_AMP_ID_REVA                0x5880u
#define GSPF_AMP_ID_REVB_MIN            0x5890u
#define GSPF_AMP_ID_REVB_MAX            0x5891u
#define GSPF_AMP_ID_REVC_MIN            0x58a0u
#define GSPF_AMP_ID_REVC_MAX            0x58a1u

#define GSPF_AMP_FAULT_PORI             0x0001u
#define GSPF_AMP_FAULT_NOCLK            0x0004u
#define GSPF_AMP_FAULT_OTPI             0x0008u
#define GSPF_AMP_FAULT_UVPI             0x0020u
#define GSPF_AMP_FAULT_OCPI             0x0040u
#define GSPF_AMP_FAULT_TDMERR           0x0080u
#define GSPF_AMP_FAULT_STAT_MASK        0x006du
#define GSPF_AMP_FAULT_CRITICAL_MASK    (GSPF_AMP_FAULT_OTPI | \
                                         GSPF_AMP_FAULT_UVPI | \
                                         GSPF_AMP_FAULT_OCPI)

#define GSPF_AMP_SAFE_GAIN_CAP_PCT      30u     /* default tone ceiling: -24 dBFS */
#define GSPF_AMP_AUDIBLE_GAIN_CAP_PCT   50u     /* audible chime/stream ceiling: -12 dBFS */
#define GSPF_AMP_SAFE_BOOST_MAX         0x0040u /* OPLUS 7.0V tier 0 (never 8.0V 0x80) */
#define GSPF_AMP_MAX_PROG_STEPS         32u
#define GSPF_AMP_MUTE_RETRIES           3u

#define GSPF_AMP_PREREQ_SPF_READY       (1u << 0)
#define GSPF_AMP_PREREQ_GRAPH_STARTED   (1u << 1)
#define GSPF_AMP_PREREQ_I2S_CLOCKED     (1u << 2)
#define GSPF_AMP_PREREQ_ALL             (GSPF_AMP_PREREQ_SPF_READY | \
                                         GSPF_AMP_PREREQ_GRAPH_STARTED | \
                                         GSPF_AMP_PREREQ_I2S_CLOCKED)

enum gspf_error {
    GSPF_OK          = 0,
    GSPF_EINVAL      = -1,
    GSPF_EBUF        = -2,
    GSPF_ESTATE      = -3,
    GSPF_EREMOTE     = -4,
    GSPF_EPREREQ     = -5,
    GSPF_EGAIN_CAP   = -6,
    GSPF_EAMP_ID     = -7,
    GSPF_EAMP_FAULT  = -8,
    GSPF_EIO         = -9,
    GSPF_EMUTE_RESET = -10
};

enum gspf_graph_state {
    GSPF_ST_CLOSED      = 0u,
    GSPF_ST_OPENING     = 1u,
    GSPF_ST_OPENED      = 2u,
    GSPF_ST_CONFIGURING = 3u,
    GSPF_ST_CONFIGURED  = 4u,
    GSPF_ST_PREPARING   = 5u,
    GSPF_ST_PREPARED    = 6u,
    GSPF_ST_STARTING    = 7u,
    GSPF_ST_STARTED     = 8u,
    GSPF_ST_STOPPING    = 9u,
    GSPF_ST_CLOSING     = 10u,
    GSPF_ST_FAILED      = 11u
};

/* ============================================================================
 * 4. Zero-Padding Data Structures
 * ============================================================================
 */
struct gspf_graph_ids {
    uint32_t stream_sg_id;
    uint32_t device_sg_id;
    uint32_t stream_cont_id;
    uint32_t device_cont_id;
    uint32_t shmem_inst_id;
    uint32_t pcm_cnv_inst_id;
    uint32_t i2s_sink_inst_id;
    uint32_t reserved;
};

struct gspf_media_cfg {
    uint32_t sample_rate;
    uint32_t lpaif_type;
    uint32_t i2s_intf_idx;
    uint16_t input_bits;
    uint16_t sink_bits;
    uint16_t num_channels;
    uint16_t sd_line_idx;
    uint16_t ws_src;
    uint16_t frame_size_factor;
};

struct gspf_playback_fsm {
    struct gspf_graph_ids ids;
    struct gspf_media_cfg media;
    uint32_t state;
    uint32_t src_port;
    uint32_t next_token;
    uint32_t pending_token;
    uint32_t pending_opcode;
    uint32_t pending_next_state;
    uint32_t remote_status;
    uint32_t mem_map_handle;
    uint32_t bufs_submitted;
    uint32_t bufs_completed;
    uint32_t bufs_in_flight;
    uint32_t open_possible;
};

struct gspf_tone_gen {
    uint32_t freq_hz;
    uint32_t phase_acc;
    uint32_t phase_step;
    uint32_t total_frames;
    uint32_t rendered_frames;
    uint32_t fade_frames;
    uint16_t peak_amp;
    uint16_t channel_mask;
};

struct gspf_amp_reg_op {
    uint16_t mask;
    uint16_t value;
    uint32_t delay_us;
    uint8_t reg;
    uint8_t is_rmw; /* 0 = full 16-bit write, 1 = read-modify-write under mask */
    uint8_t reserved[2];
};

struct gspf_amp_program {
    const struct gspf_amp_reg_op *enable_ops;
    const struct gspf_amp_reg_op *mute_ops;
    uint32_t enable_count;
    uint32_t mute_count;
};

struct gspf_amp_io {
    void *cookie;
    int (*read_reg16)(void *cookie, uint8_t addr7, uint8_t reg, uint16_t *val_out);
    int (*write_reg16)(void *cookie, uint8_t addr7, uint8_t reg, uint16_t val);
    int (*set_reset)(void *cookie, unsigned channel, unsigned asserted);
    int (*delay_us)(void *cookie, uint32_t us);
};

struct gspf_amp_cfg {
    uint32_t requested_gain_pct;
    uint32_t safe_gain_cap_pct;
    uint16_t safe_boost_max;
    uint8_t channel_mask;
    uint8_t clear_pori;
};

struct gspf_amp_state {
    uint32_t i2c_reads;
    uint32_t i2c_writes;
    uint32_t teardown_count;
    uint32_t last_error;
    uint16_t chip_id[GSPF_AMP_CHANNELS];
    uint16_t faults_before[GSPF_AMP_CHANNELS];
    uint16_t faults_after[GSPF_AMP_CHANNELS];
    uint8_t active_mask;
    uint8_t hard_reset_mask;
    uint8_t effective_gain_pct;
    uint8_t reserved;
};

/* ============================================================================
 * 5. Low-Level Little-Endian & Zeroing Helpers (Pure Integer)
 * ============================================================================
 */
static inline void gspf_zero(void *ptr, size_t bytes)
{
    uint8_t *p = (uint8_t *)ptr;
    size_t i;
    for (i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

static inline uint32_t gspf_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline void gspf_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline void gspf_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static inline void gspf_put_gpr_hdr(uint8_t *pkt, uint32_t total_bytes,
    uint32_t src_port, uint32_t dst_port, uint32_t token, uint32_t opcode)
{
    gspf_zero(pkt, GSPF_GPR_HDR_BYTES);
    gspf_put32(pkt + 0u, (total_bytes << 8) | (GSPF_GPR_HDR_WORDS << 4));
    pkt[4] = (uint8_t)GSPF_DOMAIN_ADSP;
    pkt[5] = (uint8_t)GSPF_DOMAIN_APPS;
    gspf_put32(pkt + 8u, src_port);
    gspf_put32(pkt + 12u, dst_port);
    gspf_put32(pkt + 16u, token);
    gspf_put32(pkt + 20u, opcode);
}

static inline void gspf_put_apm_prefix(uint8_t *pkt, uint32_t apm_payload_bytes,
    uint32_t src_port, uint32_t token, uint32_t opcode)
{
    gspf_put_gpr_hdr(pkt, GSPF_APM_PREFIX_BYTES + apm_payload_bytes,
                     src_port, GSPF_APM_PORT, token, opcode);
    gspf_zero(pkt + GSPF_GPR_HDR_BYTES, GSPF_APM_CMD_HDR_BYTES);
    /* In-band APM command: payload_address_lsw=0, msw=0, mem_map_handle=0. */
    gspf_put32(pkt + 36u, apm_payload_bytes);
}

static inline void gspf_put_param_hdr(uint8_t *p, uint32_t inst_id,
    uint32_t param_id, uint32_t param_size)
{
    gspf_put32(p + 0u, inst_id);
    gspf_put32(p + 4u, param_id);
    gspf_put32(p + 8u, param_size);
    gspf_put32(p + 12u, 0u);
}

static inline void gspf_put_prop_u32(uint8_t *p, uint32_t prop_id, uint32_t val)
{
    gspf_put32(p + 0u, prop_id);
    gspf_put32(p + 4u, 4u);
    gspf_put32(p + 8u, val);
}

/* ============================================================================
 * 6. AudioReach SPF Playback Graph Builders (MI2S-LPAIF-RX-SECONDARY)
 * ============================================================================
 */
static inline void gspf_default_ids(struct gspf_graph_ids *ids)
{
    if (!ids) {
        return;
    }
    gspf_zero(ids, sizeof(*ids));
    ids->stream_sg_id = GSPF_DEFAULT_STREAM_SG_ID;
    ids->device_sg_id = GSPF_DEFAULT_DEVICE_SG_ID;
    ids->stream_cont_id = GSPF_DEFAULT_STREAM_CONT_ID;
    ids->device_cont_id = GSPF_DEFAULT_DEVICE_CONT_ID;
    ids->shmem_inst_id = GSPF_DEFAULT_SHMEM_INST_ID;
    ids->pcm_cnv_inst_id = GSPF_DEFAULT_PCM_CNV_INST_ID;
    ids->i2s_sink_inst_id = GSPF_DEFAULT_I2S_SINK_INST_ID;
}

static inline void gspf_default_media(struct gspf_media_cfg *m)
{
    if (!m) {
        return;
    }
    gspf_zero(m, sizeof(*m));
    m->sample_rate = GSPF_SAMPLE_RATE_48K;
    m->lpaif_type = GSPF_LPAIF_TYPE_LPAIF;
    m->i2s_intf_idx = GSPF_I2S_INTF_SECONDARY;
    m->input_bits = 16u;
    m->sink_bits = 32u; /* Ace 5 MI2S-LPAIF-RX-SECONDARY 32-bit physical slots */
    m->num_channels = GSPF_CHANNELS_STEREO;
    m->sd_line_idx = GSPF_I2S_SD0;
    m->ws_src = GSPF_I2S_WS_SRC_INTERNAL;
    m->frame_size_factor = 1u;
}

static inline int gspf_validate_ids(const struct gspf_graph_ids *ids)
{
    if (!ids) {
        return GSPF_EINVAL;
    }
    if (!ids->stream_sg_id || !ids->device_sg_id ||
        ids->stream_sg_id == ids->device_sg_id ||
        !ids->stream_cont_id || !ids->device_cont_id ||
        ids->stream_cont_id == ids->device_cont_id ||
        !ids->shmem_inst_id || !ids->pcm_cnv_inst_id || !ids->i2s_sink_inst_id ||
        ids->shmem_inst_id == ids->pcm_cnv_inst_id ||
        ids->shmem_inst_id == ids->i2s_sink_inst_id ||
        ids->pcm_cnv_inst_id == ids->i2s_sink_inst_id) {
        return GSPF_EINVAL;
    }
    return GSPF_OK;
}

static inline int gspf_validate_media(const struct gspf_media_cfg *m)
{
    if (!m) {
        return GSPF_EINVAL;
    }
    if (m->sample_rate != GSPF_SAMPLE_RATE_48K ||
        m->num_channels != GSPF_CHANNELS_STEREO ||
        (m->input_bits != 16u && m->input_bits != 24u && m->input_bits != 32u) ||
        (m->sink_bits != 16u && m->sink_bits != 24u && m->sink_bits != 32u) ||
        m->lpaif_type != GSPF_LPAIF_TYPE_LPAIF ||
        m->i2s_intf_idx != GSPF_I2S_INTF_SECONDARY ||
        m->sd_line_idx < GSPF_I2S_SD0 || m->sd_line_idx > 4u ||
        m->ws_src > GSPF_I2S_WS_SRC_INTERNAL ||
        m->frame_size_factor == 0u || m->frame_size_factor > 40u) {
        return GSPF_EINVAL;
    }
    return GSPF_OK;
}

static inline int gspf_validate_port_token(uint32_t src_port, uint32_t token)
{
    if (src_port < GSPF_CLIENT_PORT_MIN || src_port > GSPF_CLIENT_PORT_MAX ||
        token == 0u || token == 0xffffffffu) {
        return GSPF_EINVAL;
    }
    return GSPF_OK;
}

/* Build APM_CMD_GRAPH_OPEN (0x01001000) for minimal Ace 5 PCM playback:
 *   Stream SG/Container: WR_SH_MEM_EP -> PCM_CONVERTER
 *   Device SG/Container: I2S_SINK (MI2S-LPAIF-RX-SECONDARY)
 * Total GPR packet size = 520 bytes (40B prefix + 480B 8-byte-aligned sections).
 */
static inline int gspf_build_graph_open(uint8_t *out, size_t cap,
    const struct gspf_graph_ids *ids, uint32_t src_port, uint32_t token,
    size_t *pkt_len_out)
{
    uint8_t *p;
    uint32_t sg_ids[2];
    uint32_t cont_ids[2];
    uint32_t cont_pos[2];
    uint32_t mod_insts[3];
    uint32_t mod_in_ports[3];
    uint32_t mod_out_ports[3];
    unsigned i;

    if (!out || !pkt_len_out || gspf_validate_ids(ids) != GSPF_OK ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_OPEN_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_OPEN_BYTES);
    gspf_put_apm_prefix(out, GSPF_PKT_OPEN_BYTES - GSPF_APM_PREFIX_BYTES,
                        src_port, token, GSPF_OP_GRAPH_OPEN);
    p = out + GSPF_APM_PREFIX_BYTES;

    /* Section 1: APM_PARAM_ID_SUB_GRAPH_CONFIG (16 + 92 body + 4 pad = 112 B) */
    gspf_put_param_hdr(p, GSPF_APM_PORT, GSPF_PID_SUB_GRAPH_CFG, 92u);
    gspf_put32(p + 16u, 2u); /* num_sub_graphs */
    sg_ids[0] = ids->stream_sg_id;
    sg_ids[1] = ids->device_sg_id;
    for (i = 0u; i < 2u; i++) {
        uint8_t *sg = p + 20u + (size_t)i * 44u;
        gspf_put32(sg + 0u, sg_ids[i]);
        gspf_put32(sg + 4u, 3u); /* 3 properties */
        gspf_put_prop_u32(sg + 8u, GSPF_PID_SG_PERF_MODE, GSPF_SG_PERF_LOW_LATENCY);
        gspf_put_prop_u32(sg + 20u, GSPF_PID_SG_DIRECTION, GSPF_SG_DIR_RX);
        gspf_put_prop_u32(sg + 32u, GSPF_PID_SG_SCENARIO_ID, GSPF_SG_SID_AUDIO_PLAYBACK);
    }
    p += 112u;

    /* Section 2: APM_PARAM_ID_CONTAINER_CONFIG (16 + 124 body + 4 pad = 144 B) */
    gspf_put_param_hdr(p, GSPF_APM_PORT, GSPF_PID_CONTAINER_CFG, 124u);
    gspf_put32(p + 16u, 2u); /* num_containers */
    cont_ids[0] = ids->stream_cont_id;
    cont_ids[1] = ids->device_cont_id;
    cont_pos[0] = GSPF_CONT_POS_STREAM;
    cont_pos[1] = GSPF_CONT_POS_GLOBAL_DEV;
    for (i = 0u; i < 2u; i++) {
        uint8_t *c = p + 20u + (size_t)i * 60u;
        gspf_put32(c + 0u, cont_ids[i]);
        gspf_put32(c + 4u, 4u); /* 4 properties */
        /* Container type property (apm_cont_prop_id_type_t: version=1, type=GC 0x0B001001).
         * WR_SH_MEM_EP, PCM_CONVERTER and I2S_SINK all require APM_CONTAINER_TYPE_ID_GC. */
        gspf_put32(c + 8u, GSPF_PID_CONT_CAP_LIST);
        gspf_put32(c + 12u, 8u);
        gspf_put32(c + 16u, 1u);
        gspf_put32(c + 20u, GSPF_CONT_TYPE_GC);
        gspf_put_prop_u32(c + 24u, GSPF_PID_CONT_GRAPH_POS, cont_pos[i]);
        gspf_put_prop_u32(c + 36u, GSPF_PID_CONT_STACK_SIZE, GSPF_CONT_STACK_BYTES);
        gspf_put_prop_u32(c + 48u, GSPF_PID_CONT_PROC_DOMAIN, GSPF_PROC_DOMAIN_ADSP);
    }
    p += 144u;

    /* Section 3: APM_PARAM_ID_MODULE_LIST (16 + 52 body + 4 pad = 72 B) */
    gspf_put_param_hdr(p, GSPF_APM_PORT, GSPF_PID_MODULE_LIST, 52u);
    gspf_put32(p + 16u, 2u); /* num_modules_list */
    /* Stream container: SH_MEM_EP + PCM_CONVERTER (28 B) */
    gspf_put32(p + 20u, ids->stream_sg_id);
    gspf_put32(p + 24u, ids->stream_cont_id);
    gspf_put32(p + 28u, 2u);
    gspf_put32(p + 32u, GSPF_MOD_WR_SHMEM_EP);
    gspf_put32(p + 36u, ids->shmem_inst_id);
    gspf_put32(p + 40u, GSPF_MOD_PCM_CONVERTER);
    gspf_put32(p + 44u, ids->pcm_cnv_inst_id);
    /* Device container: I2S_SINK (20 B) */
    gspf_put32(p + 48u, ids->device_sg_id);
    gspf_put32(p + 52u, ids->device_cont_id);
    gspf_put32(p + 56u, 1u);
    gspf_put32(p + 60u, GSPF_MOD_I2S_SINK);
    gspf_put32(p + 64u, ids->i2s_sink_inst_id);
    p += 72u;

    /* Section 4: APM_PARAM_ID_MODULE_PROP (16 + 76 body + 4 pad = 96 B) */
    gspf_put_param_hdr(p, GSPF_APM_PORT, GSPF_PID_MODULE_PROP, 76u);
    gspf_put32(p + 16u, 3u); /* num_modules_prop_cfg */
    mod_insts[0] = ids->shmem_inst_id;
    mod_insts[1] = ids->pcm_cnv_inst_id;
    mod_insts[2] = ids->i2s_sink_inst_id;
    mod_in_ports[0] = 0u;  mod_out_ports[0] = 1u;
    mod_in_ports[1] = 1u;  mod_out_ports[1] = 1u;
    mod_in_ports[2] = 1u;  mod_out_ports[2] = 0u;
    for (i = 0u; i < 3u; i++) {
        uint8_t *mp = p + 20u + (size_t)i * 24u;
        gspf_put32(mp + 0u, mod_insts[i]);
        gspf_put32(mp + 4u, 1u); /* num_props */
        gspf_put32(mp + 8u, GSPF_PID_MOD_PORT_INFO);
        gspf_put32(mp + 12u, 8u);
        gspf_put32(mp + 16u, mod_in_ports[i]);
        gspf_put32(mp + 20u, mod_out_ports[i]);
    }
    p += 96u;

    /* Section 5: APM_PARAM_ID_MODULE_CONN (16 + 36 body + 4 pad = 56 B) */
    gspf_put_param_hdr(p, GSPF_APM_PORT, GSPF_PID_MODULE_CONN, 36u);
    gspf_put32(p + 16u, 2u); /* num_connections */
    /* Connection 0: SH_MEM_EP:1 -> PCM_CONVERTER:2 */
    gspf_put32(p + 20u, ids->shmem_inst_id);
    gspf_put32(p + 24u, GSPF_PORT_OUTPUT);
    gspf_put32(p + 28u, ids->pcm_cnv_inst_id);
    gspf_put32(p + 32u, GSPF_PORT_INPUT);
    /* Connection 1: PCM_CONVERTER:1 -> I2S_SINK:2 */
    gspf_put32(p + 36u, ids->pcm_cnv_inst_id);
    gspf_put32(p + 40u, GSPF_PORT_OUTPUT);
    gspf_put32(p + 44u, ids->i2s_sink_inst_id);
    gspf_put32(p + 48u, GSPF_PORT_INPUT);

    *pkt_len_out = GSPF_PKT_OPEN_BYTES;
    return GSPF_OK;
}

/* Build APM_CMD_SET_CFG (0x01001006) configuring PCM_CONVERTER output format
 * and I2S_SINK (MI2S-LPAIF-RX-SECONDARY, 48 kHz stereo, WS_SRC_INTERNAL).
 * Total GPR packet size = 176 bytes.
 */
static inline int gspf_build_media_set_cfg(uint8_t *out, size_t cap,
    const struct gspf_graph_ids *ids, const struct gspf_media_cfg *m,
    uint32_t src_port, uint32_t token, size_t *pkt_len_out)
{
    uint8_t *p;
    uint16_t sink_q_factor;

    if (!out || !pkt_len_out || gspf_validate_ids(ids) != GSPF_OK ||
        gspf_validate_media(m) != GSPF_OK ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_SET_CFG_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_SET_CFG_BYTES);
    gspf_put_apm_prefix(out, GSPF_PKT_SET_CFG_BYTES - GSPF_APM_PREFIX_BYTES,
                        src_port, token, GSPF_OP_SET_CFG);
    p = out + GSPF_APM_PREFIX_BYTES;

    /* Param 1: PCM_CONVERTER -> PARAM_ID_PCM_OUTPUT_FORMAT_CFG (16 + 32 = 48 B) */
    sink_q_factor = (uint16_t)(m->sink_bits - 1u);
    gspf_put_param_hdr(p, ids->pcm_cnv_inst_id, GSPF_PID_PCM_OUT_FMT_CFG, 32u);
    gspf_put32(p + 16u, GSPF_DATA_FMT_FIXED_POINT);
    gspf_put32(p + 20u, GSPF_MEDIA_FMT_PCM);
    gspf_put32(p + 24u, 20u); /* payload_pcm_output_format_cfg(16) + 2ch + 2pad */
    gspf_put16(p + 28u, m->sink_bits);
    gspf_put16(p + 30u, GSPF_PCM_LSB_ALIGNED);
    gspf_put16(p + 32u, m->sink_bits);
    gspf_put16(p + 34u, sink_q_factor);
    gspf_put16(p + 36u, GSPF_PCM_LITTLE_ENDIAN);
    /* I2S_SINK requires PCM_DEINTERLEAVED_UNPACKED (i2s_api.h:188). */
    gspf_put16(p + 38u, GSPF_PCM_DEINTERLEAVED_UNPACKED);
    gspf_put16(p + 40u, 0u);
    gspf_put16(p + 42u, m->num_channels);
    p[44] = (uint8_t)GSPF_PCM_CH_FL;
    p[45] = (uint8_t)GSPF_PCM_CH_FR;
    p += 48u;

    /* Param 2: I2S_SINK -> PARAM_ID_I2S_INTF_CFG (16 + 12 + 4 pad = 32 B) */
    gspf_put_param_hdr(p, ids->i2s_sink_inst_id, GSPF_PID_I2S_INTF_CFG, 12u);
    gspf_put32(p + 16u, m->lpaif_type);
    gspf_put32(p + 20u, m->i2s_intf_idx);
    gspf_put16(p + 24u, m->sd_line_idx);
    gspf_put16(p + 26u, m->ws_src);
    p += 32u;

    /* Param 3: I2S_SINK -> PARAM_ID_HW_EP_MF_CFG (16 + 12 + 4 pad = 32 B) */
    gspf_put_param_hdr(p, ids->i2s_sink_inst_id, GSPF_PID_HW_EP_MF_CFG, 12u);
    gspf_put32(p + 16u, m->sample_rate);
    gspf_put16(p + 20u, m->sink_bits);
    gspf_put16(p + 22u, m->num_channels);
    gspf_put32(p + 24u, GSPF_DATA_FMT_FIXED_POINT);
    p += 32u;

    /* Param 4: I2S_SINK -> PARAM_ID_HW_EP_FRAME_SIZE_FACTOR (16 + 4 + 4 pad = 24 B) */
    gspf_put_param_hdr(p, ids->i2s_sink_inst_id, GSPF_PID_HW_EP_FRAME_SIZE, 4u);
    gspf_put32(p + 16u, (uint32_t)m->frame_size_factor);

    *pkt_len_out = GSPF_PKT_SET_CFG_BYTES;
    return GSPF_OK;
}

/* Build DATA_CMD_WR_SH_MEM_EP_MEDIA_FORMAT (0x04001001) sent directly to
 * WR_SH_MEM_EP instance ID (24B GPR header + 32B payload = 56 bytes).
 */
static inline int gspf_build_shmem_media_fmt(uint8_t *out, size_t cap,
    uint32_t shmem_inst_id, const struct gspf_media_cfg *m,
    uint32_t src_port, uint32_t token, size_t *pkt_len_out)
{
    uint8_t *p;
    uint16_t in_q_factor;

    if (!out || !pkt_len_out || !shmem_inst_id ||
        gspf_validate_media(m) != GSPF_OK ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_SHMEM_MF_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_SHMEM_MF_BYTES);
    gspf_put_gpr_hdr(out, GSPF_PKT_SHMEM_MF_BYTES,
                     src_port, shmem_inst_id, token, GSPF_OP_WR_SHMEM_MEDIA_FMT);
    p = out + GSPF_GPR_HDR_BYTES;
    in_q_factor = (uint16_t)(m->input_bits - 1u);
    gspf_put32(p + 0u, GSPF_DATA_FMT_FIXED_POINT);
    gspf_put32(p + 4u, GSPF_MEDIA_FMT_PCM);
    gspf_put32(p + 8u, 20u); /* payload_media_fmt_pcm(16) + 2ch + 2pad */
    gspf_put32(p + 12u, m->sample_rate);
    gspf_put16(p + 16u, m->input_bits);
    /* payload_media_fmt_pcm_t: uint8_t alignment (+6), uint8_t interleaved (+7). */
    p[18] = (uint8_t)GSPF_PCM_LSB_ALIGNED;
    p[19] = (uint8_t)GSPF_PCM_INTERLEAVED;
    gspf_put16(p + 20u, m->input_bits);
    gspf_put16(p + 22u, in_q_factor);
    gspf_put16(p + 24u, GSPF_PCM_LITTLE_ENDIAN);
    gspf_put16(p + 26u, m->num_channels);
    p[28] = (uint8_t)GSPF_PCM_CH_FL;
    p[29] = (uint8_t)GSPF_PCM_CH_FR;

    *pkt_len_out = GSPF_PKT_SHMEM_MF_BYTES;
    return GSPF_OK;
}

/* Build APM_CMD_SHARED_MEM_MAP_REGIONS (0x0100100C, 44 bytes).
 * Enforces 4 KiB physical address and size alignment per apm_memmap_api.h.
 */
static inline int gspf_build_shmem_map(uint8_t *out, size_t cap,
    uint64_t phys_addr, uint32_t size_bytes, uint32_t is_uncached,
    uint32_t src_port, uint32_t token, size_t *pkt_len_out)
{
    uint8_t *p;

    if (!out || !pkt_len_out || !phys_addr || !size_bytes ||
        (phys_addr & (uint64_t)(GSPF_PAGE_BYTES - 1u)) != 0ULL ||
        (size_bytes & (GSPF_PAGE_BYTES - 1u)) != 0u ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_SHMEM_MAP_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_SHMEM_MAP_BYTES);
    gspf_put_gpr_hdr(out, GSPF_PKT_SHMEM_MAP_BYTES,
                     src_port, GSPF_APM_PORT, token, GSPF_OP_SHMEM_MAP);
    p = out + GSPF_GPR_HDR_BYTES;
    gspf_put16(p + 0u, GSPF_MEM_POOL_SHMEM8_4K);
    gspf_put16(p + 2u, 1u); /* num_regions */
    gspf_put32(p + 4u, is_uncached ? GSPF_MEM_FLAG_UNCACHED : 0u);
    gspf_put32(p + 8u, (uint32_t)(phys_addr & 0xffffffffULL));
    gspf_put32(p + 12u, (uint32_t)(phys_addr >> 32));
    gspf_put32(p + 16u, size_bytes);

    *pkt_len_out = GSPF_PKT_SHMEM_MAP_BYTES;
    return GSPF_OK;
}

/* Build APM_CMD_SHARED_MEM_UNMAP_REGIONS (0x0100100D, 28 bytes). */
static inline int gspf_build_shmem_unmap(uint8_t *out, size_t cap,
    uint32_t mem_map_handle, uint32_t src_port, uint32_t token,
    size_t *pkt_len_out)
{
    if (!out || !pkt_len_out || !mem_map_handle ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_SHMEM_UNMAP_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_SHMEM_UNMAP_BYTES);
    gspf_put_gpr_hdr(out, GSPF_PKT_SHMEM_UNMAP_BYTES,
                     src_port, GSPF_APM_PORT, token, GSPF_OP_SHMEM_UNMAP);
    gspf_put32(out + GSPF_GPR_HDR_BYTES, mem_map_handle);

    *pkt_len_out = GSPF_PKT_SHMEM_UNMAP_BYTES;
    return GSPF_OK;
}

/* Build APM_CMD_GRAPH_{PREPARE,START,STOP,CLOSE} (72 bytes, 2-SG list). */
static inline int gspf_build_graph_mgmt(uint8_t *out, size_t cap,
    uint32_t opcode, const struct gspf_graph_ids *ids,
    uint32_t src_port, uint32_t token, size_t *pkt_len_out)
{
    uint8_t *p;

    if (!out || !pkt_len_out || gspf_validate_ids(ids) != GSPF_OK ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (opcode != GSPF_OP_GRAPH_PREPARE && opcode != GSPF_OP_GRAPH_START &&
        opcode != GSPF_OP_GRAPH_STOP && opcode != GSPF_OP_GRAPH_CLOSE) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_GRAPH_MGMT_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_GRAPH_MGMT_BYTES);
    gspf_put_apm_prefix(out, GSPF_PKT_GRAPH_MGMT_BYTES - GSPF_APM_PREFIX_BYTES,
                        src_port, token, opcode);
    p = out + GSPF_APM_PREFIX_BYTES;
    /* APM_PARAM_ID_SUB_GRAPH_LIST: 16B hdr + 12B body (count=2 + 2 IDs) + 4B pad */
    gspf_put_param_hdr(p, GSPF_APM_PORT, GSPF_PID_SUB_GRAPH_LIST, 12u);
    gspf_put32(p + 16u, 2u);
    gspf_put32(p + 20u, ids->stream_sg_id);
    gspf_put32(p + 24u, ids->device_sg_id);

    *pkt_len_out = GSPF_PKT_GRAPH_MGMT_BYTES;
    return GSPF_OK;
}

static inline int gspf_build_graph_prepare(uint8_t *out, size_t cap,
    const struct gspf_graph_ids *ids, uint32_t src_port, uint32_t token,
    size_t *pkt_len_out)
{
    return gspf_build_graph_mgmt(out, cap, GSPF_OP_GRAPH_PREPARE,
                                 ids, src_port, token, pkt_len_out);
}

static inline int gspf_build_graph_start(uint8_t *out, size_t cap,
    const struct gspf_graph_ids *ids, uint32_t src_port, uint32_t token,
    size_t *pkt_len_out)
{
    return gspf_build_graph_mgmt(out, cap, GSPF_OP_GRAPH_START,
                                 ids, src_port, token, pkt_len_out);
}

static inline int gspf_build_graph_stop(uint8_t *out, size_t cap,
    const struct gspf_graph_ids *ids, uint32_t src_port, uint32_t token,
    size_t *pkt_len_out)
{
    return gspf_build_graph_mgmt(out, cap, GSPF_OP_GRAPH_STOP,
                                 ids, src_port, token, pkt_len_out);
}

static inline int gspf_build_graph_close(uint8_t *out, size_t cap,
    const struct gspf_graph_ids *ids, uint32_t src_port, uint32_t token,
    size_t *pkt_len_out)
{
    return gspf_build_graph_mgmt(out, cap, GSPF_OP_GRAPH_CLOSE,
                                 ids, src_port, token, pkt_len_out);
}

/* Build DATA_CMD_WR_SH_MEM_EP_DATA_BUFFER_V2 (0x0400100A, 68 bytes).
 * Sent directly to WR_SH_MEM_EP instance ID (24B GPR hdr + 44B V2 payload).
 */
static inline int gspf_build_wr_data_buffer_v2(uint8_t *out, size_t cap,
    uint32_t shmem_inst_id, uint64_t buf_pa, uint32_t mem_map_handle,
    uint32_t buf_bytes, uint64_t timestamp_us, uint32_t flags,
    uint32_t src_port, uint32_t token, size_t *pkt_len_out)
{
    uint8_t *p;

    if (!out || !pkt_len_out || !shmem_inst_id || !buf_pa || !mem_map_handle ||
        !buf_bytes || (buf_bytes & 3u) != 0u ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_WR_BUF_V2_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_WR_BUF_V2_BYTES);
    gspf_put_gpr_hdr(out, GSPF_PKT_WR_BUF_V2_BYTES,
                     src_port, shmem_inst_id, token, GSPF_OP_WR_SHMEM_BUF_V2);
    p = out + GSPF_GPR_HDR_BYTES;
    gspf_put32(p + 0u, (uint32_t)(buf_pa & 0xffffffffULL));
    gspf_put32(p + 4u, (uint32_t)(buf_pa >> 32));
    gspf_put32(p + 8u, mem_map_handle);
    gspf_put32(p + 12u, buf_bytes);
    gspf_put32(p + 16u, (uint32_t)(timestamp_us & 0xffffffffULL));
    gspf_put32(p + 20u, (uint32_t)(timestamp_us >> 32));
    gspf_put32(p + 24u, flags);
    /* md_addr_lsw=0, md_addr_msw=0, md_map_handle=0, md_buf_size=0 (already zeroed). */

    *pkt_len_out = GSPF_PKT_WR_BUF_V2_BYTES;
    return GSPF_OK;
}

/* Build PRM_CMD_REQUEST_HW_RSC (0x0100100F, 76 B) for Secondary MI2S IBIT clock.
 * Matches OnePlusOSS SM8650 audio_prm.c:286-347 & mainline q6prm.c:112-147.
 */
static inline int gspf_build_prm_clk_req(uint8_t *out, size_t cap,
    uint32_t clk_id, uint32_t freq_hz, uint32_t clk_attri, uint32_t clk_root,
    uint32_t src_port, uint32_t token, size_t *pkt_len_out)
{
    uint8_t *p;

    if (!out || !pkt_len_out || !clk_id || !freq_hz || !clk_attri ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_PRM_CLK_REQ_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_PRM_CLK_REQ_BYTES);
    gspf_put_gpr_hdr(out, GSPF_PKT_PRM_CLK_REQ_BYTES,
                     src_port, GSPF_PRM_PORT, token, GSPF_OP_PRM_REQ_HW_RSC);
    /* In-band apm_cmd_header_t (payload_size = 36 B). */
    gspf_put32(out + 36u, GSPF_PKT_PRM_CLK_REQ_BYTES - GSPF_APM_PREFIX_BYTES);
    p = out + GSPF_APM_PREFIX_BYTES;
    /* apm_module_param_data_t: inst=PRM(2), pid=PARAM_ID_RSC_AUDIO_HW_CLK, size=20. */
    gspf_put_param_hdr(p, GSPF_PRM_PORT, GSPF_PID_PRM_AUDIO_HW_CLK, 20u);
    gspf_put32(p + 16u, 1u); /* num_clock_id = 1 */
    gspf_put32(p + 20u, clk_id);
    gspf_put32(p + 24u, freq_hz);
    gspf_put32(p + 28u, clk_attri);
    gspf_put32(p + 32u, clk_root);

    *pkt_len_out = GSPF_PKT_PRM_CLK_REQ_BYTES;
    return GSPF_OK;
}

/* Build PRM_CMD_RELEASE_HW_RSC (0x01001010, 64 B) for Secondary MI2S IBIT clock.
 * Matches OnePlusOSS SM8650 audio_prm.c:349-397 & mainline q6prm.c:149-181.
 */
static inline int gspf_build_prm_clk_rel(uint8_t *out, size_t cap,
    uint32_t clk_id, uint32_t src_port, uint32_t token, size_t *pkt_len_out)
{
    uint8_t *p;

    if (!out || !pkt_len_out || !clk_id ||
        gspf_validate_port_token(src_port, token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (cap < GSPF_PKT_PRM_CLK_REL_BYTES) {
        return GSPF_EBUF;
    }

    gspf_zero(out, GSPF_PKT_PRM_CLK_REL_BYTES);
    gspf_put_gpr_hdr(out, GSPF_PKT_PRM_CLK_REL_BYTES,
                     src_port, GSPF_PRM_PORT, token, GSPF_OP_PRM_REL_HW_RSC);
    /* In-band apm_cmd_header_t (payload_size = 24 B). */
    gspf_put32(out + 36u, GSPF_PKT_PRM_CLK_REL_BYTES - GSPF_APM_PREFIX_BYTES);
    p = out + GSPF_APM_PREFIX_BYTES;
    /* apm_module_param_data_t: inst=PRM(2), pid=PARAM_ID_RSC_AUDIO_HW_CLK, size=8. */
    gspf_put_param_hdr(p, GSPF_PRM_PORT, GSPF_PID_PRM_AUDIO_HW_CLK, 8u);
    gspf_put32(p + 16u, 1u); /* num_clock_id = 1 */
    gspf_put32(p + 20u, clk_id);

    *pkt_len_out = GSPF_PKT_PRM_CLK_REL_BYTES;
    return GSPF_OK;
}

/* ============================================================================
 * 7. GPR Response Decoders & Playback Graph Lifecycle State Machine
 * ============================================================================
 * Matches OnePlusOSS gpr-lite.c:304-365, AudioReach gsl_graph.c:262-311, and
 * Linux apr.c:262-313: supports extended GPR header sizes (hdr_size >= 6 words),
 * ignores client_data/reserved bytes, and reads payloads dynamically at pkt+hs.
 */
static inline int gspf_parse_rsp_hdr(const uint8_t *pkt, size_t len,
    size_t min_payload, uint32_t expected_src_port, unsigned allow_apm_src,
    uint32_t expected_dst_port, uint32_t expected_token, unsigned allow_zero_tok,
    uint32_t expected_opcode, size_t *hdr_bytes_out)
{
    uint32_t word0;
    size_t hs;
    uint32_t pkt_size;
    uint32_t src_port;
    uint32_t tok;

    if (!pkt || !hdr_bytes_out || len < GSPF_GPR_HDR_BYTES) {
        return GSPF_EINVAL;
    }
    word0 = gspf_le32(pkt + 0u);
    if ((word0 & 0xfu) != 0u) {
        return GSPF_EINVAL;
    }
    hs = (size_t)(((word0 >> 4) & 0xfu) * 4u);
    pkt_size = word0 >> 8;
    if (hs < GSPF_GPR_HDR_BYTES || hs > len || (size_t)pkt_size != len ||
        len - hs < min_payload) {
        return GSPF_EINVAL;
    }
    if (pkt[4] != (uint8_t)GSPF_DOMAIN_APPS ||
        pkt[5] != (uint8_t)GSPF_DOMAIN_ADSP ||
        gspf_le32(pkt + 12u) != expected_dst_port ||
        gspf_le32(pkt + 20u) != expected_opcode) {
        return GSPF_EINVAL;
    }
    src_port = gspf_le32(pkt + 8u);
    if (src_port != expected_src_port && src_port != 0u &&
        !(allow_apm_src && src_port == GSPF_APM_PORT)) {
        return GSPF_EINVAL;
    }
    tok = gspf_le32(pkt + 16u);
    if (tok != expected_token && !(allow_zero_tok && tok == 0u)) {
        return GSPF_EINVAL;
    }
    *hdr_bytes_out = hs;
    return GSPF_OK;
}

static inline int gspf_parse_basic_rsp(const uint8_t *pkt, size_t len,
    uint32_t expected_src_port, uint32_t expected_dst_port,
    uint32_t expected_token, uint32_t expected_cmd_opcode,
    uint32_t *status_out)
{
    size_t hs = 0u;
    uint32_t status;

    if (!status_out) {
        return GSPF_EINVAL;
    }
    if (gspf_parse_rsp_hdr(pkt, len, 8u, expected_src_port, 1u,
            expected_dst_port, expected_token, 1u,
            GSPF_OP_BASIC_RSP, &hs) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (gspf_le32(pkt + hs) != expected_cmd_opcode) {
        return GSPF_EINVAL;
    }
    status = gspf_le32(pkt + hs + 4u);
    *status_out = status;
    return status == 0u ? GSPF_OK : GSPF_EREMOTE;
}

static inline int gspf_parse_basic_evt_accepted(const uint8_t *pkt, size_t len,
    uint32_t expected_src_port, uint32_t expected_dst_port,
    uint32_t expected_token, uint32_t expected_cmd_opcode)
{
    size_t hs = 0u;

    if (gspf_parse_rsp_hdr(pkt, len, 4u, expected_src_port, 1u,
            expected_dst_port, expected_token, 1u,
            GSPF_OP_BASIC_EVT_ACCEPTED, &hs) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    if (expected_cmd_opcode != 0u && gspf_le32(pkt + hs) != expected_cmd_opcode) {
        return GSPF_EINVAL;
    }
    return GSPF_OK;
}

static inline int gspf_parse_prm_rsp(const uint8_t *pkt, size_t len,
    uint32_t expected_dst_port, uint32_t expected_token,
    uint32_t expected_cmd_opcode, uint32_t expected_rsp_opcode,
    uint32_t expected_param_id, uint32_t *status_out)
{
    size_t hs = 0u;
    uint32_t status;

    if (!status_out) {
        return GSPF_EINVAL;
    }
    if (gspf_parse_rsp_hdr(pkt, len, 8u, GSPF_PRM_PORT, 0u,
            expected_dst_port, expected_token, 1u,
            expected_rsp_opcode, &hs) == GSPF_OK) {
        if (gspf_le32(pkt + hs) != expected_param_id) {
            return GSPF_EINVAL;
        }
        status = gspf_le32(pkt + hs + 4u);
        *status_out = status;
        return status == 0u ? GSPF_OK : GSPF_EREMOTE;
    }
    return gspf_parse_basic_rsp(pkt, len, GSPF_PRM_PORT, expected_dst_port,
                                expected_token, expected_cmd_opcode, status_out);
}

static inline int gspf_parse_shmem_map_rsp(const uint8_t *pkt, size_t len,
    uint32_t expected_dst_port, uint32_t expected_token,
    uint32_t *mem_map_handle_out)
{
    size_t hs = 0u;
    uint32_t handle;

    if (!mem_map_handle_out) {
        return GSPF_EINVAL;
    }
    if (gspf_parse_rsp_hdr(pkt, len, 4u, GSPF_APM_PORT, 0u,
            expected_dst_port, expected_token, 0u,
            GSPF_OP_RSP_SHMEM_MAP, &hs) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    handle = gspf_le32(pkt + hs);
    if (handle == 0u) {
        return GSPF_EREMOTE;
    }
    *mem_map_handle_out = handle;
    return GSPF_OK;
}

static inline int gspf_parse_wr_done_v2_rsp(const uint8_t *pkt, size_t len,
    uint32_t shmem_inst_id, uint32_t expected_dst_port,
    uint32_t expected_token, uint64_t *buf_pa_out,
    uint32_t *mem_map_handle_out, uint32_t *status_out)
{
    size_t hs = 0u;
    uint32_t status;

    if (!buf_pa_out || !mem_map_handle_out || !status_out) {
        return GSPF_EINVAL;
    }
    if (gspf_parse_rsp_hdr(pkt, len, 32u, shmem_inst_id, 0u,
            expected_dst_port, expected_token, 0u,
            GSPF_OP_RSP_WR_SHMEM_DONE_V2, &hs) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    *buf_pa_out = (uint64_t)gspf_le32(pkt + hs + 0u) |
                  ((uint64_t)gspf_le32(pkt + hs + 4u) << 32);
    *mem_map_handle_out = gspf_le32(pkt + hs + 8u);
    status = gspf_le32(pkt + hs + 12u);
    *status_out = status;
    return status == 0u ? GSPF_OK : GSPF_EREMOTE;
}

static inline int gspf_fsm_init(struct gspf_playback_fsm *fsm,
    const struct gspf_graph_ids *ids, const struct gspf_media_cfg *media,
    uint32_t src_port, uint32_t first_token)
{
    if (!fsm || gspf_validate_port_token(src_port, first_token) != GSPF_OK) {
        return GSPF_EINVAL;
    }
    gspf_zero(fsm, sizeof(*fsm));
    if (ids) {
        if (gspf_validate_ids(ids) != GSPF_OK) {
            return GSPF_EINVAL;
        }
        fsm->ids = *ids;
    } else {
        gspf_default_ids(&fsm->ids);
    }
    if (media) {
        if (gspf_validate_media(media) != GSPF_OK) {
            return GSPF_EINVAL;
        }
        fsm->media = *media;
    } else {
        gspf_default_media(&fsm->media);
    }
    fsm->state = GSPF_ST_CLOSED;
    fsm->src_port = src_port;
    fsm->next_token = first_token;
    return GSPF_OK;
}

static inline int gspf_fsm_alloc_token(struct gspf_playback_fsm *fsm,
    uint32_t *token_out)
{
    if (!fsm || !token_out || fsm->next_token == 0u ||
        fsm->next_token == 0xffffffffu) {
        return GSPF_ESTATE;
    }
    *token_out = fsm->next_token++;
    return GSPF_OK;
}

static inline int gspf_fsm_begin_open(struct gspf_playback_fsm *fsm,
    uint8_t *pkt, size_t cap, size_t *len_out)
{
    uint32_t token = 0u;
    int rc;

    if (!fsm || fsm->state != GSPF_ST_CLOSED || fsm->pending_token != 0u) {
        return GSPF_ESTATE;
    }
    rc = gspf_fsm_alloc_token(fsm, &token);
    if (rc != GSPF_OK) {
        return rc;
    }
    rc = gspf_build_graph_open(pkt, cap, &fsm->ids, fsm->src_port, token, len_out);
    if (rc != GSPF_OK) {
        return rc;
    }
    fsm->state = GSPF_ST_OPENING;
    fsm->pending_token = token;
    fsm->pending_opcode = GSPF_OP_GRAPH_OPEN;
    fsm->pending_next_state = GSPF_ST_OPENED;
    fsm->open_possible = 1u;
    return GSPF_OK;
}

static inline int gspf_fsm_begin_config(struct gspf_playback_fsm *fsm,
    uint8_t *pkt, size_t cap, size_t *len_out)
{
    uint32_t token = 0u;
    int rc;

    if (!fsm || fsm->state != GSPF_ST_OPENED || fsm->pending_token != 0u) {
        return GSPF_ESTATE;
    }
    rc = gspf_fsm_alloc_token(fsm, &token);
    if (rc != GSPF_OK) {
        return rc;
    }
    rc = gspf_build_media_set_cfg(pkt, cap, &fsm->ids, &fsm->media,
                                  fsm->src_port, token, len_out);
    if (rc != GSPF_OK) {
        return rc;
    }
    fsm->state = GSPF_ST_CONFIGURING;
    fsm->pending_token = token;
    fsm->pending_opcode = GSPF_OP_SET_CFG;
    fsm->pending_next_state = GSPF_ST_CONFIGURED;
    return GSPF_OK;
}

static inline int gspf_fsm_begin_prepare(struct gspf_playback_fsm *fsm,
    uint8_t *pkt, size_t cap, size_t *len_out)
{
    uint32_t token = 0u;
    int rc;

    if (!fsm || fsm->state != GSPF_ST_CONFIGURED || fsm->pending_token != 0u) {
        return GSPF_ESTATE;
    }
    rc = gspf_fsm_alloc_token(fsm, &token);
    if (rc != GSPF_OK) {
        return rc;
    }
    rc = gspf_build_graph_prepare(pkt, cap, &fsm->ids, fsm->src_port, token, len_out);
    if (rc != GSPF_OK) {
        return rc;
    }
    fsm->state = GSPF_ST_PREPARING;
    fsm->pending_token = token;
    fsm->pending_opcode = GSPF_OP_GRAPH_PREPARE;
    fsm->pending_next_state = GSPF_ST_PREPARED;
    return GSPF_OK;
}

static inline int gspf_fsm_begin_start(struct gspf_playback_fsm *fsm,
    uint8_t *pkt, size_t cap, size_t *len_out)
{
    uint32_t token = 0u;
    int rc;

    if (!fsm || fsm->state != GSPF_ST_PREPARED || fsm->pending_token != 0u) {
        return GSPF_ESTATE;
    }
    rc = gspf_fsm_alloc_token(fsm, &token);
    if (rc != GSPF_OK) {
        return rc;
    }
    rc = gspf_build_graph_start(pkt, cap, &fsm->ids, fsm->src_port, token, len_out);
    if (rc != GSPF_OK) {
        return rc;
    }
    fsm->state = GSPF_ST_STARTING;
    fsm->pending_token = token;
    fsm->pending_opcode = GSPF_OP_GRAPH_START;
    fsm->pending_next_state = GSPF_ST_STARTED;
    return GSPF_OK;
}

static inline int gspf_fsm_begin_stop(struct gspf_playback_fsm *fsm,
    uint8_t *pkt, size_t cap, size_t *len_out)
{
    uint32_t token = 0u;
    int rc;

    if (!fsm || fsm->pending_token != 0u ||
        (fsm->state != GSPF_ST_STARTED && fsm->state != GSPF_ST_PREPARED)) {
        return GSPF_ESTATE;
    }
    rc = gspf_fsm_alloc_token(fsm, &token);
    if (rc != GSPF_OK) {
        return rc;
    }
    rc = gspf_build_graph_stop(pkt, cap, &fsm->ids, fsm->src_port, token, len_out);
    if (rc != GSPF_OK) {
        return rc;
    }
    fsm->state = GSPF_ST_STOPPING;
    fsm->pending_token = token;
    fsm->pending_opcode = GSPF_OP_GRAPH_STOP;
    fsm->pending_next_state = GSPF_ST_CONFIGURED;
    return GSPF_OK;
}

static inline int gspf_fsm_begin_close(struct gspf_playback_fsm *fsm,
    uint8_t *pkt, size_t cap, size_t *len_out)
{
    uint32_t token = 0u;
    int rc;

    if (!fsm || !fsm->open_possible || fsm->pending_token != 0u) {
        return GSPF_ESTATE;
    }
    rc = gspf_fsm_alloc_token(fsm, &token);
    if (rc != GSPF_OK) {
        return rc;
    }
    rc = gspf_build_graph_close(pkt, cap, &fsm->ids, fsm->src_port, token, len_out);
    if (rc != GSPF_OK) {
        return rc;
    }
    fsm->state = GSPF_ST_CLOSING;
    fsm->pending_token = token;
    fsm->pending_opcode = GSPF_OP_GRAPH_CLOSE;
    fsm->pending_next_state = GSPF_ST_CLOSED;
    return GSPF_OK;
}

static inline int gspf_fsm_submit_buffer_v2(struct gspf_playback_fsm *fsm,
    uint64_t buf_pa, uint32_t buf_bytes, uint64_t timestamp_us, uint32_t flags,
    uint8_t *pkt, size_t cap, size_t *len_out, uint32_t *token_out)
{
    uint32_t token = 0u;
    int rc;

    if (!fsm || fsm->state != GSPF_ST_STARTED || fsm->mem_map_handle == 0u) {
        return GSPF_ESTATE;
    }
    rc = gspf_fsm_alloc_token(fsm, &token);
    if (rc != GSPF_OK) {
        return rc;
    }
    rc = gspf_build_wr_data_buffer_v2(pkt, cap, fsm->ids.shmem_inst_id,
                                      buf_pa, fsm->mem_map_handle, buf_bytes,
                                      timestamp_us, flags, fsm->src_port, token,
                                      len_out);
    if (rc != GSPF_OK) {
        return rc;
    }
    fsm->bufs_submitted++;
    fsm->bufs_in_flight++;
    if (token_out) {
        *token_out = token;
    }
    return GSPF_OK;
}

static inline int gspf_fsm_on_basic_rsp(struct gspf_playback_fsm *fsm,
    const uint8_t *pkt, size_t len)
{
    uint32_t status = 0u;
    int rc;

    if (!fsm || fsm->pending_token == 0u) {
        return GSPF_ESTATE;
    }
    rc = gspf_parse_basic_rsp(pkt, len, GSPF_APM_PORT, fsm->src_port,
                              fsm->pending_token, fsm->pending_opcode, &status);
    if (rc == GSPF_EINVAL) {
        return GSPF_EINVAL;
    }
    fsm->remote_status = status;
    fsm->pending_token = 0u;
    if (rc != GSPF_OK) {
        fsm->state = GSPF_ST_FAILED;
        return GSPF_EREMOTE;
    }
    fsm->state = fsm->pending_next_state;
    if (fsm->state == GSPF_ST_CLOSED) {
        fsm->open_possible = 0u;
        fsm->bufs_in_flight = 0u;
    }
    return GSPF_OK;
}

static inline int gspf_fsm_on_wr_done_v2(struct gspf_playback_fsm *fsm,
    const uint8_t *pkt, size_t len, uint32_t expected_token,
    uint64_t *buf_pa_out)
{
    uint64_t pa = 0ULL;
    uint32_t handle = 0u;
    uint32_t status = 0u;
    int rc;

    if (!fsm || fsm->bufs_in_flight == 0u) {
        return GSPF_ESTATE;
    }
    rc = gspf_parse_wr_done_v2_rsp(pkt, len, fsm->ids.shmem_inst_id,
                                   fsm->src_port, expected_token,
                                   &pa, &handle, &status);
    if (rc == GSPF_EINVAL) {
        return GSPF_EINVAL;
    }
    if (handle != fsm->mem_map_handle) {
        return GSPF_EINVAL;
    }
    fsm->bufs_in_flight--;
    fsm->bufs_completed++;
    fsm->remote_status = status;
    if (buf_pa_out) {
        *buf_pa_out = pa;
    }
    if (rc != GSPF_OK) {
        fsm->state = GSPF_ST_FAILED;
        return GSPF_EREMOTE;
    }
    return GSPF_OK;
}

/* ============================================================================
 * 8. Pure-Integer 48 kHz Safe (-24 dBFS) Stereo 16-bit PCM Tone Generator
 * ============================================================================
 */
static inline int16_t gspf_q15_sin_quarter(unsigned idx)
{
    static const int16_t lut[65] = {
            0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
         6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
        12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
        18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
        23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
        27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
        30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
        32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
        32767
    };
    if (idx > 64u) {
        idx = 64u;
    }
    return lut[idx];
}

/* Full-wave Q15 sine (-32767..+32767) from 8-bit table index (0..255). */
static inline int16_t gspf_q15_sin_idx(unsigned idx256)
{
    unsigned p = idx256 & 255u;
    if (p < 64u) {
        return gspf_q15_sin_quarter(p);
    }
    if (p < 128u) {
        return gspf_q15_sin_quarter(128u - p);
    }
    if (p < 192u) {
        return (int16_t)(-gspf_q15_sin_quarter(p - 128u));
    }
    return (int16_t)(-gspf_q15_sin_quarter(256u - p));
}

/* Interpolated Q15 sine from 32-bit phase accumulator (zero floating point). */
static inline int16_t gspf_q15_sin_phase(uint32_t phase_acc)
{
    unsigned idx = (unsigned)(phase_acc >> 24);
    int32_t frac = (int32_t)((phase_acc >> 16) & 0xffu);
    int32_t y0 = (int32_t)gspf_q15_sin_idx(idx);
    int32_t y1 = (int32_t)gspf_q15_sin_idx((idx + 1u) & 255u);
    int32_t val = y0 + (((y1 - y0) * frac) / 256);
    if (val > 32767) {
        val = 32767;
    }
    if (val < -32767) {
        val = -32767;
    }
    return (int16_t)val;
}

/* Initialize bounded 48 kHz integer stereo test tone generator.
 * Hard-clamps peak_amp <= GSPF_TONE_SAFE_MAX_PEAK (2067 = -24.00 dBFS).
 */
static inline int gspf_tone_init(struct gspf_tone_gen *g, uint32_t freq_hz,
    uint16_t requested_peak, uint32_t total_frames, uint32_t fade_frames,
    uint16_t channel_mask)
{
    uint64_t step64;
    uint16_t peak;

    if (!g || freq_hz < GSPF_TONE_MIN_FREQ_HZ || freq_hz > GSPF_TONE_MAX_FREQ_HZ ||
        total_frames == 0u || total_frames > GSPF_TONE_MAX_FRAMES ||
        channel_mask == 0u || (channel_mask & ~GSPF_CH_MASK_STEREO) != 0u) {
        return GSPF_EINVAL;
    }
    gspf_zero(g, sizeof(*g));
    peak = requested_peak;
    if (peak == 0u || peak > GSPF_TONE_SAFE_MAX_PEAK) {
        peak = GSPF_TONE_SAFE_MAX_PEAK;
    }
    if (fade_frames > total_frames / 2u) {
        fade_frames = total_frames / 2u;
    }
    step64 = ((((uint64_t)freq_hz) << 32) + (uint64_t)(GSPF_SAMPLE_RATE_48K / 2u)) /
             (uint64_t)GSPF_SAMPLE_RATE_48K;
    g->freq_hz = freq_hz;
    g->phase_acc = 0u;
    g->phase_step = (uint32_t)step64;
    g->total_frames = total_frames;
    g->rendered_frames = 0u;
    g->fade_frames = fade_frames;
    g->peak_amp = peak;
    g->channel_mask = channel_mask;
    return GSPF_OK;
}

/* Render interleaved stereo 16-bit LE PCM frames into out_pcm (4 bytes/frame).
 * Every sample is strictly bounded within [-GSPF_TONE_SAFE_MAX_PEAK, +2067].
 */
static inline int gspf_tone_render_s16le(struct gspf_tone_gen *g,
    uint8_t *out_pcm, size_t out_bytes, uint32_t *frames_written_out)
{
    uint32_t max_frames;
    uint32_t remain;
    uint32_t count;
    uint32_t i;

    if (!g || !out_pcm || !frames_written_out || out_bytes < 4u ||
        g->peak_amp > GSPF_TONE_SAFE_MAX_PEAK || g->total_frames == 0u) {
        return GSPF_EINVAL;
    }
    if (g->rendered_frames >= g->total_frames) {
        *frames_written_out = 0u;
        return GSPF_OK;
    }
    max_frames = (out_bytes / 4u) > (size_t)GSPF_TONE_MAX_FRAMES ?
                 GSPF_TONE_MAX_FRAMES : (uint32_t)(out_bytes / 4u);
    remain = g->total_frames - g->rendered_frames;
    count = max_frames < remain ? max_frames : remain;

    for (i = 0u; i < count; i++) {
        uint32_t pos = g->rendered_frames + i;
        int32_t s_q15 = (int32_t)gspf_q15_sin_phase(g->phase_acc);
        int32_t sample = (s_q15 * (int32_t)g->peak_amp) / 32767;
        uint32_t env_num = g->fade_frames;
        int16_t s16;
        uint16_t l_val;
        uint16_t r_val;

        if (g->fade_frames > 0u) {
            uint32_t dist_end = (g->total_frames - 1u) - pos;
            if (pos < env_num) {
                env_num = pos;
            }
            if (dist_end < env_num) {
                env_num = dist_end;
            }
            if (env_num < g->fade_frames) {
                sample = (sample * (int32_t)env_num) / (int32_t)g->fade_frames;
            }
        }
        if (sample > (int32_t)GSPF_TONE_SAFE_MAX_PEAK) {
            sample = (int32_t)GSPF_TONE_SAFE_MAX_PEAK;
        }
        if (sample < -(int32_t)GSPF_TONE_SAFE_MAX_PEAK) {
            sample = -(int32_t)GSPF_TONE_SAFE_MAX_PEAK;
        }
        s16 = (int16_t)sample;
        l_val = (g->channel_mask & GSPF_CH_MASK_LEFT) ? (uint16_t)s16 : 0u;
        r_val = (g->channel_mask & GSPF_CH_MASK_RIGHT) ? (uint16_t)s16 : 0u;
        gspf_put16(out_pcm + (size_t)i * 4u, l_val);
        gspf_put16(out_pcm + (size_t)i * 4u + 2u, r_val);
        g->phase_acc += g->phase_step;
    }
    g->rendered_frames += count;
    *frames_written_out = count;
    return GSPF_OK;
}

/* ============================================================================
 * 9. Dual SIA9177 (0x6c/0x6d, id=0x5890) Safe Low-Volume Playback & Teardown
 * ============================================================================
 */
static inline int gspf_amp_chip_id_valid(uint16_t id)
{
    if (id == GSPF_AMP_ID_REVA) {
        return 1;
    }
    if (id >= GSPF_AMP_ID_REVB_MIN && id <= GSPF_AMP_ID_REVB_MAX) {
        return 1;
    }
    if (id >= GSPF_AMP_ID_REVC_MIN && id <= GSPF_AMP_ID_REVC_MAX) {
        return 1;
    }
    return 0;
}

static inline uint8_t gspf_amp_addr_for(unsigned ch)
{
    return (ch == 0u) ? (uint8_t)GSPF_AMP_ADDR_LEFT : (uint8_t)GSPF_AMP_ADDR_RIGHT;
}

static inline void gspf_amp_default_cfg(struct gspf_amp_cfg *cfg)
{
    if (!cfg) {
        return;
    }
    gspf_zero(cfg, sizeof(*cfg));
    cfg->requested_gain_pct = 20u;
    cfg->safe_gain_cap_pct = GSPF_AMP_SAFE_GAIN_CAP_PCT;
    cfg->safe_boost_max = GSPF_AMP_SAFE_BOOST_MAX;
    cfg->channel_mask = (uint8_t)GSPF_CH_MASK_STEREO;
    cfg->clear_pori = 1u;
}

static inline int gspf_amp_exec_reg_list(const struct gspf_amp_io *io,
    struct gspf_amp_state *st, uint8_t addr7,
    const struct gspf_amp_reg_op *ops, uint32_t count,
    uint16_t safe_boost_max, int enforce_boost_cap)
{
    uint32_t i;

    if (!ops && count > 0u) {
        return GSPF_EINVAL;
    }
    if (count > GSPF_AMP_MAX_PROG_STEPS) {
        return GSPF_EINVAL;
    }
    for (i = 0u; i < count; i++) {
        const struct gspf_amp_reg_op *op = &ops[i];
        uint16_t next_val = op->value;

        if (op->reg > GSPF_AMP_MAX_REG_ADDR || op->delay_us > 1000000u) {
            return GSPF_EINVAL;
        }
        if (op->is_rmw != 0u) {
            uint16_t cur = 0u;
            if (io->read_reg16(io->cookie, addr7, op->reg, &cur) != 0) {
                return GSPF_EIO;
            }
            st->i2c_reads++;
            next_val = (uint16_t)((cur & (uint16_t)(~op->mask)) | (op->value & op->mask));
        }
        if (enforce_boost_cap && op->reg == GSPF_AMP_REG_BOOST_VOLT &&
            next_val > safe_boost_max) {
            return GSPF_EGAIN_CAP;
        }
        if (io->write_reg16(io->cookie, addr7, op->reg, next_val) != 0) {
            return GSPF_EIO;
        }
        st->i2c_writes++;
        if (op->delay_us > 0u && io->delay_us) {
            if (io->delay_us(io->cookie, op->delay_us) != 0) {
                return GSPF_EIO;
            }
        }
    }
    return GSPF_OK;
}

/* Mandatory mute/standby teardown for BOTH SIA9177 channels (0x6c & 0x6d).
 * Executes soft-mute sequence (bounded retries) and unconditionally falls back
 * to active-HIGH hardware reset (GPIO 173/178 = 1 + 5000 us) on any I2C/mute
 * failure or when force_hw_reset != 0. Never leaves an amp unmuted.
 */
static inline int gspf_amp_teardown_mute(const struct gspf_amp_io *io,
    const struct gspf_amp_program *prog, struct gspf_amp_state *st,
    uint8_t channel_mask, unsigned force_hw_reset)
{
    unsigned ch;
    int overall_rc = GSPF_OK;

    if (!io || !io->read_reg16 || !io->write_reg16 || !io->set_reset || !st) {
        return GSPF_EINVAL;
    }
    st->teardown_count++;
    for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
        uint8_t bit = (uint8_t)(1u << ch);
        uint8_t addr7 = gspf_amp_addr_for(ch);
        int muted = 0;

        if ((channel_mask & bit) == 0u && (st->active_mask & bit) == 0u) {
            continue;
        }
        if (!force_hw_reset && prog && prog->mute_ops && prog->mute_count > 0u) {
            unsigned attempt;
            for (attempt = 0u; attempt < GSPF_AMP_MUTE_RETRIES; attempt++) {
                if (gspf_amp_exec_reg_list(io, st, addr7, prog->mute_ops,
                                           prog->mute_count, 0xffffu, 0) == GSPF_OK) {
                    muted = 1;
                    break;
                }
            }
        }
        if (!muted) {
            /* Guaranteed safe shutdown: assert active-HIGH hardware reset pin. */
            st->hard_reset_mask |= bit;
            if (io->set_reset(io->cookie, ch, GSPF_AMP_RST_ASSERT_LEVEL) != 0) {
                overall_rc = GSPF_EIO;
            } else {
                if (io->delay_us) {
                    (void)io->delay_us(io->cookie, GSPF_AMP_RST_DELAY_US);
                }
                if (!force_hw_reset && overall_rc == GSPF_OK) {
                    overall_rc = GSPF_EMUTE_RESET;
                }
            }
        }
        st->active_mask &= (uint8_t)(~bit);
    }
    return overall_rc;
}

/* Safe Dual SIA9177 (0x6c/0x6d) low-volume playback enable with strict
 * prerequisites, live Chip-ID check, critical-fault gate, safe_gain_cap +
 * safe_boost_max enforcement, and unconditional teardown mute on ANY error.
 */
static inline int gspf_amp_enable_safe(const struct gspf_amp_io *io,
    const struct gspf_amp_cfg *cfg, const struct gspf_amp_program *prog,
    uint32_t prerequisites, struct gspf_amp_state *st)
{
    uint32_t cap_pct;
    uint16_t boost_cap;
    unsigned ch;
    int rc = GSPF_OK;

    if (!io || !io->read_reg16 || !io->write_reg16 || !io->set_reset ||
        !cfg || !prog || !prog->enable_ops || prog->enable_count == 0u ||
        prog->enable_count > GSPF_AMP_MAX_PROG_STEPS ||
        !prog->mute_ops || prog->mute_count == 0u ||
        prog->mute_count > GSPF_AMP_MAX_PROG_STEPS || !st) {
        return GSPF_EINVAL;
    }
    if (cfg->channel_mask == 0u || (cfg->channel_mask & ~GSPF_CH_MASK_STEREO) != 0u) {
        return GSPF_EINVAL;
    }

    /* 1. Strict hardware prerequisite gate (ADSP SPF + running graph + MI2S clock). */
    if ((prerequisites & GSPF_AMP_PREREQ_ALL) != GSPF_AMP_PREREQ_ALL) {
        st->last_error = (uint32_t)GSPF_EPREREQ;
        return GSPF_EPREREQ;
    }

    /* 2. Hard safe_gain_cap & low-boost rail ceiling check BEFORE any I2C write. */
    cap_pct = cfg->safe_gain_cap_pct;
    if (cap_pct == 0u) {
        cap_pct = GSPF_AMP_SAFE_GAIN_CAP_PCT;
    } else if (cap_pct > GSPF_AMP_AUDIBLE_GAIN_CAP_PCT) {
        cap_pct = GSPF_AMP_AUDIBLE_GAIN_CAP_PCT;
    }
    if (cfg->requested_gain_pct > cap_pct) {
        st->last_error = (uint32_t)GSPF_EGAIN_CAP;
        return GSPF_EGAIN_CAP;
    }
    boost_cap = cfg->safe_boost_max;
    if (boost_cap == 0u || boost_cap > GSPF_AMP_SAFE_BOOST_MAX) {
        boost_cap = GSPF_AMP_SAFE_BOOST_MAX;
    }
    st->effective_gain_pct = (uint8_t)cfg->requested_gain_pct;

    /* 3. Pre-enable read-only verification of BOTH selected channels (0x06 + 0x08/0x0a). */
    for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
        uint8_t bit = (uint8_t)(1u << ch);
        uint8_t addr7 = gspf_amp_addr_for(ch);
        uint16_t id = 0u;
        uint16_t stat = 0u;
        uint16_t int_reg = 0u;
        uint16_t faults;

        if ((cfg->channel_mask & bit) == 0u) {
            continue;
        }
        if (io->read_reg16(io->cookie, addr7, GSPF_AMP_REG_CHIP_ID, &id) != 0) {
            st->last_error = (uint32_t)GSPF_EIO;
            return GSPF_EIO;
        }
        st->i2c_reads++;
        st->chip_id[ch] = id;
        if (!gspf_amp_chip_id_valid(id)) {
            st->last_error = (uint32_t)GSPF_EAMP_ID;
            return GSPF_EAMP_ID;
        }
        if (io->read_reg16(io->cookie, addr7, GSPF_AMP_REG_INT_STAT, &stat) != 0 ||
            io->read_reg16(io->cookie, addr7, GSPF_AMP_REG_INT_REG, &int_reg) != 0) {
            st->last_error = (uint32_t)GSPF_EIO;
            return GSPF_EIO;
        }
        st->i2c_reads += 2u;
        faults = (uint16_t)((stat & GSPF_AMP_FAULT_STAT_MASK) |
                            (int_reg & (GSPF_AMP_FAULT_STAT_MASK | GSPF_AMP_FAULT_TDMERR)));
        st->faults_before[ch] = faults;
        if ((faults & GSPF_AMP_FAULT_CRITICAL_MASK) != 0u) {
            st->last_error = (uint32_t)GSPF_EAMP_FAULT;
            return GSPF_EAMP_FAULT;
        }
    }

    /* 4. Execute bounded safe-boost-capped enable sequence per channel.
     *    ANY error unconditionally triggers gspf_amp_teardown_mute() on BOTH channels!
     */
    for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
        uint8_t bit = (uint8_t)(1u << ch);
        uint8_t addr7 = gspf_amp_addr_for(ch);
        uint16_t stat = 0u;
        uint16_t int_reg = 0u;
        uint16_t faults;

        if ((cfg->channel_mask & bit) == 0u) {
            continue;
        }
        /* Clear benign cold-boot PORI latch (observed stat=0x1 on live Ace 5) via INT_WC. */
        if (cfg->clear_pori && (st->faults_before[ch] & GSPF_AMP_FAULT_PORI) != 0u) {
            if (io->write_reg16(io->cookie, addr7, GSPF_AMP_REG_INT_WC, GSPF_AMP_FAULT_PORI) != 0) {
                rc = GSPF_EIO;
                goto fail;
            }
            st->i2c_writes++;
        }
        st->active_mask |= bit;
        rc = gspf_amp_exec_reg_list(io, st, addr7, prog->enable_ops,
                                    prog->enable_count, boost_cap, 1);
        if (rc != GSPF_OK) {
            goto fail;
        }
        /* Post-enable health check: abort & mute immediately if any critical fault latched. */
        if (io->read_reg16(io->cookie, addr7, GSPF_AMP_REG_INT_STAT, &stat) != 0 ||
            io->read_reg16(io->cookie, addr7, GSPF_AMP_REG_INT_REG, &int_reg) != 0) {
            rc = GSPF_EIO;
            goto fail;
        }
        st->i2c_reads += 2u;
        faults = (uint16_t)((stat & GSPF_AMP_FAULT_STAT_MASK) |
                            (int_reg & (GSPF_AMP_FAULT_STAT_MASK | GSPF_AMP_FAULT_TDMERR)));
        st->faults_after[ch] = faults;
        if ((faults & (GSPF_AMP_FAULT_CRITICAL_MASK | GSPF_AMP_FAULT_NOCLK)) != 0u) {
            rc = GSPF_EAMP_FAULT;
            goto fail;
        }
    }

    st->last_error = 0u;
    return GSPF_OK;

fail:
    st->last_error = (uint32_t)rc;
    (void)gspf_amp_teardown_mute(io, prog, st, cfg->channel_mask, 0u);
    return rc;
}

#endif /* GIULIA_AUDIO_SPF_PLAYBACK_H */
