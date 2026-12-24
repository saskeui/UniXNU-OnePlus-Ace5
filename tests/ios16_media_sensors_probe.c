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

    /* TZ-reserved TLMM GPIOs {36, 37, 38, 39, 74} MUST be rejected! */
    assert(gmsp_gpio_is_tz_reserved(35u) == 0);
    assert(gmsp_gpio_is_tz_reserved(36u) == 1);
    assert(gmsp_gpio_is_tz_reserved(37u) == 1);
    assert(gmsp_gpio_is_tz_reserved(38u) == 1);
    assert(gmsp_gpio_is_tz_reserved(39u) == 1);
    assert(gmsp_gpio_is_tz_reserved(40u) == 0);
    assert(gmsp_gpio_is_tz_reserved(73u) == 0);
    assert(gmsp_gpio_is_tz_reserved(74u) == 1);
    assert(gmsp_gpio_is_tz_reserved(75u) == 0);
    assert(gmsp_validate_mmio_access(GMSP_SPACE_TLMM, 36u * GMSP_TLMM_STRIDE) == GMSP_E_TZ_GPIO);
    assert(gmsp_validate_mmio_access(GMSP_SPACE_TLMM, 39u * GMSP_TLMM_STRIDE + 4u) == GMSP_E_TZ_GPIO);
    assert(gmsp_validate_mmio_access(GMSP_SPACE_TLMM, 74u * GMSP_TLMM_STRIDE) == GMSP_E_TZ_GPIO);
    assert(gmsp_validate_mmio_access(GMSP_SPACE_TLMM, 75u * GMSP_TLMM_STRIDE) == GMSP_OK);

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

/* ============================================================================
 * Wave 8D Live Opt-In Probe Unit Tests (NFC SN220T GENI FIFO + Open-Drain GPIO
 * fallback + VideoCC/Iris VPU v3.3 clock/GDSC/version/restore).
 * ============================================================================ */

struct mock_live_hw {
    struct mock_hw base;
    /* NFC GENI FIFO simulation */
    uint8_t nfc_tx[32];
    uint32_t nfc_tx_len;
    uint32_t nfc_tx_expect;
    uint32_t nfc_rx_expect;
    uint8_t nfc_rsp_pkt[32];
    uint32_t nfc_rsp_len;
    uint8_t nfc_ntf_pkt[32];
    uint32_t nfc_ntf_len;
    uint32_t nfc_rx_phase; /* 0=rsp hdr, 1=rsp pay, 2=ntf hdr, 3=ntf pay */
    uint32_t nfc_rx_fifo[8];
    uint32_t nfc_rx_fifo_cnt;
    uint32_t nfc_rx_fifo_pos;
    int nfc_inject_nack;
    int nfc_standby_nacks_left;
    int nfc_require_ven_reset;
    int nfc_ven_saw_low;
    int nfc_inject_timeout;
    /* Open-drain GPIO-I2C bitbang state machine */
    uint8_t od_prev_sda;
    uint8_t od_prev_scl;
    uint8_t od_in_frame;
    uint8_t od_is_read;
    uint8_t od_bit;
    uint8_t od_cur_byte;
    uint8_t od_byte_idx;
    uint8_t od_slave_sda_low;
    uint8_t od_tx_bytes[32];
    uint32_t od_tx_cnt;
    uint8_t od_rx_src[32];
    uint32_t od_rx_src_len;
    uint32_t od_rx_src_pos;
    uint32_t od_out_high_violations;
    /* VideoCC / Iris VPU & CamCC / Titan 880 GDSC simulation */
    int vpu_mvs0c_allow_pwron;
    int cam_titan_allow_pwron;
    uint32_t writes_iris;
    uint32_t writes_cam_hw;
    uint32_t total_writes;
    uint32_t delays_us;
};

static uint32_t mock_live_get(const struct mock_live_hw *m, unsigned space, uint32_t off)
{
    for (unsigned i = 0u; i < m->base.count; i++) {
        if (m->base.regs[i].space == space && m->base.regs[i].offset == off) {
            return m->base.regs[i].value;
        }
    }
    return 0u;
}

static void mock_live_load_od_rx(struct mock_live_hw *m)
{
    if (m->nfc_rx_phase == 0u) {
        memcpy(m->od_rx_src, m->nfc_rsp_pkt, 3u);
        m->od_rx_src_len = 3u;
        m->nfc_rx_phase = 1u;
    } else if (m->nfc_rx_phase == 1u) {
        uint32_t plen = (m->nfc_rsp_len > 3u) ? (m->nfc_rsp_len - 3u) : 0u;
        memcpy(m->od_rx_src, &m->nfc_rsp_pkt[3], plen);
        m->od_rx_src_len = plen;
        m->nfc_rx_phase = 2u;
        /* Raise IRQ again if NTF queued (NCI 2.0). */
        mock_set_gpio(&m->base, GMSP_NFC_GPIO_IRQ, 0u, 0u, (m->nfc_ntf_len > 0u) ? 1u : 0u, 0u);
    } else if (m->nfc_rx_phase == 2u) {
        memcpy(m->od_rx_src, m->nfc_ntf_pkt, 3u);
        m->od_rx_src_len = 3u;
        m->nfc_rx_phase = 3u;
    } else {
        uint32_t plen = (m->nfc_ntf_len > 3u) ? (m->nfc_ntf_len - 3u) : 0u;
        memcpy(m->od_rx_src, &m->nfc_ntf_pkt[3], plen);
        m->od_rx_src_len = plen;
        mock_set_gpio(&m->base, GMSP_NFC_GPIO_IRQ, 0u, 0u, 0u, 0u);
    }
    m->od_rx_src_pos = 0u;
}

