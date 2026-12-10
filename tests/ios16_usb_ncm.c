/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11/C++14 verification for USB CDC-NCM 1.0 framing engine (NTH16 + NDP16),
 * IEEE 802.3 CRC32 (NCM1), alignment/ZLP invariants, EP0 control requests,
 * Interrupt IN notifications, and Composite Dual-CDC ACM + CDC-NCM IAD descriptors.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/terminal/giulia_usb_ncm.h"

static void fill_eth_frame(uint8_t *buf, size_t len, uint8_t seed)
{
    assert(len >= GUSBNCM_ETH_MIN_LEN && len <= GUSBNCM_DATAGRAM_MAX_CAP);
    /* Dst MAC (unicast), Src MAC (locally administered), EtherType IPv4 (0x0800) */
    buf[0] = 0x02u; buf[1] = 0xacu; buf[2] = 0xe5u;
    buf[3] = 0x00u; buf[4] = 0x01u; buf[5] = seed;
    buf[6] = 0x02u; buf[7] = 0x10u; buf[8] = 0x20u;
    buf[9] = 0x30u; buf[10] = 0x40u; buf[11] = (uint8_t)(seed ^ 0x55u);
    buf[12] = 0x08u; buf[13] = 0x00u;
    for (size_t i = 14u; i < len; i++) {
        buf[i] = (uint8_t)((i * 31u + seed * 17u + 7u) & 0xffu);
    }
}

static void test_crc32_and_alignment(void)
{
    static const uint8_t check[9] = { '1','2','3','4','5','6','7','8','9' };
    assert(gusbncm_crc32(check, 9u) == 0xcbf43926u);
    assert(gusbncm_crc32(check, 0u) == 0x00000000u);

    const uint16_t divs[5] = { 1u, 4u, 8u, 16u, 64u };
    for (unsigned di = 0u; di < 5u; di++) {
        uint16_t d = divs[di];
        for (uint16_t r = 0u; r < d; r++) {
            for (size_t off = 0u; off < 200u; off++) {
                size_t a = gusbncm_align_datagram(off, d, r);
                assert(a >= off);
                assert(a - off < (size_t)d);
                assert((a % (size_t)d) == (size_t)r);
            }
        }
    }
}

static void test_pack_unpack_roundtrip(void)
{
    static uint8_t ntb[GUSBNCM_NTB_DEFAULT_SIZE];
    static uint8_t frame_buf[16][GUSBNCM_ETH_MAX_LEN];
    const size_t lens[10] = { 14u, 60u, 64u, 127u, 256u, 512u, 777u, 1024u, 1500u, 1514u };

    for (unsigned crc_mode = 0u; crc_mode <= 1u; crc_mode++) {
        for (uint16_t rem = 0u; rem <= 2u; rem += 2u) {
            struct gusbncm_config cfg;
            gusbncm_config_default(&cfg);
            cfg.crc_mode = (uint8_t)crc_mode;
            cfg.ndp_in_divisor = 4u;
            cfg.ndp_in_remainder = rem;
            cfg.ndp_out_divisor = 4u;
            cfg.ndp_out_remainder = rem;

            struct gusbncm_stats stats;
            memset(&stats, 0, sizeof(stats));
            struct gusbncm_tx tx;
            memset(ntb, 0xa5, sizeof(ntb));

            assert(gusbncm_tx_begin(&tx, &cfg, ntb, sizeof(ntb), 0xffffu) == GUSBNCM_OK);
            size_t total = 0u;
            unsigned need_zlp = 0u;
            assert(gusbncm_tx_finish(&tx, &stats, &total, &need_zlp) == GUSBNCM_EEMPTY);

            for (unsigned i = 0u; i < 10u; i++) {
                fill_eth_frame(frame_buf[i], lens[i], (uint8_t)(i + crc_mode * 32u));
                assert(gusbncm_tx_append(&tx, frame_buf[i], lens[i]) == GUSBNCM_OK);
            }
            assert(gusbncm_tx_finish(&tx, &stats, &total, &need_zlp) == GUSBNCM_OK);
            assert(total > GUSBNCM_NTH16_LEN + GUSBNCM_NDP16_MIN_LEN);
            assert(total <= cfg.ntb_in_max_size);
            assert(stats.tx_ntbs == 1u && stats.tx_frames == 10u && stats.tx_bytes == total);

            struct gusbncm_rx_frame rx_frames[16];
            size_t rx_count = 0u;
            uint16_t rx_seq = 0u;
            assert(gusbncm_rx_unpack(&cfg, &stats, ntb, total, rx_frames, 16u, &rx_count, &rx_seq) == GUSBNCM_OK);
            assert(rx_count == 10u && rx_seq == 0xffffu);
            assert(stats.rx_ntbs == 1u && stats.rx_frames == 10u && stats.rx_seq_gaps == 0u);
            for (unsigned i = 0u; i < 10u; i++) {
                assert(rx_frames[i].length == lens[i]);
                assert((rx_frames[i].offset % 4u) == rem);
                if (rem == 2u) {
                    /* IPv4/IPv6 payload starts 4-byte aligned after 14 B Ethernet header! */
                    assert(((rx_frames[i].offset + GUSBNCM_ETH_HDR_LEN) % 4u) == 0u);
                }
                assert(memcmp(rx_frames[i].data, frame_buf[i], lens[i]) == 0);
            }

            /* Sequence wraparound 0xffff -> 0x0000 produces ZERO sequence gaps. */
            assert(gusbncm_tx_begin(&tx, &cfg, ntb, sizeof(ntb), 0x0000u) == GUSBNCM_OK);
            assert(gusbncm_tx_append(&tx, frame_buf[0], lens[0]) == GUSBNCM_OK);
            assert(gusbncm_tx_finish(&tx, &stats, &total, &need_zlp) == GUSBNCM_OK);
            assert(gusbncm_rx_unpack(&cfg, &stats, ntb, total, rx_frames, 16u, &rx_count, &rx_seq) == GUSBNCM_OK);
            assert(rx_seq == 0x0000u && stats.rx_seq_gaps == 0u);

            /* Sequence jump 0x0000 -> 0x0005 increments rx_seq_gaps. */
            assert(gusbncm_tx_begin(&tx, &cfg, ntb, sizeof(ntb), 0x0005u) == GUSBNCM_OK);
            assert(gusbncm_tx_append(&tx, frame_buf[0], lens[0]) == GUSBNCM_OK);
            assert(gusbncm_tx_finish(&tx, &stats, &total, &need_zlp) == GUSBNCM_OK);
            assert(gusbncm_rx_unpack(&cfg, &stats, ntb, total, rx_frames, 16u, &rx_count, &rx_seq) == GUSBNCM_OK);
            assert(rx_seq == 0x0005u && stats.rx_seq_gaps == 1u);

            /* Bit flip in NCM1 payload or CRC fails with GUSBNCM_ECRC. */
            if (crc_mode == 1u) {
                ntb[rx_frames[0].offset + 5u] ^= 0x01u;
                assert(gusbncm_rx_unpack(&cfg, &stats, ntb, total, rx_frames, 16u, &rx_count, &rx_seq) == GUSBNCM_ECRC);
                assert(rx_count == 0u && stats.rx_crc_errors == 1u && stats.rx_drops == 1u);
            }
        }
    }
}

