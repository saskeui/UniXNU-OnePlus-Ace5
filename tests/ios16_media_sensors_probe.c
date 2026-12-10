/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11/C++14 ASan+UBSan verification for SM8650 (OnePlus Ace 5 / giulia)
 * Media & Sensors read-only hardware probe (Wave 5D):
 *   - Aperture & firmware reserved-memory span bounds + Gunyah hyp overlap guard
 *   - Iris VPU v3.3 (0x0aa00000) & VideoCC v2 (0x0aaf0000) clock/GDSC gates
 *   - CamCC v2 (0x0ade0000) & Titan 880 CPAS/CCI0..2/ICP/I2C3 clock/GDSC gates
 *   - NXP SN220T NFC QUPv3_1 SE0 I2C (0x00a80000, addr 0x28) & TLMM GPIO gates
 *   - Freestanding zero-FP status formatter (normal, cold, truncated, null)
 */
#if defined(__aarch64__)
#define GMSP_HOST_TEST 1
#endif

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/platform/giulia_media_sensors_probe.h"

struct mock_reg_entry {
    unsigned space;
    uint32_t offset;
    uint32_t value;
};

#define MOCK_MAX_REGS 128u

struct mock_hw {
    struct mock_reg_entry regs[MOCK_MAX_REGS];
    unsigned count;
    unsigned space_reads[GMSP_SPACE_COUNT];
    unsigned total_reads;
    unsigned fail_space;
    uint32_t fail_offset;
    int inject_io_fail;
};

static void mock_reset(struct mock_hw *m)
{
    memset(m, 0, sizeof(*m));
    m->fail_space = GMSP_SPACE_COUNT;
}

static void mock_set(struct mock_hw *m, unsigned space, uint32_t offset, uint32_t value)
{
    for (unsigned i = 0u; i < m->count; i++) {
        if (m->regs[i].space == space && m->regs[i].offset == offset) {
            m->regs[i].value = value;
            return;
        }
    }
    assert(m->count < MOCK_MAX_REGS);
    m->regs[m->count].space = space;
    m->regs[m->count].offset = offset;
    m->regs[m->count].value = value;
    m->count++;
}

static void mock_set_gpio(struct mock_hw *m, uint8_t gpio, uint8_t func, uint8_t oe,
    uint8_t in_lvl, uint8_t out_lvl)
{
    uint32_t off = (uint32_t)gpio * GMSP_TLMM_STRIDE;
    uint32_t cfg = ((uint32_t)(func & 0x0fu) << GMSP_TLMM_MUX_SHIFT) |
                   (oe ? GMSP_TLMM_OE_BIT : 0u) |
                   GMSP_TLMM_EGPIO_PRESENT_BIT | GMSP_TLMM_EGPIO_APPS_BIT;
    uint32_t io = (uint32_t)(in_lvl & 1u) | ((uint32_t)(out_lvl & 1u) << 1);
    mock_set(m, GMSP_SPACE_TLMM, off + GMSP_TLMM_CFG_OFF, cfg);
    mock_set(m, GMSP_SPACE_TLMM, off + GMSP_TLMM_IO_OFF, io);
}

static int mock_read32(void *cookie, unsigned space, uint32_t offset, uint32_t *val)
{
    struct mock_hw *m = (struct mock_hw *)cookie;
    assert(space < GMSP_SPACE_COUNT);
    assert(gmsp_validate_mmio_access(space, offset) == GMSP_OK);
    m->space_reads[space]++;
    m->total_reads++;
    if (m->inject_io_fail &&
        (m->fail_space == GMSP_SPACE_COUNT ||
         (m->fail_space == space && m->fail_offset == offset))) {
        return -1;
    }
    for (unsigned i = 0u; i < m->count; i++) {
        if (m->regs[i].space == space && m->regs[i].offset == offset) {
            *val = m->regs[i].value;
            return 0;
        }
    }
    *val = 0u;
    return 0;
}