static void mock_live_od_step(struct mock_live_hw *m)
{
    uint32_t sda_cfg = mock_live_get(m, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF);
    uint32_t scl_cfg = mock_live_get(m, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF);
    uint32_t sda_io = mock_live_get(m, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF);
    uint32_t scl_io = mock_live_get(m, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF);
    uint8_t host_sda = ((sda_cfg & GMSP_TLMM_OE_BIT) != 0u) ? 0u : 1u;
    uint8_t host_scl = ((scl_cfg & GMSP_TLMM_OE_BIT) != 0u) ? 0u : 1u;

    /* Open-drain invariant: when OE=1 in GPIO mode, OUT must NEVER be 1! */
    if (((sda_cfg & GMSP_TLMM_OE_BIT) != 0u && (sda_io & GMSP_TLMM_IO_OUT_BIT) != 0u) ||
        ((scl_cfg & GMSP_TLMM_OE_BIT) != 0u && (scl_io & GMSP_TLMM_IO_OUT_BIT) != 0u)) {
        m->od_out_high_violations++;
    }

    if (host_scl == 1u && m->od_prev_scl == 1u) {
        if (m->od_prev_sda == 1u && host_sda == 0u) {
            /* START */
            m->od_in_frame = 1u;
            m->od_bit = 0u;
            m->od_cur_byte = 0u;
            m->od_byte_idx = 0u;
            m->od_is_read = 0u;
            m->od_slave_sda_low = 0u;
        } else if (m->od_prev_sda == 0u && host_sda == 1u) {
            /* STOP */
            if (m->od_in_frame && !m->od_is_read && m->od_tx_cnt >= 4u) {
                mock_set_gpio(&m->base, GMSP_NFC_GPIO_IRQ, 0u, 0u, 1u, 0u);
            }
            m->od_in_frame = 0u;
            m->od_slave_sda_low = 0u;
        }
    } else if (m->od_in_frame && m->od_prev_scl == 0u && host_scl == 1u) {
        /* Rising edge of SCL */
        if (m->od_byte_idx == 0u) {
            if (m->od_bit < 8u) {
                m->od_cur_byte = (uint8_t)((m->od_cur_byte << 1) | host_sda);
                m->od_bit++;
            } else {
                /* ACK phase done on rising edge */
                m->od_bit = 0u;
                m->od_byte_idx = 1u;
                if (m->od_is_read) {
                    mock_live_load_od_rx(m);
                }
            }
        } else if (!m->od_is_read) {
            if (m->od_bit < 8u) {
                m->od_cur_byte = (uint8_t)((m->od_cur_byte << 1) | host_sda);
                m->od_bit++;
            } else {
                m->od_bit = 0u;
                m->od_byte_idx++;
            }
        } else {
            if (m->od_bit < 8u) {
                m->od_bit++;
            } else {
                m->od_bit = 0u;
                m->od_rx_src_pos++;
                m->od_byte_idx++;
            }
        }
    } else if (m->od_in_frame && m->od_prev_scl == 1u && host_scl == 0u) {
        /* Falling edge of SCL: drive slave ACK or read data bit */
        m->od_slave_sda_low = 0u;
        if (m->od_byte_idx == 0u && m->od_bit == 8u) {
            uint8_t addr7 = (uint8_t)(m->od_cur_byte >> 1);
            m->od_is_read = (uint8_t)(m->od_cur_byte & 1u);
            if (addr7 == GMSP_NFC_I2C_ADDR && !m->nfc_inject_nack) {
                m->od_slave_sda_low = 1u; /* ACK */
            }
        } else if (!m->od_is_read && m->od_byte_idx > 0u && m->od_bit == 8u) {
            if (m->od_tx_cnt < sizeof(m->od_tx_bytes)) {
                m->od_tx_bytes[m->od_tx_cnt++] = m->od_cur_byte;
            }
            m->od_cur_byte = 0u;
            m->od_slave_sda_low = 1u; /* ACK data byte */
        } else if (m->od_is_read && m->od_byte_idx > 0u && m->od_bit < 8u) {
            uint8_t b = (m->od_rx_src_pos < m->od_rx_src_len) ? m->od_rx_src[m->od_rx_src_pos] : 0xffu;
            uint8_t bit_val = (uint8_t)((b >> (7u - m->od_bit)) & 1u);
            m->od_slave_sda_low = (uint8_t)(bit_val == 0u);
        }
    }

    m->od_prev_sda = host_sda;
    m->od_prev_scl = host_scl;
    /* Update observed TLMM IN bits (open-drain wired-AND). */
    uint8_t eff_sda = (host_sda && !m->od_slave_sda_low) ? 1u : 0u;
    mock_set(&m->base, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
             (sda_io & ~1u) | (uint32_t)eff_sda);
    mock_set(&m->base, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
             (scl_io & ~1u) | (uint32_t)host_scl);
}

static int mock_live_read32(void *cookie, unsigned space, uint32_t offset, uint32_t *val)
{
    struct mock_live_hw *m = (struct mock_live_hw *)cookie;
    if (space == GMSP_SPACE_NFC_I2C && offset == GMSP_GENI_RX_FIFO) {
        if (m->nfc_rx_fifo_pos < m->nfc_rx_fifo_cnt) {
            *val = m->nfc_rx_fifo[m->nfc_rx_fifo_pos++];
            mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_FIFO_STATUS,
                     m->nfc_rx_fifo_cnt - m->nfc_rx_fifo_pos);
            return 0;
        }
        *val = 0u;
        return 0;
    }
    return mock_read32(&m->base, space, offset, val);
}