static void test_capacity_and_short_packet_zlp(void)
{
    static uint8_t ntb[GUSBNCM_NTB_DEFAULT_SIZE];
    static uint8_t frame[GUSBNCM_ETH_MAX_LEN];
    struct gusbncm_config cfg;
    gusbncm_config_default(&cfg);

    /* Pack full 1514 B MTU frames until GUSBNCM_EFULL; prior frames stay valid. */
    struct gusbncm_tx tx;
    assert(gusbncm_tx_begin(&tx, &cfg, ntb, sizeof(ntb), 1u) == GUSBNCM_OK);
    unsigned packed = 0u;
    for (unsigned i = 0u; i < 20u; i++) {
        fill_eth_frame(frame, GUSBNCM_ETH_MAX_LEN, (uint8_t)i);
        int rc = gusbncm_tx_append(&tx, frame, GUSBNCM_ETH_MAX_LEN);
        if (rc == GUSBNCM_EFULL) {
            break;
        }
        assert(rc == GUSBNCM_OK);
        packed++;
    }
    /* 10 * 1516 = 15160 + 12 (NTH) + 52 (NDP) = 15224 <= 16384; 11th overflows. */
    assert(packed == 10u);
    size_t total = 0u;
    unsigned need_zlp = 0u;
    assert(gusbncm_tx_finish(&tx, NULL, &total, &need_zlp) == GUSBNCM_OK);
    assert(total <= GUSBNCM_NTB_DEFAULT_SIZE);

    struct gusbncm_rx_frame rx[16];
    size_t rx_n = 0u;
    assert(gusbncm_rx_unpack(&cfg, NULL, ntb, total, rx, 16u, &rx_n, NULL) == GUSBNCM_OK);
    assert(rx_n == 10u);

    /* Exact MPS boundary proof for both HS (512) and FS (64).
     * NTH16 (12) + frame (484) + NDP16 (16) = 512 B exact!
     * NTH16 (12) + frame (36)  + NDP16 (16) = 64 B exact!
     */
    const uint16_t mps_cases[2] = { 512u, 64u };
    const size_t flen_cases[2] = { 484u, 36u };
    for (unsigned ci = 0u; ci < 2u; ci++) {
        gusbncm_config_default(&cfg);
        cfg.usb_mps = mps_cases[ci];
        fill_eth_frame(frame, flen_cases[ci], (uint8_t)(0x40u + ci));

        /* pad_short_packet=0 -> signals need_zlp=1. */
        cfg.pad_short_packet = 0u;
        assert(gusbncm_tx_begin(&tx, &cfg, ntb, sizeof(ntb), 10u) == GUSBNCM_OK);
        assert(gusbncm_tx_append(&tx, frame, flen_cases[ci]) == GUSBNCM_OK);
        assert(gusbncm_tx_finish(&tx, NULL, &total, &need_zlp) == GUSBNCM_OK);
        assert(total == mps_cases[ci] && need_zlp == 1u);

        /* pad_short_packet=1 -> pads 1 zero byte so total % mps == 1, need_zlp=0. */
        cfg.pad_short_packet = 1u;
        assert(gusbncm_tx_begin(&tx, &cfg, ntb, sizeof(ntb), 11u) == GUSBNCM_OK);
        assert(gusbncm_tx_append(&tx, frame, flen_cases[ci]) == GUSBNCM_OK);
        assert(gusbncm_tx_finish(&tx, NULL, &total, &need_zlp) == GUSBNCM_OK);
        assert(total == (size_t)mps_cases[ci] + 1u && need_zlp == 0u && ntb[total - 1u] == 0u);
        assert(gusbncm_rx_unpack(&cfg, NULL, ntb, total, rx, 16u, &rx_n, NULL) == GUSBNCM_OK);
        assert(rx_n == 1u && rx[0].length == flen_cases[ci]);
        assert(memcmp(rx[0].data, frame, flen_cases[ci]) == 0);
    }

    /* Exact total == ntb_in_max_size (2048 B) MUST set need_zlp=0 per NCM 1.0 sec. 3.3.1.
     * NTH16 (12) + frame0 (1000) + frame1 (1016) + NDP16 (20) = 2048 B exact!
     */
    gusbncm_config_default(&cfg);
    cfg.ntb_in_max_size = 2048u;
    cfg.ntb_out_max_size = 2048u;
    cfg.usb_mps = 512u;
    assert(gusbncm_tx_begin(&tx, &cfg, ntb, 2048u, 20u) == GUSBNCM_OK);
    fill_eth_frame(frame, 1000u, 1u);
    assert(gusbncm_tx_append(&tx, frame, 1000u) == GUSBNCM_OK);
    fill_eth_frame(frame, 1016u, 2u);
    assert(gusbncm_tx_append(&tx, frame, 1016u) == GUSBNCM_OK);
    assert(gusbncm_tx_finish(&tx, NULL, &total, &need_zlp) == GUSBNCM_OK);
    assert(total == 2048u && need_zlp == 0u);
}