static void seed_all_active_hw(struct mock_hw *m)
{
    mock_reset(m);

    /* GCC Video clocks: AHB on, XO on, AXI0 HWCG+EN, AXI1 HWCG+EN. */
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR,
             GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL | GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI1_CBCR,
             GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL | GMSP_CBCR_CLK_ENABLE);

    /* VideoCC v2 GDSCs & clocks active. */
    mock_set(m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, GMSP_GDSCR_PWR_ON);
    mock_set(m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, GMSP_GDSCR_PWR_ON);
    mock_set(m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR,
             GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL | GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CMD_RCGR, 0x00000000u);
    mock_set(m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS1C_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS1_GDSCR, GMSP_GDSCR_SW_COLLAPSE);

    /* Iris VPU v3.3 controller + core status registers. */
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_INIT, 0x1u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_STATUS,
             GMSP_IRIS_HFI_CTRL_READY | GMSP_IRIS_HFI_CTRL_PC_READY);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_QTBL_INFO, 0x1u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_INTR_STATUS, 0x0u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_INTR_MASK, 0x0u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CPU_NOC_LPI_ST, 0x4u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CORE_PWR_ST, 0x1u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CORE_CLK_CFG, 0x0u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_TZ_CPU_STATUS, 0x1u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_AON_MVP_NOC_LPI_ST, 0x4u);
    mock_set(m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_VCODEC_IDLE_STATUS0, 0x00400000u);

    /* GCC Camera clocks active. */
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR,
             GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL | GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR,
             GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL | GMSP_CBCR_CLK_ENABLE);

    /* CamCC v2 GDSCs & CBCRs active. */
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, GMSP_GDSCR_PWR_ON);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_BPS_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_IPE0_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_IFE0_GDSCR, GMSP_GDSCR_PWR_ON);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_IFE1_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_IFE2_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_FAST_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_RT_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI1_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI2_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR, GMSP_CBCR_CLK_ENABLE);

    /* Titan 880 CPAS, CCI0..2, ICP v2.1. */
    mock_set(m, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CAM_VERSION, 0x00080800u);
    mock_set(m, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CPAS_VERSION, 0x80800000u);
    mock_set(m, GMSP_SPACE_CAM_CCI0, GMSP_CAM_CCI_HW_VERSION, 0x10080000u);
    mock_set(m, GMSP_SPACE_CAM_CCI1, GMSP_CAM_CCI_HW_VERSION, 0x10080000u);
    mock_set(m, GMSP_SPACE_CAM_CCI2, GMSP_CAM_CCI_HW_VERSION, 0x10080000u);
    mock_set(m, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_SYS_STATUS,
             GMSP_CAM_ICP_STANDBYWFI_BIT | GMSP_CAM_ICP_EN_CPU_BIT);
    mock_set(m, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_DBG_STATUS, 0x1234u);

    /* Front camera QUP2 SE1 I2C3 (0x00884000). */
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_QUP2_M_AHB_CBCR, GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_QUP2_S_AHB_CBCR, GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_QUP2_S1_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE2,
             GMSP_GCC_VOTE2_QUP2_M_AHB | GMSP_GCC_VOTE2_QUP2_S_AHB | GMSP_GCC_VOTE2_QUP2_S1);
    mock_set(m, GMSP_SPACE_QUP2_WRAP, GMSP_QUPV3_HW_VER_REG, 0x20050000u);
    mock_set(m, GMSP_SPACE_CAM_I2C3, GMSP_GENI_FW_REV_RO, (GMSP_GENI_PROTO_I2C << 8) | 0x02u);
    mock_set(m, GMSP_SPACE_CAM_I2C3, GMSP_GENI_IOS, GMSP_GENI_IOS_IDLE_HIGH);
    mock_set(m, GMSP_SPACE_CAM_I2C3, GMSP_GENI_IF_DISABLE_RO, 0x1u); /* GPI-DMA mode */

    /* NFC QUP1 SE0 I2C (0x00a80000) & SN220T GPIOs. */
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_QUP1_M_AHB_CBCR, GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S_AHB_CBCR, GMSP_CBCR_CLK_OFF | GMSP_CBCR_HW_CTL);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CBCR, GMSP_CBCR_CLK_ENABLE);
    mock_set(m, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1,
             GMSP_GCC_VOTE1_QUP1_M_AHB | GMSP_GCC_VOTE1_QUP1_S_AHB | GMSP_GCC_VOTE1_QUP1_S0);
    mock_set(m, GMSP_SPACE_QUP1_WRAP, GMSP_QUPV3_HW_VER_REG, 0x20050000u);
    mock_set(m, GMSP_SPACE_NFC_I2C, GMSP_GENI_FW_REV_RO, (GMSP_GENI_PROTO_I2C << 8) | 0x03u);
    mock_set(m, GMSP_SPACE_NFC_I2C, GMSP_GENI_IOS, GMSP_GENI_IOS_IDLE_HIGH);
    mock_set(m, GMSP_SPACE_NFC_I2C, GMSP_GENI_IF_DISABLE_RO, 0x1u); /* GPI-DMA mode */

    /* TLMM Camera & NFC GPIOs. */
    mock_set_gpio(m, GMSP_CAM0_GPIO_MCLK1, 1u, 0u, 0u, 0u);
    mock_set_gpio(m, GMSP_CAM0_GPIO_RST1,  0u, 1u, 1u, 1u);
    mock_set_gpio(m, GMSP_CAM1_GPIO_MCLK2, 1u, 0u, 0u, 0u);
    mock_set_gpio(m, GMSP_CAM1_GPIO_RST2,  0u, 1u, 0u, 0u);
    mock_set_gpio(m, GMSP_CAM2_GPIO_MCLK0, 1u, 0u, 0u, 0u);
    mock_set_gpio(m, GMSP_CAM2_GPIO_RST5,  0u, 1u, 0u, 0u);
    mock_set_gpio(m, GMSP_CAM3_GPIO_MCLK4, 1u, 0u, 0u, 0u);
    mock_set_gpio(m, GMSP_CAM3_GPIO_RST4,  0u, 1u, 0u, 0u);
    mock_set_gpio(m, GMSP_CAM3_GPIO_SDA,   GMSP_CAM3_I2C_MUX, 0u, 1u, 0u);
    mock_set_gpio(m, GMSP_CAM3_GPIO_SCL,   GMSP_CAM3_I2C_MUX, 0u, 1u, 0u);

    mock_set_gpio(m, GMSP_NFC_GPIO_SDA,    GMSP_NFC_I2C_MUX, 0u, 1u, 0u);
    mock_set_gpio(m, GMSP_NFC_GPIO_SCL,    GMSP_NFC_I2C_MUX, 0u, 1u, 0u);
    mock_set_gpio(m, GMSP_NFC_GPIO_VEN,    0u, 1u, 1u, 1u);
    mock_set_gpio(m, GMSP_NFC_GPIO_CLKREQ, 0u, 0u, 0u, 0u);
    mock_set_gpio(m, GMSP_NFC_GPIO_IRQ,    0u, 0u, 0u, 0u);
    mock_set_gpio(m, GMSP_NFC_GPIO_VBAT,   0u, 0u, 1u, 0u);
}