static int mock_live_write32(void *cookie, unsigned space, uint32_t offset, uint32_t value)
{
    struct mock_live_hw *m = (struct mock_live_hw *)cookie;
    assert(gmsp_validate_mmio_access(space, offset) == GMSP_OK);
    m->total_writes++;
    if (space == GMSP_SPACE_IRIS_VPU) {
        m->writes_iris++;
    }
    if (space == GMSP_SPACE_CAM_CPAS || space == GMSP_SPACE_CAM_ICP ||
        space == GMSP_SPACE_CAM_CCI0) {
        m->writes_cam_hw++;
    }
    mock_set(&m->base, space, offset, value);

    /* GCC reactive state: QUP1 S0 vote/RCG + VIDEO AHB/XO/AXI0 CBCRs */
    if (space == GMSP_SPACE_GCC && offset == GMSP_GCC_QUP1_S0_CMD_RCGR) {
        mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CMD_RCGR, value & ~GMSP_RCG_CMD_UPDATE);
    } else if (space == GMSP_SPACE_GCC && offset == GMSP_GCC_APCS_VOTE1) {
        uint32_t s0 = (value & GMSP_GCC_VOTE1_QUP1_S0) ? GMSP_CBCR_CLK_ENABLE : (GMSP_CBCR_CLK_OFF | 0x4000u);
        mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CBCR, s0);
    } else if (space == GMSP_SPACE_GCC &&
               (offset == GMSP_GCC_VIDEO_AHB_CBCR || offset == GMSP_GCC_VIDEO_XO_CBCR ||
                offset == GMSP_GCC_VIDEO_AXI0_CBCR || offset == GMSP_GCC_CAM_AHB_CBCR ||
                offset == GMSP_GCC_CAM_XO_CBCR || offset == GMSP_GCC_CAM_HF_AXI_CBCR ||
                offset == GMSP_GCC_CAM_SF_AXI_CBCR)) {
        if ((value & GMSP_CBCR_CLK_ENABLE) != 0u) {
            mock_set(&m->base, GMSP_SPACE_GCC, offset,
                     (value & GMSP_CBCR_HW_CTL) ? (value | GMSP_CBCR_CLK_OFF) : (value & ~GMSP_CBCR_CLK_OFF));
        } else {
            mock_set(&m->base, GMSP_SPACE_GCC, offset, value | GMSP_CBCR_CLK_OFF);
        }
    } else if (space == GMSP_SPACE_CAMCC && offset == GMSP_CAMCC_TITAN_TOP_GDSCR) {
        if ((value & GMSP_GDSCR_SW_COLLAPSE) == 0u && m->cam_titan_allow_pwron) {
            mock_set(&m->base, GMSP_SPACE_CAMCC, offset, value | GMSP_GDSCR_PWR_ON);
        } else {
            mock_set(&m->base, GMSP_SPACE_CAMCC, offset, value & ~GMSP_GDSCR_PWR_ON);
        }
    } else if (space == GMSP_SPACE_CAMCC &&
               (offset == GMSP_CAMCC_SLOW_AHB_CMD_RCGR || offset == GMSP_CAMCC_FAST_AHB_CMD_RCGR ||
                offset == GMSP_CAMCC_ICP_CMD_RCGR || offset == GMSP_CAMCC_CCI0_CMD_RCGR)) {
        mock_set(&m->base, GMSP_SPACE_CAMCC, offset, value & ~(GMSP_RCG_CMD_UPDATE | GMSP_RCG_CMD_ROOT_OFF));
    } else if (space == GMSP_SPACE_CAMCC &&
               (offset == GMSP_CAMCC_CPAS_AHB_CBCR || offset == GMSP_CAMCC_CORE_AHB_CBCR ||
                offset == GMSP_CAMCC_ICP_AHB_CBCR || offset == GMSP_CAMCC_ICP_CLK_CBCR ||
                offset == GMSP_CAMCC_CCI0_CBCR)) {
        uint32_t next = (value & GMSP_CBCR_CLK_ENABLE) ? (value & ~GMSP_CBCR_CLK_OFF) : (value | GMSP_CBCR_CLK_OFF);
        mock_set(&m->base, GMSP_SPACE_CAMCC, offset, next);
    } else if (space == GMSP_SPACE_VIDEOCC && offset == GMSP_VIDEOCC_MVS0C_GDSCR) {
        if ((value & GMSP_GDSCR_SW_COLLAPSE) == 0u && m->vpu_mvs0c_allow_pwron) {
            mock_set(&m->base, GMSP_SPACE_VIDEOCC, offset, value | GMSP_GDSCR_PWR_ON);
        } else {
            mock_set(&m->base, GMSP_SPACE_VIDEOCC, offset, value & ~GMSP_GDSCR_PWR_ON);
        }
    } else if (space == GMSP_SPACE_VIDEOCC && offset == GMSP_VIDEOCC_MVS0_GDSCR) {
        if ((value & GMSP_GDSCR_SW_COLLAPSE) == 0u && m->vpu_mvs0c_allow_pwron) {
            mock_set(&m->base, GMSP_SPACE_VIDEOCC, offset, value | GMSP_GDSCR_PWR_ON);
        } else {
            mock_set(&m->base, GMSP_SPACE_VIDEOCC, offset, value & ~GMSP_GDSCR_PWR_ON);
        }
    } else if (space == GMSP_SPACE_VIDEOCC && offset == GMSP_VIDEOCC_MVS0_CMD_RCGR) {
        mock_set(&m->base, GMSP_SPACE_VIDEOCC, offset, value & ~(GMSP_RCG_CMD_UPDATE | GMSP_RCG_CMD_ROOT_OFF));
    } else if (space == GMSP_SPACE_VIDEOCC &&
               (offset == GMSP_VIDEOCC_MVS0C_CBCR || offset == GMSP_VIDEOCC_MVS0_CBCR ||
                offset == GMSP_VIDEOCC_AHB_CBCR || offset == GMSP_VIDEOCC_XO_CBCR)) {
        uint32_t next = (value & GMSP_CBCR_CLK_ENABLE) ? (value & ~GMSP_CBCR_CLK_OFF) : (value | GMSP_CBCR_CLK_OFF);
        mock_set(&m->base, GMSP_SPACE_VIDEOCC, offset, next);
    } else if (space == GMSP_SPACE_NFC_I2C) {
        if (offset == GMSP_GENI_M_IRQ_CLEAR) {
            uint32_t cur = mock_live_get(m, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS);
            mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS, cur & ~value);
        } else if (offset == GMSP_GENI_I2C_TX_TRANS_LEN) {
            m->nfc_tx_expect = value;
            m->nfc_tx_len = 0u;
        } else if (offset == GMSP_GENI_I2C_RX_TRANS_LEN) {
            m->nfc_rx_expect = value;
        } else if (offset == GMSP_GENI_M_CMD_CTRL && (value & GMSP_GENI_M_CMD_ABORT) != 0u) {
            mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_STATUS, 0u);
            mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS, GMSP_GENI_M_IRQ_CMD_ABORT);
        } else if (offset == GMSP_GENI_M_CMD0) {
            uint32_t op = (value >> GMSP_GENI_M_OPCODE_SHFT) & 0x1fu;
            if (m->nfc_inject_timeout) {
                mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_STATUS, 1u);
                mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS, 0u);
            } else if (m->nfc_inject_nack || m->nfc_require_ven_reset || m->nfc_standby_nacks_left > 0) {
                if (m->nfc_standby_nacks_left > 0 && op == GMSP_GENI_I2C_OP_WRITE) {
                    m->nfc_standby_nacks_left--;
                }
                mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS,
                         GMSP_GENI_M_IRQ_NACK | GMSP_GENI_M_IRQ_CMD_DONE);
            } else if (op == GMSP_GENI_I2C_OP_READ) {
                const uint8_t *src = NULL;
                uint32_t slen = 0u;
                if (m->nfc_rx_phase == 0u) {
                    src = m->nfc_rsp_pkt; slen = 3u; m->nfc_rx_phase = 1u;
                } else if (m->nfc_rx_phase == 1u) {
                    src = &m->nfc_rsp_pkt[3]; slen = (m->nfc_rsp_len > 3u) ? (m->nfc_rsp_len - 3u) : 0u;
                    m->nfc_rx_phase = 2u;
                    mock_set_gpio(&m->base, GMSP_NFC_GPIO_IRQ, 0u, 0u, (m->nfc_ntf_len > 0u) ? 1u : 0u, 0u);
                } else if (m->nfc_rx_phase == 2u) {
                    src = m->nfc_ntf_pkt; slen = 3u; m->nfc_rx_phase = 3u;
                } else {
                    src = &m->nfc_ntf_pkt[3]; slen = (m->nfc_ntf_len > 3u) ? (m->nfc_ntf_len - 3u) : 0u;
                    mock_set_gpio(&m->base, GMSP_NFC_GPIO_IRQ, 0u, 0u, 0u, 0u);
                }
                m->nfc_rx_fifo_cnt = (slen + 3u) / 4u;
                m->nfc_rx_fifo_pos = 0u;
                for (uint32_t w = 0u; w < m->nfc_rx_fifo_cnt; w++) {
                    uint32_t word = 0u;
                    for (uint32_t b = 0u; b < 4u && (w * 4u + b) < slen; b++) {
                        word |= ((uint32_t)src[w * 4u + b]) << (b * 8u);
                    }
                    m->nfc_rx_fifo[w] = word;
                }
                mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_FIFO_STATUS, m->nfc_rx_fifo_cnt);
                mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS, GMSP_GENI_M_IRQ_CMD_DONE);
            }
        } else if (offset == GMSP_GENI_TX_FIFO && !m->nfc_inject_timeout &&
                   !m->nfc_inject_nack && !m->nfc_require_ven_reset &&
                   (mock_live_get(m, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS) & GMSP_GENI_M_IRQ_NACK) == 0u) {
            for (uint32_t b = 0u; b < 4u && m->nfc_tx_len < m->nfc_tx_expect && m->nfc_tx_len < 32u; b++) {
                m->nfc_tx[m->nfc_tx_len++] = (uint8_t)((value >> (b * 8u)) & 0xffu);
            }
            if (m->nfc_tx_len >= m->nfc_tx_expect) {
                mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS, GMSP_GENI_M_IRQ_CMD_DONE);
                /* SN220T raises IRQ GPIO 75 when response is ready. */
                mock_set_gpio(&m->base, GMSP_NFC_GPIO_IRQ, 0u, 0u, 1u, 0u);
            }
        }
    } else if (space == GMSP_SPACE_TLMM) {
        uint32_t gpio = offset / GMSP_TLMM_STRIDE;
        uint32_t pin_off = offset % GMSP_TLMM_STRIDE;
        if (gpio == GMSP_NFC_GPIO_SDA || gpio == GMSP_NFC_GPIO_SCL) {
            uint32_t scfg = mock_live_get(m, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF);
            if (((scfg >> GMSP_TLMM_MUX_SHIFT) & GMSP_TLMM_MUX_MASK) == 0u) {
                mock_live_od_step(m);
            }
        } else if (gpio == GMSP_NFC_GPIO_VEN && pin_off == GMSP_TLMM_IO_OFF && m->nfc_require_ven_reset) {
            if ((value & GMSP_TLMM_IO_OUT_BIT) == 0u) {
                m->nfc_ven_saw_low = 1;
            } else if (m->nfc_ven_saw_low) {
                /* Rising edge of VEN after LOW pulse wakes SN220T out of deep reset. */
                m->nfc_require_ven_reset = 0;
            }
        }
    }
    return 0;
}