static void test_chained_ndp_and_adversarial_rx(void)
{
    uint8_t ntb[512];
    uint8_t f0[40], f1[44];
    fill_eth_frame(f0, sizeof(f0), 0x11u);
    fill_eth_frame(f1, sizeof(f1), 0x22u);

    struct gusbncm_config cfg;
    gusbncm_config_default(&cfg);
    struct gusbncm_rx_frame rx[8];
    size_t rx_n = 0u;

    /* Build a valid 2-NDP mixed chain: NDP0 ("NCM0" -> f0 @ 64) -> NDP1 ("NCM1" -> f1+CRC @ 128). */
    memset(ntb, 0, sizeof(ntb));
    gusbncm_put_le32(ntb + 0,  GUSBNCM_NTH16_SIG);
    gusbncm_put_le16(ntb + 4,  GUSBNCM_NTH16_LEN);
    gusbncm_put_le16(ntb + 6,  7u);
    gusbncm_put_le16(ntb + 8,  200u);
    gusbncm_put_le16(ntb + 10, 16u); /* NDP0 at 16 */

    /* NDP0 at 16..31 (16 B), next=32 */
    gusbncm_put_le32(ntb + 16, GUSBNCM_NDP16_NOCRC_SIG);
    gusbncm_put_le16(ntb + 20, 16u);
    gusbncm_put_le16(ntb + 22, 32u);
    gusbncm_put_le16(ntb + 24, 64u);
    gusbncm_put_le16(ntb + 26, (uint16_t)sizeof(f0));
    gusbncm_put_le16(ntb + 28, 0u);
    gusbncm_put_le16(ntb + 30, 0u);

    /* NDP1 at 32..47 (16 B), next=0 */
    gusbncm_put_le32(ntb + 32, GUSBNCM_NDP16_CRC_SIG);
    gusbncm_put_le16(ntb + 36, 16u);
    gusbncm_put_le16(ntb + 38, 0u);
    gusbncm_put_le16(ntb + 40, 128u);
    gusbncm_put_le16(ntb + 42, (uint16_t)(sizeof(f1) + GUSBNCM_CRC32_LEN));
    gusbncm_put_le16(ntb + 44, 0u);
    gusbncm_put_le16(ntb + 46, 0u);

    memcpy(ntb + 64, f0, sizeof(f0));
    memcpy(ntb + 128, f1, sizeof(f1));
    gusbncm_put_le32(ntb + 128 + sizeof(f1), gusbncm_crc32(f1, sizeof(f1)));

    assert(gusbncm_rx_unpack(&cfg, NULL, ntb, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_OK);
    assert(rx_n == 2u);
    assert(rx[0].length == sizeof(f0) && memcmp(rx[0].data, f0, sizeof(f0)) == 0);
    assert(rx[1].length == sizeof(f1) && memcmp(rx[1].data, f1, sizeof(f1)) == 0);

    /* wBlockLength == 0 (stream short-packet terminated) also succeeds. */
    uint8_t bad[512];
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 8, 0u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_OK && rx_n == 2u);

    /* 1. Self-loop NDP cycle (NDP1 -> NDP0). */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 38, 16u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_ECYCLE);

    /* 2. Overlapping chained NDPs (NDP1 starts at 24 inside NDP0 16..31). */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 22, 24u);
    gusbncm_put_le32(bad + 24, GUSBNCM_NDP16_NOCRC_SIG);
    gusbncm_put_le16(bad + 28, 16u);
    gusbncm_put_le16(bad + 30, 0u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EOVERLAP);

    /* 3. Datagram overlapping NDP16 table. */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 24, 40u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EOVERLAP);

    /* 4. Datagram overlapping earlier datagram. */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 40, 80u); /* overlaps f0 at 64..103 */
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EOVERLAP);

    /* 5. Datagram overlapping NTH16 (< 12). */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 24, 8u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EBOUNDS);

    /* 6. Unaligned NDP index. */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 10, 18u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EBOUNDS);

    /* 7. Missing {0,0} terminator in NDP0. */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 28, 110u);
    gusbncm_put_le16(bad + 30, 14u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EFORMAT);

    /* 8. Half-zero entry {64, 0}. */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 26, 0u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EFORMAT);

    /* 9. Undersized Ethernet frame (13 B < 14 B). */
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 26, 13u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EBOUNDS);

    /* 10. Truncated transfer / bad NTH signature / block_len > len / uint16 overflow. */
    assert(gusbncm_rx_unpack(&cfg, NULL, ntb, 20u, rx, 8u, &rx_n, NULL) == GUSBNCM_EBOUNDS);
    memcpy(bad, ntb, 200u);
    bad[0] = 'X';
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EFORMAT);
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 8, 250u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EBOUNDS);
    memcpy(bad, ntb, 200u);
    gusbncm_put_le16(bad + 24, 0xfff0u);
    gusbncm_put_le16(bad + 26, 0x0040u);
    assert(gusbncm_rx_unpack(&cfg, NULL, bad, 200u, rx, 8u, &rx_n, NULL) == GUSBNCM_EBOUNDS);
}