static void test_spans_and_bounds(void)
{
    /* 1. Every verified Ace 5 aperture and reserved firmware region passes validation. */
    for (unsigned s = 0u; s < GMSP_SPACE_COUNT; s++) {
        const struct gmsp_aperture_info *a = gmsp_aperture_desc(s);
        assert(a != NULL && a->space == s);
        assert(gmsp_validate_phys_span(a->phys, a->bytes) == GMSP_OK);
        assert(gmsp_validate_mmio_access(s, 0u) == GMSP_OK);
        assert(gmsp_validate_mmio_access(s, a->bytes - 4u) == GMSP_OK);
        assert(gmsp_validate_mmio_access(s, a->bytes) == GMSP_E_BOUNDS);
        assert(gmsp_validate_mmio_access(s, a->bytes - 2u) == GMSP_E_BOUNDS);
        assert(gmsp_validate_mmio_access(s, 1u) == GMSP_E_BOUNDS);
    }
    assert(gmsp_aperture_desc(GMSP_SPACE_COUNT) == NULL);
    assert(gmsp_validate_mmio_access(GMSP_SPACE_COUNT, 0u) == GMSP_E_BOUNDS);

    for (unsigned i = 0u; i < GMSP_FW_REGION_COUNT; i++) {
        const struct gmsp_fw_region_info *fw = gmsp_fw_region_desc(i);
        assert(fw != NULL);
        assert(gmsp_validate_phys_span(fw->phys, fw->bytes) == GMSP_OK);
    }
    assert(gmsp_fw_region_desc(GMSP_FW_REGION_COUNT) == NULL);
    assert(gmsp_fw_region_desc(0u)->phys == UINT64_C(0x9bb00000) &&
           gmsp_fw_region_desc(0u)->pas_id == 9u);
    assert(gmsp_fw_region_desc(1u)->phys == UINT64_C(0x9b300000) &&
           gmsp_fw_region_desc(1u)->pas_id == 33u);

    /* 2. Gunyah hyp [0x80000000, 0x80e00000) & cpusys_vm [0x80e00000, 0x81200000) REJECTED! */
    assert(gmsp_validate_phys_span(UINT64_C(0x80000000), 0x1000u) == GMSP_E_HYP_OVERLAP);
    assert(gmsp_validate_phys_span(UINT64_C(0x80900000), 0x200000u) == GMSP_E_HYP_OVERLAP);
    assert(gmsp_validate_phys_span(UINT64_C(0x7ffff000), 0x2000u) == GMSP_E_HYP_OVERLAP);
    assert(gmsp_validate_phys_span(UINT64_C(0x80dff000), 0x2000u) == GMSP_E_HYP_OVERLAP);
    assert(gmsp_validate_phys_span(UINT64_C(0x80e00000), 0x1000u) == GMSP_E_HYP_OVERLAP);
    assert(gmsp_validate_phys_span(UINT64_C(0x811ff000), 0x2000u) == GMSP_E_HYP_OVERLAP);
    assert(gmsp_validate_phys_span(UINT64_C(0x81200000), 0x1000u) == GMSP_OK);

    /* 3. Bad args: zero phys, zero len, unaligned phys, u64 wrap overflow. */
    assert(gmsp_validate_phys_span(UINT64_C(0), 0x1000u) == GMSP_E_ARG);
    assert(gmsp_validate_phys_span(UINT64_C(0x0aa00000), 0u) == GMSP_E_ARG);
    assert(gmsp_validate_phys_span(UINT64_C(0x0aa00004), 0x1000u) == GMSP_E_ARG);
    assert(gmsp_validate_phys_span(UINT64_C(0xfffffffffffff000), 0x2000u) == GMSP_E_ARG);
}