static int mock_live_delay_us(void *cookie, uint32_t us)
{
    struct mock_live_hw *m = (struct mock_live_hw *)cookie;
    m->delays_us += us;
    return 0;
}

static void seed_live_ace5_cold_state(struct mock_live_hw *m)
{
    static const uint8_t rsp20[4] = { 0x40u, 0x00u, 0x01u, 0x00u };
    static const uint8_t ntf20[12] = {
        0x60u, 0x00u, 0x09u, 0x02u, 0x00u, 0x20u, 0x04u, 0x04u, 0x12u, 0x34u, 0x56u, 0x78u
    };
    memset(m, 0, sizeof(*m));
    mock_reset(&m->base);
    m->od_prev_sda = 1u;
    m->od_prev_scl = 1u;
    memcpy(m->nfc_rsp_pkt, rsp20, sizeof(rsp20));
    m->nfc_rsp_len = (uint32_t)sizeof(rsp20);
    memcpy(m->nfc_ntf_pkt, ntf20, sizeof(ntf20));
    m->nfc_ntf_len = (uint32_t)sizeof(ntf20);

    /* Exact live silicon state captured from Ace 5 platform.media.status! */
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, 0x80000002u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR, 0x80000000u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR, 0x80000002u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_QUP1_M_AHB_CBCR, 0x0u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S_AHB_CBCR, 0x0u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CBCR, 0x80004000u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1, 0x463c03ffu);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CMD_RCGR, GMSP_RCG_CMD_ROOT_OFF);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CFG_RCGR, 0x0u);

    mock_set(&m->base, GMSP_SPACE_QUP1_WRAP, GMSP_QUPV3_HW_VER_REG, 0x20050000u);
    mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_FW_REV_RO, (GMSP_GENI_PROTO_I2C << 8) | 0x03u);
    mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_IF_DISABLE_RO, 0x0u); /* FIFO enabled */
    mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_HW_PARAM_0, (16u << 16));
    mock_set(&m->base, GMSP_SPACE_NFC_I2C, GMSP_GENI_IOS, GMSP_GENI_IOS_IDLE_HIGH);

    /* VideoCC & Iris VPU registers */
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_PLL0_MODE, 0x0u);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_PLL1_MODE, 0x0u);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_AHB_CBCR, 0x80000000u);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR, 0x80000000u);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CFG_GDSCR, 0x0u);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CMD_RCGR, GMSP_RCG_CMD_ROOT_OFF);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CFG_RCGR, 0x0u);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS1C_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(&m->base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS1_GDSCR, GMSP_GDSCR_SW_COLLAPSE);

    mock_set(&m->base, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_HW_VERSION, 0x30030001u); /* Iris 3.3.1 */
    mock_set(&m->base, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_INIT, 0x0u);
    mock_set(&m->base, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_STATUS, 0x0u);
    mock_set(&m->base, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CORE_PWR_ST, 0x0u);
    mock_set(&m->base, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_TZ_CPU_STATUS, 0x1u);
    mock_set(&m->base, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_AON_MVP_NOC_LPI_ST, 0x4u);

    /* Exact live NFC pins: sda32=m0/1, scl33=m0/1, ven34=m0/1, irq75=0, vbat177=0 */
    mock_set_gpio(&m->base, GMSP_NFC_GPIO_SDA, 0u, 0u, 1u, 0u);
    mock_set_gpio(&m->base, GMSP_NFC_GPIO_SCL, 0u, 0u, 1u, 0u);
    mock_set_gpio(&m->base, GMSP_NFC_GPIO_VEN, 0u, 0u, 1u, 0u);
    mock_set_gpio(&m->base, GMSP_NFC_GPIO_CLKREQ, 0u, 0u, 0u, 0u);
    mock_set_gpio(&m->base, GMSP_NFC_GPIO_IRQ, 0u, 0u, 0u, 0u);
    mock_set_gpio(&m->base, GMSP_NFC_GPIO_VBAT, 0u, 0u, 0u, 0u);

    /* CamCC & Titan 880 Camera registers */
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, 0x80000003u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR, 0x80000000u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR, 0x80000002u);
    mock_set(&m->base, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR, 0x80000002u);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_PLL0_MODE, 0x100u);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_BPS_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_IPE0_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_IFE0_GDSCR, GMSP_GDSCR_SW_COLLAPSE);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_SLOW_AHB_CMD_RCGR, GMSP_RCG_CMD_ROOT_OFF);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_SLOW_AHB_CFG_RCGR, 0x0u);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_FAST_AHB_CMD_RCGR, GMSP_RCG_CMD_ROOT_OFF);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_FAST_AHB_CFG_RCGR, 0x0u);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CMD_RCGR, GMSP_RCG_CMD_ROOT_OFF);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CFG_RCGR, 0x0u);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CMD_RCGR, GMSP_RCG_CMD_ROOT_OFF);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CFG_RCGR, 0x0u);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m->base, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CBCR, GMSP_CBCR_CLK_OFF);
    mock_set(&m->base, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CAM_VERSION, 0x08080000u);
    mock_set(&m->base, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CPAS_VERSION, 0x08000100u);
    mock_set(&m->base, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_HW_CAPS, 0x00001f01u);
    mock_set(&m->base, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_FW_VERSION, 0x0u);
    mock_set(&m->base, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_INIT_RESP, 0x0u);
    mock_set(&m->base, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_DBG_STATUS, 0x00000080u);
    mock_set(&m->base, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_OB_IRQ_STATUS, 0x0u);
    mock_set(&m->base, GMSP_SPACE_CAM_CCI0, GMSP_CAM_CCI_HW_VERSION, 0x10080000u);
    mock_set(&m->base, GMSP_SPACE_CAM_CCI0, GMSP_CAM_CCI_IRQ_STATUS_0, 0x0u);
}