static void test_ep0_control_and_notifications(void)
{
    struct gusbncm_config cfg;
    gusbncm_config_default(&cfg);
    uint8_t out[32], in[8];
    size_t out_len = 0u;

    /* GET_NTB_PARAMETERS (28 B) */
    assert(gusbncm_handle_control(&cfg, 0xa1u, GUSBNCM_REQ_GET_NTB_PARAMETERS,
        0u, GUSBNCM_IF_NCM_COMM, 28u, NULL, 0u, out, sizeof(out), &out_len) == GUSBNCM_OK);
    assert(out_len == 28u);
    assert(gusbncm_get_le16(out + 0) == 28u);
    assert(gusbncm_get_le16(out + 2) == 0x0001u);
    assert(gusbncm_get_le32(out + 4) == GUSBNCM_NTB_DEFAULT_SIZE);
    assert(gusbncm_get_le32(out + 16) == GUSBNCM_NTB_DEFAULT_SIZE);

    /* SET_NTB_FORMAT: 0=NTB16 ok, 1=NTB32 unsupported. */
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_NTB_FORMAT,
        0u, GUSBNCM_IF_NCM_COMM, 0u, NULL, 0u, NULL, 0u, NULL) == GUSBNCM_OK);
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_NTB_FORMAT,
        1u, GUSBNCM_IF_NCM_COMM, 0u, NULL, 0u, NULL, 0u, NULL) == GUSBNCM_EUNSUP);

    /* SET/GET_NTB_INPUT_SIZE (8 B extended form + bounds checks). */
    gusbncm_put_le32(in + 0, 8192u);
    gusbncm_put_le16(in + 4, 8u);
    gusbncm_put_le16(in + 6, 0u);
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_NTB_INPUT_SIZE,
        0u, GUSBNCM_IF_NCM_COMM, 8u, in, 8u, NULL, 0u, NULL) == GUSBNCM_OK);
    assert(cfg.ntb_in_max_size == 8192u && cfg.ntb_in_max_datagrams == 8u);
    assert(gusbncm_handle_control(&cfg, 0xa1u, GUSBNCM_REQ_GET_NTB_INPUT_SIZE,
        0u, GUSBNCM_IF_NCM_COMM, 4u, NULL, 0u, out, sizeof(out), &out_len) == GUSBNCM_OK);
    assert(out_len == 4u && gusbncm_get_le32(out) == 8192u);

    gusbncm_put_le32(in + 0, 1024u); /* < 2048 minimum */
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_NTB_INPUT_SIZE,
        0u, GUSBNCM_IF_NCM_COMM, 4u, in, 4u, NULL, 0u, NULL) == GUSBNCM_EINVAL);

    /* SET/GET_MAX_DGRAM_SIZE + SET/GET_CRC_MODE + SET_ETH_PKT_FILTER */
    gusbncm_put_le16(in, 1518u);
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_MAX_DGRAM_SIZE,
        0u, GUSBNCM_IF_NCM_COMM, 2u, in, 2u, NULL, 0u, NULL) == GUSBNCM_OK);
    assert(gusbncm_handle_control(&cfg, 0xa1u, GUSBNCM_REQ_GET_MAX_DGRAM_SIZE,
        0u, GUSBNCM_IF_NCM_COMM, 2u, NULL, 0u, out, sizeof(out), &out_len) == GUSBNCM_OK);
    assert(out_len == 2u && gusbncm_get_le16(out) == 1518u);

    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_CRC_MODE,
        1u, GUSBNCM_IF_NCM_COMM, 0u, NULL, 0u, NULL, 0u, NULL) == GUSBNCM_OK);
    assert(gusbncm_handle_control(&cfg, 0xa1u, GUSBNCM_REQ_GET_CRC_MODE,
        0u, GUSBNCM_IF_NCM_COMM, 2u, NULL, 0u, out, sizeof(out), &out_len) == GUSBNCM_OK);
    assert(out_len == 2u && gusbncm_get_le16(out) == 1u);

    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_ETH_PKT_FILTER,
        0x001fu, GUSBNCM_IF_NCM_COMM, 0u, NULL, 0u, NULL, 0u, NULL) == GUSBNCM_OK);
    assert(cfg.packet_filter == 0x001fu);

    /* GET_NET_ADDRESS / SET_NET_ADDRESS (0x81 / 0x82) */
    static const uint8_t default_host_mac[6] = GUSBNCM_DEFAULT_HOST_MAC_INIT;
    static const uint8_t default_dev_mac[6] = GUSBNCM_DEFAULT_DEV_MAC_INIT;
    assert(memcmp(default_host_mac, default_dev_mac, 6u) != 0);
    assert((default_dev_mac[0] & 0x03u) == 0x02u);
    assert((default_host_mac[0] & 0x03u) == 0x02u);
    assert(gusbncm_handle_control(&cfg, 0xa1u, GUSBNCM_REQ_GET_NET_ADDRESS,
        0u, GUSBNCM_IF_NCM_COMM, 6u, NULL, 0u, out, sizeof(out), &out_len) == GUSBNCM_OK);
    assert(out_len == 6u && memcmp(out, default_host_mac, 6u) == 0);

    static const uint8_t custom_mac[6] = { 0x02u, 0x11u, 0x22u, 0x33u, 0x44u, 0x55u };
    static const uint8_t mcast_mac[6] = { 0x01u, 0x00u, 0x5eu, 0x00u, 0x00u, 0x01u };
    static const uint8_t zero_mac[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_NET_ADDRESS,
        0u, GUSBNCM_IF_NCM_COMM, 6u, mcast_mac, 6u, NULL, 0u, NULL) == GUSBNCM_EINVAL);
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_NET_ADDRESS,
        0u, GUSBNCM_IF_NCM_COMM, 6u, zero_mac, 6u, NULL, 0u, NULL) == GUSBNCM_EINVAL);
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_NET_ADDRESS,
        0u, GUSBNCM_IF_NCM_COMM, 6u, custom_mac, 6u, NULL, 0u, NULL) == GUSBNCM_OK);
    assert(gusbncm_handle_control(&cfg, 0xa1u, GUSBNCM_REQ_GET_NET_ADDRESS,
        0u, GUSBNCM_IF_NCM_COMM, 6u, NULL, 0u, out, sizeof(out), &out_len) == GUSBNCM_OK);
    assert(out_len == 6u && memcmp(out, custom_mac, 6u) == 0);

    /* 8-byte GET_NTB_INPUT_SIZE and clamped wNtbInMaxDatagrams (>32) */
    gusbncm_put_le32(in + 0, 8192u);
    gusbncm_put_le16(in + 4, 64u);
    gusbncm_put_le16(in + 6, 0u);
    assert(gusbncm_handle_control(&cfg, 0x21u, GUSBNCM_REQ_SET_NTB_INPUT_SIZE,
        0u, GUSBNCM_IF_NCM_COMM, 8u, in, 8u, NULL, 0u, NULL) == GUSBNCM_OK);
    assert(cfg.ntb_in_max_size == 8192u && cfg.ntb_in_max_datagrams == GUSBNCM_MAX_DATAGRAMS_PER_NTB);
    assert(gusbncm_handle_control(&cfg, 0xa1u, GUSBNCM_REQ_GET_NTB_INPUT_SIZE,
        0u, GUSBNCM_IF_NCM_COMM, 8u, NULL, 0u, out, sizeof(out), &out_len) == GUSBNCM_OK);
    assert(out_len == 8u && gusbncm_get_le32(out) == 8192u &&
           gusbncm_get_le16(out + 4) == GUSBNCM_MAX_DATAGRAMS_PER_NTB &&
           gusbncm_get_le16(out + 6) == 0u);

    /* EP0 OUT data-stage predicate */
    assert(gusbncm_is_out_data_req(0x21u, GUSBNCM_REQ_SET_NTB_INPUT_SIZE, 0u, GUSBNCM_IF_NCM_COMM, 4u) == 1);
    assert(gusbncm_is_out_data_req(0x21u, GUSBNCM_REQ_SET_NTB_INPUT_SIZE, 0u, GUSBNCM_IF_NCM_COMM, 8u) == 1);
    assert(gusbncm_is_out_data_req(0x21u, GUSBNCM_REQ_SET_NTB_INPUT_SIZE, 0u, GUSBNCM_IF_NCM_COMM, 6u) == 0);
    assert(gusbncm_is_out_data_req(0x21u, GUSBNCM_REQ_SET_MAX_DGRAM_SIZE, 0u, GUSBNCM_IF_NCM_COMM, 2u) == 1);
    assert(gusbncm_is_out_data_req(0x21u, GUSBNCM_REQ_SET_NET_ADDRESS, 0u, GUSBNCM_IF_NCM_COMM, 6u) == 1);
    assert(gusbncm_is_out_data_req(0x21u, GUSBNCM_REQ_SET_CRC_MODE, 1u, GUSBNCM_IF_NCM_COMM, 0u) == 0);

    /* Wrong interface index rejected. */
    assert(gusbncm_handle_control(&cfg, 0xa1u, GUSBNCM_REQ_GET_NTB_PARAMETERS,
        0u, GUSBNCM_IF_ACM_COMM, 28u, NULL, 0u, out, sizeof(out), &out_len) == GUSBNCM_EINVAL);

    /* Interrupt IN notification packets */
    uint8_t nlink[8], nspeed[16];
    assert(gusbncm_build_notify_link(GUSBNCM_IF_NCM_COMM, 1u, nlink) == GUSBNCM_OK);
    assert(nlink[0] == 0xa1u && nlink[1] == 0x00u && gusbncm_get_le16(nlink + 2) == 1u &&
           gusbncm_get_le16(nlink + 4) == GUSBNCM_IF_NCM_COMM && gusbncm_get_le16(nlink + 6) == 0u);
    assert(gusbncm_build_notify_speed(GUSBNCM_IF_NCM_COMM,
        GUSBNCM_HS_BITRATE_BPS, GUSBNCM_HS_BITRATE_BPS, nspeed) == GUSBNCM_OK);
    assert(nspeed[0] == 0xa1u && nspeed[1] == 0x2au && gusbncm_get_le16(nspeed + 6) == 8u &&
           gusbncm_get_le32(nspeed + 8) == 480000000u && gusbncm_get_le32(nspeed + 12) == 480000000u);
}