static void test_iris_vpu_gates(void)
{
    struct mock_hw m;
    struct gmsp_mmio_ro_io io = { &m, mock_read32 };
    struct gmsp_iris_report r;
    uint32_t reads = 0u;

    /* 1. GCC video AHB clock OFF -> ZERO reads to VideoCC and ZERO reads to Iris VPU. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    assert(gmsp_probe_iris_vpu_ro(&io, &r, &reads) == GMSP_E_CLOCK_OFF);
    assert(r.stage == GMSP_STAGE_GCC_OFF && r.gcc_ahb_on == 0u && r.videocc_probed == 0u);
    assert(m.space_reads[GMSP_SPACE_VIDEOCC] == 0u);
    assert(m.space_reads[GMSP_SPACE_IRIS_VPU] == 0u);

    /* 2. VideoCC mvs0c GDSC collapsed (SW_COLLAPSE=1) -> ZERO reads to Iris VPU. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    assert(gmsp_probe_iris_vpu_ro(&io, &r, &reads) == GMSP_E_GDSC_OFF);
    assert(r.stage == GMSP_STAGE_GDSC_OFF && r.videocc_probed == 1u && r.mvs0c_gdsc_on == 0u);
    assert(m.space_reads[GMSP_SPACE_VIDEOCC] > 0u);
    assert(m.space_reads[GMSP_SPACE_IRIS_VPU] == 0u);

    /* 3. VideoCC mvs0c GDSC SW_COLLAPSE=0 but PWR_ON=0 -> still GDSC OFF, ZERO VPU reads. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, 0x0u);
    assert(gmsp_probe_iris_vpu_ro(&io, &r, &reads) == GMSP_E_GDSC_OFF);
    assert(r.mvs0c_gdsc_on == 0u && m.space_reads[GMSP_SPACE_IRIS_VPU] == 0u);

    /* 4. mvs0c GDSC ON, mvs0c CBCR OFF -> CLK_OFF, ZERO VPU reads. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, GMSP_CBCR_CLK_OFF);
    assert(gmsp_probe_iris_vpu_ro(&io, &r, &reads) == GMSP_E_CLOCK_OFF);
    assert(r.stage == GMSP_STAGE_CLK_OFF && r.mvs0c_clk_on == 0u);
    assert(m.space_reads[GMSP_SPACE_IRIS_VPU] == 0u);

    /* 5. mvs0c GDSC+clk ON, gcc_video_axi0 OFF -> CLK_OFF, ZERO VPU reads. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR, GMSP_CBCR_CLK_OFF);
    assert(gmsp_probe_iris_vpu_ro(&io, &r, &reads) == GMSP_E_CLOCK_OFF);
    assert(r.stage == GMSP_STAGE_CLK_OFF && r.gcc_axi0_on == 0u);
    assert(m.space_reads[GMSP_SPACE_IRIS_VPU] == 0u);

    /* 6. Controller mvs0c ON, core mvs0 GDSC OFF -> PARTIAL (10 ctl reads, 0 core reads). */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    assert(gmsp_probe_iris_vpu_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.stage == GMSP_STAGE_PARTIAL && r.ctl_probed == 1u && r.core_probed == 0u);
    assert(r.fw_ready == 1u && r.fw_fatal == 0u && r.cpu_wfi == 1u);
    assert(m.space_reads[GMSP_SPACE_IRIS_VPU] == 10u);

    /* 7. Full Iris VPU power -> PROBED (11 VPU reads including VCODEC_SS_IDLE_STATUS0). */
    seed_all_active_hw(&m);
    assert(gmsp_probe_iris_vpu_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.stage == GMSP_STAGE_PROBED && r.ctl_probed == 1u && r.core_probed == 1u);
    assert(r.vcodec_idle_status0 == 0x00400000u && m.space_reads[GMSP_SPACE_IRIS_VPU] == 11u);

    /* 8. Bus error 0xffffffff on ctrl_status caught cleanly. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_STATUS, 0xffffffffu);
    assert(gmsp_probe_iris_vpu_ro(&io, &r, &reads) == GMSP_E_IO);
    assert(r.stage == GMSP_STAGE_IO_ERROR && r.ctl_probed == 0u);
}

static void test_camera_isp_gates(void)
{
    struct mock_hw m;
    struct gmsp_mmio_ro_io io = { &m, mock_read32 };
    struct gmsp_camera_report r;
    uint32_t reads = 0u;

    /* 1. GCC camera AHB OFF -> ZERO reads to CamCC / CPAS / CCI / ICP; TLMM still read. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    assert(gmsp_probe_camera_ro(&io, &r, &reads) == GMSP_E_CLOCK_OFF);
    assert(r.stage == GMSP_STAGE_GCC_OFF && r.camcc_probed == 0u);
    assert(m.space_reads[GMSP_SPACE_CAMCC] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_CPAS] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_CCI0] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_ICP] == 0u);
    assert(r.sensor_mclk[0].valid == 1u && r.sensor_mclk[0].gpio == GMSP_CAM0_GPIO_MCLK1);
    assert(r.sensor_rst[3].valid == 1u && r.sensor_rst[3].gpio == GMSP_CAM3_GPIO_RST4);

    /* 2. CamCC titan_top_gdsc OFF -> ZERO reads to CPAS / CCI / ICP. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    assert(gmsp_probe_camera_ro(&io, &r, &reads) == GMSP_E_GDSC_OFF);
    assert(r.stage == GMSP_STAGE_GDSC_OFF && r.camcc_probed == 1u && r.titan_gdsc_on == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_CPAS] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_CCI0] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_ICP] == 0u);

    /* 3. Titan GDSC ON, CPAS AHB clk OFF -> CLK_OFF, ZERO CPAS/CCI/ICP reads. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    assert(gmsp_probe_camera_ro(&io, &r, &reads) == GMSP_E_CLOCK_OFF);
    assert(r.stage == GMSP_STAGE_CLK_OFF && r.cpas_clks_on == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_CPAS] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_CCI0] == 0u);

    /* 4. Selective gating: CPAS + CCI0 ON; CCI1, CCI2, ICP OFF. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI1_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI2_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR, GMSP_CBCR_CLK_OFF);
    assert(gmsp_probe_camera_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.stage == GMSP_STAGE_PROBED && r.cpas_probed == 1u);
    assert(r.cam_major == 8u && r.cam_minor == 8u && r.cam_incr == 0u);
    assert(r.cpas_major == 8u && r.cpas_minor == 128u && r.cpas_incr == 0u);
    assert(r.cci[0].probed == 1u && r.cci[0].hw_version == 0x10080000u);
    assert(r.cci[1].probed == 0u && m.space_reads[GMSP_SPACE_CAM_CCI1] == 0u);
    assert(r.cci[2].probed == 0u && m.space_reads[GMSP_SPACE_CAM_CCI2] == 0u);
    assert(r.icp_probed == 0u && m.space_reads[GMSP_SPACE_CAM_ICP] == 0u);

    /* 5. Full camera subsystem active: CPAS + CCI0..2 + ICP v2.1 + Front-Cam QUP2 SE1 I2C3. */
    seed_all_active_hw(&m);
    assert(gmsp_probe_camera_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.icp_probed == 1u && r.icp_standby_wfi == 1u && r.icp_cpu_enabled == 1u);
    assert(r.cci[0].probed == 1u && r.cci[1].probed == 1u && r.cci[2].probed == 1u);
    assert(r.front_i2c3.stage == GMSP_STAGE_PROBED && r.front_i2c3.proto_is_i2c == 1u);
    assert(r.front_i2c3.bus_idle == 1u && r.front_i2c3.lines_idle_high == 1u);
    assert(r.front_sda.func_sel == GMSP_CAM3_I2C_MUX && r.front_scl.func_sel == GMSP_CAM3_I2C_MUX);
}