static void test_nfc_live_probe(void)
{
    struct mock_live_hw m;
    struct gmsp_live_io io = { &m, mock_live_read32, mock_live_write32, mock_live_delay_us };
    struct gmsp_nfc_probe_cfg cfg;
    struct gmsp_nfc_probe_result res;
    char buf[512];

    /* 1. Native GENI SE0 FIFO path: NCI 2.0 CORE_RESET_CMD -> RSP + NTF + clean restore. */
    seed_live_ace5_cold_state(&m);
    gmsp_nfc_probe_default_cfg(&cfg);
    assert(gmsp_nfc_live_probe(&io, &cfg, &res) == GMSP_OK);
    assert(res.transport == GMSP_NFC_XPORT_GENI_FIFO);
    assert(res.clk_voted_s0 == 1u && res.pinmux_changed == 1u && res.restore_failed == 0u);
    assert(res.i2c_acked == 1u && res.nci_rsp_ok == 1u && res.nci_ntf_ok == 1u);
    assert(res.nci_version == 0x20u && res.nxp_mfg_id == 0x04u);
    assert(m.nfc_tx_len == 4u && m.nfc_tx[0] == 0x20u && m.nfc_tx[1] == 0x00u &&
           m.nfc_tx[2] == 0x01u && m.nfc_tx[3] == 0x00u);
    /* Verify exact restore of APCS_VOTE1 and GPIO 32/33 mux back to m0! */
    assert(res.vote1_after == 0x463c03ffu);
    assert((mock_live_get(&m, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE) >> 2 & 0xfu) == 0u);
    assert((mock_live_get(&m, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE) >> 2 & 0xfu) == 0u);
    assert(giulia_media_nfc_format_probe(&res, buf, sizeof(buf)) > 40u);
    assert(strstr(buf, "GIULIA NFC: probe rc=0 step=0 xport=geni-fifo addr=0x28") != NULL);
    assert(strstr(buf, "ack=1 nci_ok=1 ver=0x20 mfg=0x4") != NULL);
    assert(strstr(buf, "restored=1") != NULL);

    /* 2. GPI-DMA-only SE0 (IF_DISABLE_RO=1): falls back cleanly to open-drain GPIO-I2C! */
    seed_live_ace5_cold_state(&m);
    mock_set(&m.base, GMSP_SPACE_NFC_I2C, GMSP_GENI_IF_DISABLE_RO, 0x1u);
    assert(gmsp_nfc_live_probe(&io, &cfg, &res) == GMSP_OK);
    assert(res.transport == GMSP_NFC_XPORT_GPIO_OD);
    assert(m.od_out_high_violations == 0u); /* NEVER drove push-pull high! */
    assert(res.i2c_acked == 1u && res.nci_rsp_ok == 1u && res.nci_ntf_ok == 1u);
    assert(res.nci_version == 0x20u && res.nxp_mfg_id == 0x04u && res.restore_failed == 0u);
    assert(m.od_tx_cnt == 4u && m.od_tx_bytes[0] == 0x20u && m.od_tx_bytes[3] == 0x00u);
    assert(res.vote1_after == 0x463c03ffu);
    assert(giulia_media_nfc_format_probe(&res, buf, sizeof(buf)) > 40u);
    assert(strstr(buf, "xport=gpio-od") != NULL);

    /* 3. NACK on 0x28 -> GMSP_E_NACK, still restores clocks & GPIO cleanly. */
    seed_live_ace5_cold_state(&m);
    m.nfc_inject_nack = 1;
    assert(gmsp_nfc_live_probe(&io, &cfg, &res) == GMSP_E_NACK);
    assert(res.step_failed == GMSP_NFC_STEP_NCI_TX && res.i2c_acked == 0u);
    assert(res.restore_failed == 0u && res.vote1_after == 0x463c03ffu);

    /* 4. Timeout on GENI TX -> issues abort, returns GMSP_E_TIMEOUT, restores cleanly. */
    seed_live_ace5_cold_state(&m);
    m.nfc_inject_timeout = 1;
    cfg.xfer_timeout_us = 200u;
    assert(gmsp_nfc_live_probe(&io, &cfg, &res) == GMSP_E_TIMEOUT);
    assert(res.aborts_issued >= 1u && res.restore_failed == 0u && res.vote1_after == 0x463c03ffu);

    /* 5. VEN low -> refuses I2C wire access cleanly, restores S0_CLK. */
    seed_live_ace5_cold_state(&m);
    gmsp_nfc_probe_default_cfg(&cfg);
    mock_set_gpio(&m.base, GMSP_NFC_GPIO_VEN, 0u, 0u, 0u, 0u);
    assert(gmsp_nfc_live_probe(&io, &cfg, &res) == GMSP_E_NOT_READY);
    assert(res.step_failed == GMSP_NFC_STEP_VEN_OFF && res.writes_se0 == 0u && res.writes_tlmm == 0u);
    assert(res.restore_failed == 0u && res.vote1_after == 0x463c03ffu);

    /* 6. Standby wakeup retry: NACK attempt 1 -> 3 ms delay -> ACK attempt 2 without VEN toggle! */
    seed_live_ace5_cold_state(&m);
    gmsp_nfc_probe_default_cfg(&cfg);
    m.nfc_standby_nacks_left = 1;
    assert(gmsp_nfc_live_probe(&io, &cfg, &res) == GMSP_OK);
    assert(res.tx_attempts == 2u && res.ven_toggled == 0u);
    assert(res.i2c_acked == 1u && res.nci_rsp_ok == 1u && res.nci_ntf_ok == 1u);
    assert(res.restore_failed == 0u);

    /* 7. SN220T VEN hard reset recovery: NACK x3 -> VEN low 20ms -> high 20ms -> ACK attempt 4! */
    seed_live_ace5_cold_state(&m);
    gmsp_nfc_probe_default_cfg(&cfg);
    m.nfc_require_ven_reset = 1;
    assert(gmsp_nfc_live_probe(&io, &cfg, &res) == GMSP_OK);
    assert(res.ven_toggled == 1u && res.tx_attempts == 4u && m.nfc_ven_saw_low == 1);
    assert(res.i2c_acked == 1u && res.nci_rsp_ok == 1u && res.nci_ntf_ok == 1u);
    assert(res.restore_failed == 0u);
    /* Verify VEN GPIO 34 restored to original config (OE=0). */
    assert((mock_live_get(&m, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE) & GMSP_TLMM_OE_BIT) == 0u);

    /* 8. Formatter edge cases. */
    char tiny[12];
    assert(giulia_media_nfc_format_probe(&res, tiny, sizeof(tiny)) == 11u && tiny[11] == '\0');
    assert(giulia_media_nfc_format_probe(&res, tiny, 0u) == 0u);
    assert(giulia_media_nfc_format_probe(NULL, buf, sizeof(buf)) > 0u);
}