static void test_composite_descriptors_and_mac(void)
{
    uint8_t dev[GUSBNCM_DEV_DESC_LEN];
    assert(gusbncm_build_device_desc(GUSBNCM_DEFAULT_VID, GUSBNCM_DEFAULT_PID, 0x0100u, dev) == GUSBNCM_OK);
    assert(dev[0] == 18u && dev[1] == 0x01u && dev[4] == 0xefu && dev[5] == 0x02u && dev[6] == 0x01u);
    assert(gusbncm_get_le16(dev + 8) == 0x1209u && gusbncm_get_le16(dev + 10) == 0x0002u);

    uint8_t qual[GUSBNCM_QUALIFIER_DESC_LEN];
    assert(gusbncm_build_qualifier_desc(qual) == GUSBNCM_OK);
    assert(qual[0] == 10u && qual[1] == 0x06u && qual[4] == 0xefu && qual[5] == 0x02u && qual[6] == 0x01u);

    const uint16_t mps_list[2] = { 512u, 64u };
    for (unsigned i = 0u; i < 2u; i++) {
        uint8_t cfg_desc[GUSBNCM_COMPOSITE_CFG_LEN];
        size_t len = 0u;
        assert(gusbncm_build_composite_config_desc(mps_list[i], GUSBNCM_ETH_MAX_LEN, 4u,
            GUSBNCM_CAP_ALL_SUPPORTED,
            cfg_desc, sizeof(cfg_desc), &len) == GUSBNCM_OK);
        assert(len == GUSBNCM_COMPOSITE_CFG_LEN);
        assert(gusbncm_validate_composite_config_desc(cfg_desc, len, mps_list[i]) == GUSBNCM_OK);
        assert(gusbncm_validate_composite_config_desc(cfg_desc, len, mps_list[1u - i]) == GUSBNCM_EFORMAT);

        /* Mutating wTotalLength or duplicating an EP must be caught. */
        uint8_t bad[GUSBNCM_COMPOSITE_CFG_LEN];
        memcpy(bad, cfg_desc, len);
        bad[2] = 0x99u;
        assert(gusbncm_validate_composite_config_desc(bad, len, mps_list[i]) == GUSBNCM_EFORMAT);
        memcpy(bad, cfg_desc, len);
        /* Last EP (offset 153) address byte +2 = 155; duplicate ACM IN (0x81). */
        bad[155] = GUSBNCM_EP_ACM_IN;
        assert(gusbncm_validate_composite_config_desc(bad, len, mps_list[i]) == GUSBNCM_EOVERLAP);
    }

    uint8_t mac[6], mac_str[GUSBNCM_MAC_STR_DESC_LEN];
    size_t str_len = 0u;
    assert(gusbncm_derive_local_mac("ACE5DBG001", mac) == GUSBNCM_OK);
    assert((mac[0] & 0x03u) == 0x02u); /* locally administered, unicast */
    assert(gusbncm_format_mac_usb_string(mac, mac_str, sizeof(mac_str), &str_len) == GUSBNCM_OK);
    assert(str_len == 26u && mac_str[0] == 26u && mac_str[1] == 0x03u);
    for (unsigned i = 0u; i < 12u; i++) {
        uint8_t ch = mac_str[2u + i * 2u];
        assert((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F'));
        assert(mac_str[3u + i * 2u] == 0u);
    }
    assert(gusbncm_derive_local_mac("", mac) == GUSBNCM_EINVAL);
}

static void test_spsc_frame_ring(void)
{
    static struct gusbncm_frame_ring ring;
    static uint8_t fbuf[GUSBNCM_RING_FRAME_CAP + 4u];
    static uint8_t obuf[GUSBNCM_RING_FRAME_CAP];

    gusbncm_ring_reset(&ring);
    assert(gusbncm_ring_count(&ring) == 0u);
    const uint8_t *ptr = NULL;
    size_t flen = 0u;
    assert(gusbncm_ring_peek(&ring, &ptr, &flen) == GUSBNCM_EEMPTY);
    assert(gusbncm_ring_pop(&ring, obuf, sizeof(obuf), &flen) == GUSBNCM_EEMPTY);

    /* Reject undersized and oversized frames. */
    assert(gusbncm_ring_push(&ring, fbuf, 13u) == GUSBNCM_EINVAL);
    assert(gusbncm_ring_push(&ring, fbuf, GUSBNCM_RING_FRAME_CAP + 1u) == GUSBNCM_EINVAL);
    assert(gusbncm_ring_count(&ring) == 0u);

    /* Fill to exact capacity and prove backpressure drop counting. */
    for (unsigned i = 0u; i < GUSBNCM_RING_SLOTS; i++) {
        size_t len = 60u + (size_t)(i * 17u) % 1400u;
        fill_eth_frame(fbuf, len, (uint8_t)i);
        assert(gusbncm_ring_push(&ring, fbuf, len) == GUSBNCM_OK);
    }
    assert(gusbncm_ring_count(&ring) == GUSBNCM_RING_SLOTS);
    assert(gusbncm_ring_push(&ring, fbuf, 64u) == GUSBNCM_EFULL);
    assert(ring.drops == 1u);

    /* Peek does not advance tail until consume. */
    assert(gusbncm_ring_peek(&ring, &ptr, &flen) == GUSBNCM_OK);
    assert(flen == 60u);
    assert(gusbncm_ring_count(&ring) == GUSBNCM_RING_SLOTS);
    gusbncm_ring_consume(&ring);
    assert(gusbncm_ring_count(&ring) == GUSBNCM_RING_SLOTS - 1u);

    /* Verify remaining frames in order. */
    for (unsigned i = 1u; i < GUSBNCM_RING_SLOTS; i++) {
        size_t expect_len = 60u + (size_t)(i * 17u) % 1400u;
        fill_eth_frame(fbuf, expect_len, (uint8_t)i);
        assert(gusbncm_ring_pop(&ring, obuf, sizeof(obuf), &flen) == GUSBNCM_OK);
        assert(flen == expect_len && memcmp(obuf, fbuf, expect_len) == 0);
    }
    assert(gusbncm_ring_count(&ring) == 0u);

    /* Unsigned 32-bit head/tail wraparound proof across UINT32_MAX. */
    ring.head = 0xfffffff8u;
    ring.tail = 0xfffffff8u;
    for (unsigned i = 0u; i < 200u; i++) {
        size_t len = 64u + (i % 64u);
        fill_eth_frame(fbuf, len, (uint8_t)i);
        assert(gusbncm_ring_push(&ring, fbuf, len) == GUSBNCM_OK);
        assert(gusbncm_ring_count(&ring) == 1u);
        assert(gusbncm_ring_pop(&ring, obuf, sizeof(obuf), &flen) == GUSBNCM_OK);
        assert(flen == len && memcmp(obuf, fbuf, len) == 0);
        assert(gusbncm_ring_count(&ring) == 0u);
    }

    /* Consumer-side drain returns exact count and empties ring. */
    for (unsigned i = 0u; i < 11u; i++) {
        fill_eth_frame(fbuf, 128u, (uint8_t)i);
        assert(gusbncm_ring_push(&ring, fbuf, 128u) == GUSBNCM_OK);
    }
    assert(gusbncm_ring_drain(&ring) == 11u);
    assert(gusbncm_ring_count(&ring) == 0u);
    assert(gusbncm_ring_drain(&ring) == 0u);
}

static void test_ipv4_arp_and_icmp_helpers(void)
{
    uint32_t ip = 0u;
    assert(gusbncm_parse_ipv4("10.77.0.2", &ip) == GUSBNCM_OK && ip == GUSBNCM_DEFAULT_IPV4);
    assert(gusbncm_parse_ipv4("169.254.77.2", &ip) == GUSBNCM_OK && ip == 0xa9fe4d02u);
    assert(gusbncm_parse_ipv4("192.168.1.100", &ip) == GUSBNCM_OK && ip == 0xc0a80164u);
    assert(gusbncm_parse_ipv4("0.0.0.0", &ip) == GUSBNCM_EINVAL);
    assert(gusbncm_parse_ipv4("127.0.0.1", &ip) == GUSBNCM_EINVAL);
    assert(gusbncm_parse_ipv4("224.0.0.1", &ip) == GUSBNCM_EINVAL);
    assert(gusbncm_parse_ipv4("255.255.255.255", &ip) == GUSBNCM_EINVAL);
    assert(gusbncm_parse_ipv4("10.077.0.2", &ip) == GUSBNCM_EINVAL);
    assert(gusbncm_parse_ipv4("10.77.0.256", &ip) == GUSBNCM_EINVAL);
    assert(gusbncm_parse_ipv4("10.77.0.2 ", &ip) == GUSBNCM_EINVAL);
    assert(gusbncm_parse_ipv4("10.77.0", &ip) == GUSBNCM_EINVAL);

    /* RFC 1071 standard checksum vector */
    static const uint8_t rfc_hdr[20] = {
        0x45u, 0x00u, 0x00u, 0x73u, 0x00u, 0x00u, 0x40u, 0x00u,
        0x40u, 0x11u, 0xb8u, 0x61u, 0xc0u, 0xa8u, 0x00u, 0x01u,
        0xc0u, 0xa8u, 0x00u, 0xc7u
    };
    assert(gusbncm_inet_cksum(rfc_hdr, sizeof(rfc_hdr)) == 0u);

    static const uint8_t dev_mac[6] = GUSBNCM_DEFAULT_DEV_MAC_INIT;
    static const uint8_t host_mac[6] = GUSBNCM_DEFAULT_HOST_MAC_INIT;
    uint8_t garp[64], req[64], rep[GUSBNCM_ETH_MAX_LEN];
    size_t glen = 0u, rlen = 0u;

    /* Gratuitous ARP Announcement */
    assert(gusbncm_build_gratuitous_arp(dev_mac, GUSBNCM_DEFAULT_IPV4, garp, sizeof(garp), &glen) == GUSBNCM_OK);
    assert(glen == GUSBNCM_ETH_MIN_WIRE_LEN);
    for (unsigned i = 0u; i < 6u; i++) assert(garp[i] == 0xffu);
    assert(memcmp(garp + 6, dev_mac, 6u) == 0);
    assert(gusbncm_get_be16(garp + 12) == GUSBNCM_ETHERTYPE_ARP);
    assert(gusbncm_get_be32(garp + 28) == GUSBNCM_DEFAULT_IPV4);
    assert(gusbncm_get_be32(garp + 38) == GUSBNCM_DEFAULT_IPV4);

    /* ARP Request -> Reply */
    memset(req, 0, sizeof(req));
    memset(req, 0xff, 6u);
    memcpy(req + 6, host_mac, 6u);
    gusbncm_put_be16(req + 12, GUSBNCM_ETHERTYPE_ARP);
    gusbncm_put_be16(req + 14, 1u);
    gusbncm_put_be16(req + 16, GUSBNCM_ETHERTYPE_IPV4);
    req[18] = 6u; req[19] = 4u;
    gusbncm_put_be16(req + 20, 1u);
    memcpy(req + 22, host_mac, 6u);
    gusbncm_put_be32(req + 28, 0x0a4d0001u); /* 10.77.0.1 */
    gusbncm_put_be32(req + 38, GUSBNCM_DEFAULT_IPV4);

    assert(gusbncm_handle_arp_request(dev_mac, GUSBNCM_DEFAULT_IPV4, req, 60u, rep, sizeof(rep), &rlen) == 1);
    assert(rlen == 60u);
    assert(memcmp(rep + 0, host_mac, 6u) == 0 && memcmp(rep + 6, dev_mac, 6u) == 0);
    assert(gusbncm_get_be16(rep + 20) == 2u);
    assert(memcmp(rep + 22, dev_mac, 6u) == 0 && gusbncm_get_be32(rep + 28) == GUSBNCM_DEFAULT_IPV4);
    assert(memcmp(rep + 32, host_mac, 6u) == 0 && gusbncm_get_be32(rep + 38) == 0x0a4d0001u);

    /* Wrong target IP or multicast SHA rejected */
    gusbncm_put_be32(req + 38, 0x0a4d0099u);
    assert(gusbncm_handle_arp_request(dev_mac, GUSBNCM_DEFAULT_IPV4, req, 60u, rep, sizeof(rep), &rlen) == 0);
    gusbncm_put_be32(req + 38, GUSBNCM_DEFAULT_IPV4);
    req[22] = 0x01u;
    assert(gusbncm_handle_arp_request(dev_mac, GUSBNCM_DEFAULT_IPV4, req, 60u, rep, sizeof(rep), &rlen) == 0);

    /* ICMPv4 Echo Request (both 17 B odd-length short frame and 1400 B MTU payload) */
    const size_t payloads[2] = { 17u, 1400u };
    static uint8_t pkt[GUSBNCM_ETH_MAX_LEN];
    for (unsigned pi = 0u; pi < 2u; pi++) {
        size_t plen = payloads[pi];
        size_t icmp_len = 8u + plen;
        size_t ip_tot = 20u + icmp_len;
        size_t eth_len = 14u + ip_tot;
        memset(pkt, 0, eth_len);
        memcpy(pkt + 0, dev_mac, 6u);
        memcpy(pkt + 6, host_mac, 6u);
        gusbncm_put_be16(pkt + 12, GUSBNCM_ETHERTYPE_IPV4);
        uint8_t *iph = pkt + 14;
        iph[0] = 0x45u; iph[1] = 0u;
        gusbncm_put_be16(iph + 2, (uint16_t)ip_tot);
        gusbncm_put_be16(iph + 4, (uint16_t)(0x1234u + pi));
        gusbncm_put_be16(iph + 6, 0x4000u);
        iph[8] = 128u; iph[9] = 1u;
        gusbncm_put_be32(iph + 12, 0x0a4d0001u);
        gusbncm_put_be32(iph + 16, GUSBNCM_DEFAULT_IPV4);
        gusbncm_put_be16(iph + 10, gusbncm_inet_cksum(iph, 20u));
        uint8_t *icmp = iph + 20;
        icmp[0] = 8u; icmp[1] = 0u;
        gusbncm_put_be16(icmp + 4, 0x4242u);
        gusbncm_put_be16(icmp + 6, (uint16_t)(pi + 1u));
        for (size_t k = 0u; k < plen; k++) icmp[8u + k] = (uint8_t)((k * 13u + pi + 3u) & 0xffu);
        gusbncm_put_be16(icmp + 2, gusbncm_inet_cksum(icmp, icmp_len));

        assert(gusbncm_handle_icmp_echo(dev_mac, GUSBNCM_DEFAULT_IPV4, pkt, eth_len, rep, sizeof(rep), &rlen) == 1);
        assert(rlen == (eth_len < 60u ? 60u : eth_len));
        assert(memcmp(rep + 0, host_mac, 6u) == 0 && memcmp(rep + 6, dev_mac, 6u) == 0);
        assert(gusbncm_inet_cksum(rep + 14, 20u) == 0u);
        assert(gusbncm_get_be32(rep + 14 + 12) == GUSBNCM_DEFAULT_IPV4);
        assert(gusbncm_get_be32(rep + 14 + 16) == 0x0a4d0001u);
        assert(rep[14 + 20] == 0u && rep[14 + 21] == 0u);
        assert(gusbncm_inet_cksum(rep + 14 + 20, icmp_len) == 0u);
        assert(memcmp(rep + 14 + 20 + 8, icmp + 8, plen) == 0);

        /* Bad ICMP checksum or fragmented IP must be ignored */
        pkt[eth_len - 1u] ^= 0x01u;
        assert(gusbncm_handle_icmp_echo(dev_mac, GUSBNCM_DEFAULT_IPV4, pkt, eth_len, rep, sizeof(rep), &rlen) == 0);
        pkt[eth_len - 1u] ^= 0x01u;
        gusbncm_put_be16(iph + 6, 0x2000u); /* MF flag */
        gusbncm_put_be16(iph + 10, 0u);
        gusbncm_put_be16(iph + 10, gusbncm_inet_cksum(iph, 20u));
        assert(gusbncm_handle_icmp_echo(dev_mac, GUSBNCM_DEFAULT_IPV4, pkt, eth_len, rep, sizeof(rep), &rlen) == 0);
    }
}

int main(void)
{
    test_crc32_and_alignment();
    test_pack_unpack_roundtrip();
    test_capacity_and_short_packet_zlp();
    test_chained_ndp_and_adversarial_rx();
    test_ep0_control_and_notifications();
    test_composite_descriptors_and_mac();
    test_spsc_frame_ring();
    test_ipv4_arp_and_icmp_helpers();
    puts("USB CDC-NCM 1.0: NTH16/NDP16 framing, CRC32, ZLP, EP0 control, SPSC ring, ARP/ICMPv4, and Composite IAD descriptors passed");
    return 0;
}