static void test_nfc_sn220t_gates(void)
{
    struct mock_hw m;
    struct gmsp_mmio_ro_io io = { &m, mock_read32 };
    struct gmsp_nfc_report r;
    uint32_t reads = 0u;

    /* 1. All gates healthy -> GMSP_NFC_GATE_OK == 0 (even in GPI-DMA mode fifo_enabled=0). */
    seed_all_active_hw(&m);
    assert(gmsp_probe_nfc_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.geni.stage == GMSP_STAGE_PROBED && r.geni.clocks_ok == 1u);
    assert(r.geni.proto_is_i2c == 1u && r.geni.bus_idle == 1u && r.geni.lines_idle_high == 1u);
    assert(r.geni.fifo_enabled == 0u); /* honest GPI-DMA report */
    assert(r.ven_high == 1u && r.irq_high == 0u && r.vbat_high == 1u);
    assert(r.i2c_gate_mask == GMSP_NFC_GATE_OK);

    /* 2. Missing APCS_VOTE1 on HWCG m_ahb -> CLK_OFF, ZERO reads to QUP1/NFC_I2C. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1,
             GMSP_GCC_VOTE1_QUP1_S_AHB | GMSP_GCC_VOTE1_QUP1_S0);
    assert(gmsp_probe_nfc_ro(&io, &r, &reads) == GMSP_E_CLOCK_OFF);
    assert(r.geni.stage == GMSP_STAGE_CLK_OFF && r.geni.m_ahb_on == 0u);
    assert(m.space_reads[GMSP_SPACE_QUP1_WRAP] == 0u);
    assert(m.space_reads[GMSP_SPACE_NFC_I2C] == 0u);
    assert((r.i2c_gate_mask & GMSP_NFC_GATE_CLOCK_OFF) != 0u);
    assert((r.i2c_gate_mask & GMSP_NFC_GATE_NOT_PROBED) != 0u);

    /* 3. Non-I2C protocol loaded (SPI=1) -> GMSP_NFC_GATE_NOT_I2C. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_NFC_I2C, GMSP_GENI_FW_REV_RO, (1u << 8) | 0x01u);
    assert(gmsp_probe_nfc_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.i2c_gate_mask == GMSP_NFC_GATE_NOT_I2C);

    /* 4. Bus busy -> GMSP_NFC_GATE_BUS_BUSY. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_NFC_I2C, GMSP_GENI_STATUS, 0x1u);
    assert(gmsp_probe_nfc_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.i2c_gate_mask == GMSP_NFC_GATE_BUS_BUSY);

    /* 5. SDA/SCL stuck low -> GMSP_NFC_GATE_LINES_LOW. */
    seed_all_active_hw(&m);
    mock_set(&m, GMSP_SPACE_NFC_I2C, GMSP_GENI_IOS, 0x1u);
    assert(gmsp_probe_nfc_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.i2c_gate_mask == GMSP_NFC_GATE_LINES_LOW);

    /* 6. Pinmux wrong (GPIO 32 mux=0 instead of 1) -> GMSP_NFC_GATE_PINMUX_BAD. */
    seed_all_active_hw(&m);
    mock_set_gpio(&m, GMSP_NFC_GPIO_SDA, 0u, 0u, 1u, 0u);
    assert(gmsp_probe_nfc_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.i2c_gate_mask == GMSP_NFC_GATE_PINMUX_BAD);

    /* 7. VEN GPIO 34 low (SN220T powered down) -> GMSP_NFC_GATE_VEN_LOW. */
    seed_all_active_hw(&m);
    mock_set_gpio(&m, GMSP_NFC_GPIO_VEN, 0u, 1u, 0u, 0u);
    assert(gmsp_probe_nfc_ro(&io, &r, &reads) == GMSP_OK);
    assert(r.ven_high == 0u && r.i2c_gate_mask == GMSP_NFC_GATE_VEN_LOW);

    /* 8. NULL pointer safety. */
    assert(gmsp_nfc_ready_for_i2c_probe(NULL) == GMSP_NFC_GATE_NOT_PROBED);
}