static void test_vpu_live_probe(void)
{
    struct mock_live_hw m;
    struct gmsp_live_io io = { &m, mock_live_read32, mock_live_write32, mock_live_delay_us };
    struct gmsp_vpu_probe_cfg cfg;
    struct gmsp_vpu_probe_result res;
    char buf[512];

    /* 1. MVS0C GDSC requires RPMh MMCX (PWR_ON stays 0): audits VideoCC, ZERO Iris reads, restores! */
    seed_live_ace5_cold_state(&m);
    m.vpu_mvs0c_allow_pwron = 0;
    gmsp_vpu_probe_default_cfg(&cfg);
    assert(gmsp_vpu_live_probe(&io, &cfg, &res) == GMSP_E_GDSC_OFF);
    assert(res.videocc_probed == 1u && res.mvs0c_gdsc_on == 0u && res.mvs0c_requires_rpmh == 1u);
    assert(res.iris_probed == 0u && m.base.space_reads[GMSP_SPACE_IRIS_VPU] == 0u);
    assert(res.writes_iris == 0u && m.writes_iris == 0u && res.restore_failed == 0u);
    assert(res.vid_ahb_after == 0x80000002u);
    assert((res.mvs0c_gdscr_after & GMSP_GDSCR_SW_COLLAPSE) != 0u);
    assert(giulia_media_vpu_format_probe(&res, buf, sizeof(buf)) > 40u);
    assert(strstr(buf, "GIULIA VPU: probe rc=-6 step=3 vcc=1 mvs0c(on=0,rpmh=1") != NULL);
    assert(strstr(buf, "iris(ok=0,ver=-") != NULL);
    assert(strstr(buf, ",iris=0) restored=1") != NULL);

    /* 2. MVS0C GDSC uncollapses cleanly -> reads Iris VPU v3.3 WRAPPER_HW_VERSION + restores! */
    seed_live_ace5_cold_state(&m);
    m.vpu_mvs0c_allow_pwron = 1;
    assert(gmsp_vpu_live_probe(&io, &cfg, &res) == GMSP_OK);
    assert(res.videocc_probed == 1u && res.mvs0c_gdsc_on == 1u && res.mvs0c_clk_on == 1u);
    assert(res.iris_probed == 1u && res.iris_hw_version == 0x30030001u);
    assert(res.hw_major == 3u && res.hw_minor == 3u && res.hw_step == 1u);
    assert(res.writes_iris == 0u && m.writes_iris == 0u && res.restore_failed == 0u);
    assert(res.vid_ahb_after == 0x80000002u);
    assert((res.mvs0c_gdscr_after & GMSP_GDSCR_SW_COLLAPSE) != 0u);
    assert(giulia_media_vpu_format_probe(&res, buf, sizeof(buf)) > 40u);
    assert(strstr(buf, "GIULIA VPU: probe rc=0 step=0 vcc=1 mvs0c(on=1,rpmh=0,clk=1") != NULL);
    assert(strstr(buf, "iris(ok=1,ver=0x30030001") != NULL);
    assert(strstr(buf, ",iris=0) restored=1") != NULL);

    /* 3. Read-only VideoCC audit mode (try_mvs0c_enable=0): ZERO VideoCC writes, ZERO Iris reads! */
    seed_live_ace5_cold_state(&m);
    cfg.try_mvs0c_enable = 0u;
    assert(gmsp_vpu_live_probe(&io, &cfg, &res) == GMSP_E_GDSC_OFF);
    assert(res.videocc_probed == 1u && res.writes_videocc == 0u && res.writes_iris == 0u);
    assert(m.base.space_reads[GMSP_SPACE_IRIS_VPU] == 0u && res.restore_failed == 0u);

    /* 4. VPU power lease acquire + release round-trip (MVS0C-only for platform.vpu.pas
     *    and layered MVS0 acquire/release for full platform.vpu.start). */
    {
        struct gmsp_vpu_power_lease lease;
        seed_live_ace5_cold_state(&m);
        m.vpu_mvs0c_allow_pwron = 1;
        assert(gmsp_vpu_power_acquire(&io, &lease) == GMSP_OK);
        assert(lease.active == 1u && lease.mvs0c_uncollapsed == 1u);
        assert(lease.mvs0_active == 0u && lease.mvs0_uncollapsed == 0u);
        assert((mock_live_get(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR) & GMSP_GDSCR_SW_COLLAPSE) != 0u);
        assert(gmsp_vpu_mvs0_acquire(&io, &lease) == GMSP_OK);
        assert(lease.mvs0_active == 1u && lease.mvs0_uncollapsed == 1u &&
               lease.mvs0_gdsc_on == 1u && lease.mvs0_clk_on == 1u);
        assert((mock_live_get(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR) & GMSP_GDSCR_PWR_ON) != 0u);
        assert((mock_live_get(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR) & GMSP_CBCR_CLK_OFF) == 0u);
        gmsp_vpu_mvs0_release(&io, &lease);
        assert(lease.mvs0_active == 0u && lease.mvs0_uncollapsed == 0u && lease.restore_failed == 0u);
        assert((mock_live_get(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR) & GMSP_GDSCR_SW_COLLAPSE) != 0u);
        assert((mock_live_get(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR) & GMSP_CBCR_CLK_OFF) != 0u);
        gmsp_vpu_power_release(&io, &lease);
        assert(lease.active == 0u && lease.restore_failed == 0u);
        assert(mock_live_get(&m, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR) == 0x80000002u);
        assert((mock_live_get(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR) & GMSP_GDSCR_SW_COLLAPSE) != 0u);

        /* MVS0 acquire fails closed if PWR_ON never asserts (rolls back MVS0 without dropping MVS0C). */
        seed_live_ace5_cold_state(&m);
        m.vpu_mvs0c_allow_pwron = 1;
        assert(gmsp_vpu_power_acquire(&io, &lease) == GMSP_OK);
        m.vpu_mvs0c_allow_pwron = 0; /* block MVS0 PWR_ON */
        assert(gmsp_vpu_mvs0_acquire(&io, &lease) == GMSP_E_GDSC_OFF);
        assert(lease.mvs0_active == 0u && lease.mvs0_uncollapsed == 0u && lease.active == 1u);
        assert((mock_live_get(&m, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR) & GMSP_GDSCR_SW_COLLAPSE) != 0u);
        gmsp_vpu_power_release(&io, &lease);
        assert(lease.active == 0u && lease.restore_failed == 0u);

        /* Back-to-back mode=pas -> mode=start re-acquire round-trip stays clean. */
        seed_live_ace5_cold_state(&m);
        m.vpu_mvs0c_allow_pwron = 1;
        assert(gmsp_vpu_power_acquire(&io, &lease) == GMSP_OK);
        gmsp_vpu_power_release(&io, &lease);
        assert(lease.active == 0u && lease.restore_failed == 0u);
        assert(gmsp_vpu_power_acquire(&io, &lease) == GMSP_OK);
        assert(gmsp_vpu_mvs0_acquire(&io, &lease) == GMSP_OK);
        gmsp_vpu_mvs0_release(&io, &lease);
        gmsp_vpu_power_release(&io, &lease);
        assert(lease.active == 0u && lease.mvs0_active == 0u && lease.restore_failed == 0u);

        /* Reject dead 0xffffffff VideoCC CBCR reads during MVS0C acquire. */
        seed_live_ace5_cold_state(&m);
        mock_set(&m.base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_AHB_CBCR, 0xffffffffu);
        assert(gmsp_vpu_power_acquire(&io, &lease) == GMSP_E_IO);
        assert(lease.active == 0u && lease.mvs0c_uncollapsed == 0u);
        seed_live_ace5_cold_state(&m);
        mock_set(&m.base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR, 0xffffffffu);
        assert(gmsp_vpu_power_acquire(&io, &lease) == GMSP_E_IO);
        assert(lease.active == 0u && lease.mvs0c_uncollapsed == 0u);
        seed_live_ace5_cold_state(&m);
        mock_set(&m.base, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, 0xffffffffu);
        assert(gmsp_vpu_power_acquire(&io, &lease) == GMSP_E_IO);
        assert(lease.active == 0u && lease.mvs0c_uncollapsed == 0u);
    }

    /* 5. Formatter edge cases. */
    char tiny[12];
    assert(giulia_media_vpu_format_probe(&res, tiny, sizeof(tiny)) == 11u && tiny[11] == '\0');
    assert(giulia_media_vpu_format_probe(&res, tiny, 0u) == 0u);
    assert(giulia_media_vpu_format_probe(NULL, buf, sizeof(buf)) > 0u);
}

static void test_cam_live_probe(void)
{
    struct mock_live_hw m;
    struct gmsp_live_io io = { &m, mock_live_read32, mock_live_write32, mock_live_delay_us };
    struct gmsp_cam_probe_cfg cfg;
    struct gmsp_cam_probe_result res;
    char buf[512];

    /* 1. TITAN_TOP GDSC requires RPMh (PWR_ON stays 0): audits CamCC, ZERO CPAS/ICP/CCI reads, restores! */
    seed_live_ace5_cold_state(&m);
    m.cam_titan_allow_pwron = 0;
    gmsp_cam_probe_default_cfg(&cfg);
    assert(gmsp_cam_live_probe(&io, &cfg, &res) == GMSP_E_GDSC_OFF);
    assert(res.camcc_probed == 1u && res.titan_gdsc_on == 0u && res.titan_requires_rpmh == 1u);
    assert(res.cpas_probed == 0u && m.base.space_reads[GMSP_SPACE_CAM_CPAS] == 0u);
    assert(res.icp_probed == 0u && m.base.space_reads[GMSP_SPACE_CAM_ICP] == 0u);
    assert(res.cci0_probed == 0u && m.base.space_reads[GMSP_SPACE_CAM_CCI0] == 0u);
    assert(res.writes_cam_hw == 0u && m.writes_cam_hw == 0u && res.writes_tlmm == 0u);
    assert(res.restore_failed == 0u && res.cam_ahb_after == 0x80000003u);

    /* 2. TITAN_TOP GDSC uncollapses -> reads Titan 880 CPAS + ICP v2.1 + CCI0 HW versions + restores! */
    seed_live_ace5_cold_state(&m);
    m.cam_titan_allow_pwron = 1;
    assert(gmsp_cam_live_probe(&io, &cfg, &res) == GMSP_OK);
    assert(res.camcc_probed == 1u && res.titan_gdsc_on == 1u && res.cpas_clk_on == 1u);
    assert(res.cpas_probed == 1u && res.cpas_cam_ver == 0x08080000u && res.cpas_hw_ver == 0x08000100u);
    assert(res.icp_probed == 1u && res.icp_dbg_status == 0x00000080u);
    assert(res.cci0_probed == 1u && res.cci0_hw_ver == 0x10080000u);
    assert(res.writes_cam_hw == 0u && m.writes_cam_hw == 0u && res.writes_tlmm == 0u);
    assert(res.restore_failed == 0u && res.cam_ahb_after == 0x80000003u);
    assert((res.titan_gdscr_after & GMSP_GDSCR_SW_COLLAPSE) != 0u);
    assert(giulia_media_cam_format_probe(&res, buf, sizeof(buf)) > 40u);
    assert(strstr(buf, "GIULIA CAM: probe rc=0 step=0 camcc=1 titan(on=1,rpmh=0") != NULL);
    assert(strstr(buf, "cpas(ok=1,cam=0x8080000,hw=0x8000100)") != NULL);
    assert(strstr(buf, "cci0(ok=1,ver=0x10080000)") != NULL);
    assert(strstr(buf, ",hw=0,tlmm=0) restored=1") != NULL);

    /* 3. Camera power lease acquire + release round-trip (platform.cam.pas). */
    {
        struct gmsp_cam_power_lease lease;
        seed_live_ace5_cold_state(&m);
        m.cam_titan_allow_pwron = 1;
        assert(gmsp_cam_power_acquire(&io, &lease) == GMSP_OK);
        assert(lease.active == 1u && lease.titan_uncollapsed == 1u);
        assert((lease.titan_gdscr_on & GMSP_GDSCR_PWR_ON) != 0u);
        assert((lease.icp_ahb_on & GMSP_CBCR_CLK_OFF) == 0u);
        assert(m.writes_cam_hw == 0u);
        gmsp_cam_power_release(&io, &lease);
        assert(lease.active == 0u && lease.titan_uncollapsed == 0u && lease.restore_failed == 0u);
        assert(mock_live_get(&m, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR) == 0x80000003u);
        assert((mock_live_get(&m, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR) & GMSP_GDSCR_SW_COLLAPSE) != 0u);

        /* Fails closed and rolls back GCC clocks when TITAN_TOP PWR_ON never asserts. */
        seed_live_ace5_cold_state(&m);
        m.cam_titan_allow_pwron = 0;
        assert(gmsp_cam_power_acquire(&io, &lease) == GMSP_E_GDSC_OFF);
        assert(lease.active == 0u && lease.titan_uncollapsed == 0u && lease.restore_failed == 0u);
        assert(mock_live_get(&m, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR) == 0x80000003u);
    }

    /* 4. Struct size bounds check (<= 16384 B). */
    assert(sizeof(res) <= 16384u && sizeof(struct gmsp_nfc_probe_result) <= 16384u);
    assert(giulia_media_cam_format_probe(NULL, buf, sizeof(buf)) > 0u);
}

int main(void)
{
    test_spans_and_bounds();
    test_iris_vpu_gates();
    test_camera_isp_gates();
    test_nfc_sn220t_gates();
    test_combined_and_formatter();
    test_nfc_live_probe();
    test_vpu_live_probe();
    test_cam_live_probe();
    puts("ios16_media_sensors_probe: ALL PASS");
    return 0;
}