static void test_combined_and_formatter(void)
{
    struct mock_hw m;
    struct gmsp_mmio_ro_io io = { &m, mock_read32 };
    struct gmsp_report rep;
    char buf[512];

    /* 1. Full active snapshot + zero writes proof. */
    seed_all_active_hw(&m);
    assert(gmsp_probe_all_ro(&io, &rep) == GMSP_OK);
    assert(rep.mmio_writes == 0u && rep.mmio_reads == m.total_reads && rep.mmio_reads > 50u);

    size_t n = giulia_media_sensors_format_status(&rep, buf, sizeof(buf));
    assert(n > 60u && n < sizeof(buf) && buf[n] == '\0');
    assert(strstr(buf, "GIULIA MEDIA: iris(st=probed,ahb=1,mvs0c=1,mvs0=1,fw=1)") != NULL);
    assert(strstr(buf, "cam(st=probed,ahb=1,titan=1,ver=8.8.0,icp=1,i2c3=1)") != NULL);
    assert(strstr(buf, "nfc(st=probed,i2c=1,ven=1,irq=0,gate=0x0)") != NULL);
    assert(strstr(buf, "writes=0") != NULL);

    /* 2. Cold boot state (all media/camera/NFC clocks & GDSCs off). */
    mock_reset(&m);
    mock_set(&m, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m, GMSP_SPACE_GCC, GMSP_GCC_QUP1_M_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m, GMSP_SPACE_GCC, GMSP_GCC_QUP2_M_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    assert(gmsp_probe_all_ro(&io, &rep) == GMSP_OK);
    assert(rep.mmio_writes == 0u);
    assert(m.space_reads[GMSP_SPACE_VIDEOCC] == 0u);
    assert(m.space_reads[GMSP_SPACE_IRIS_VPU] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAMCC] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_CPAS] == 0u);
    assert(m.space_reads[GMSP_SPACE_NFC_I2C] == 0u);
    assert(m.space_reads[GMSP_SPACE_CAM_I2C3] == 0u);

    n = giulia_media_sensors_format_status(&rep, buf, sizeof(buf));
    assert(strstr(buf, "iris(st=gcc-off,ahb=0,mvs0c=0,mvs0=0,fw=0)") != NULL);
    assert(strstr(buf, "cam(st=gcc-off,ahb=0,titan=0,ver=-,icp=0,i2c3=0)") != NULL);
    assert(strstr(buf, "nfc(st=clk-off,i2c=0,ven=0,irq=0,") != NULL);
    assert(strstr(buf, "writes=0") != NULL);

    /* 3. Truncation, cap=1, cap=0, and NULL report edge cases. */
    char tiny[16];
    size_t tn = giulia_media_sensors_format_status(&rep, tiny, sizeof(tiny));
    assert(tn == 15u && tiny[15] == '\0');
    char one[1];
    assert(giulia_media_sensors_format_status(&rep, one, sizeof(one)) == 0u && one[0] == '\0');
    assert(giulia_media_sensors_format_status(&rep, tiny, 0u) == 0u);
    assert(giulia_media_sensors_format_status(NULL, buf, sizeof(buf)) > 0u);
    assert(strstr(buf, "error=null writes=0") != NULL);

    /* 4. Transport IO error handled cleanly without crash. */
    seed_all_active_hw(&m);
    m.inject_io_fail = 1;
    assert(gmsp_probe_all_ro(&io, &rep) == GMSP_OK);
    assert(rep.iris.stage == GMSP_STAGE_IO_ERROR);
    assert(rep.camera.stage == GMSP_STAGE_IO_ERROR);
    assert(rep.nfc.geni.stage == GMSP_STAGE_IO_ERROR);
    assert(rep.mmio_writes == 0u);

    /* 5. NULL io / NULL report arguments. */
    assert(gmsp_probe_all_ro(NULL, &rep) == GMSP_E_ARG && rep.mmio_writes == 0u);
    assert(gmsp_probe_all_ro(&io, NULL) == GMSP_E_ARG);
}

int main(void)
{
    test_spans_and_bounds();
    test_iris_vpu_gates();
    test_camera_isp_gates();
    test_nfc_sn220t_gates();
    test_combined_and_formatter();
    puts("ios16_media_sensors_probe: ALL PASS");
    return 0;
}
