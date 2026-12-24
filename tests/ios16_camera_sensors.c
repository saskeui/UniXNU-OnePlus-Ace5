/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Unit tests for ios16/camera/giulia_camera_sensors.h (Ace 5 4-camera table).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "giulia_camera_sensors.h"

int main(void)
{
    assert(gcam_validate_ace5_sensor_table() == 0);
    assert(gcam_gpio_is_tz_reserved(36u) == 1);
    assert(gcam_gpio_is_tz_reserved(39u) == 1);
    assert(gcam_gpio_is_tz_reserved(74u) == 1);
    assert(gcam_gpio_is_tz_reserved(101u) == 0);
    assert(gcam_gpio_is_tz_reserved(82u) == 0);

    assert(strcmp(k_gcam_ace5_sensors[0].name, "IMX906") == 0);
    assert(strcmp(k_gcam_ace5_sensors[1].name, "IMX355") == 0);
    assert(strcmp(k_gcam_ace5_sensors[2].name, "OV02B") == 0);
    assert(strcmp(k_gcam_ace5_sensors[3].name, "IMX480") == 0);
    assert(k_gcam_ace5_sensors[0].expected_chip_id == 0x0906u);
    assert(k_gcam_ace5_sensors[3].bus_type == GCAM_BUS_TYPE_GENI_I2C);

    /* Synthetic SM8650 cmd-db VRM table test */
    {
        uint8_t db[256];
        uint32_t addr = 0u;
        memset(db, 0, sizeof(db));
        /* version=1, magic=0x0c0330db */
        db[0] = 1u;
        db[4] = 0xdbu; db[5] = 0x30u; db[6] = 0x03u; db[7] = 0x0cu;
        /* rsc_hdr[0]: slv_id=4 (VRM), hdr_off=0, data_off=48, cnt=2 */
        db[8] = 4u;
        db[10] = 0u;
        db[12] = 48u;
        db[14] = 2u;
        /* entry 0 at 144: "ldom1", addr=0x00031200 */
        memcpy(db + 144, "ldom1", 5);
        db[144 + 16] = 0x00u; db[144 + 17] = 0x12u; db[144 + 18] = 0x03u;
        /* entry 1 at 168: "ldog2", addr=0x00032400 */
        memcpy(db + 168, "ldog2", 5);
        db[168 + 16] = 0x00u; db[168 + 17] = 0x24u; db[168 + 18] = 0x03u;

        assert(gcam_cmd_db_lookup_vrm(db, sizeof(db), "ldom1", &addr) == 0);
        assert(addr == 0x00031200u);
        assert(gcam_cmd_db_lookup_vrm(db, sizeof(db), "ldog2", &addr) == 0);
        assert(addr == 0x00032400u);
        assert(gcam_cmd_db_lookup_vrm(db, sizeof(db), "ldom9", &addr) == -4);
        db[4] = 0x00u;
        assert(gcam_cmd_db_lookup_vrm(db, sizeof(db), "ldom1", &addr) == -3);
    }

    printf("ios16_camera_sensors: ALL PASS (4 sensors + cmd-db VRM verified, 0 TZ GPIOs)\n");
    return 0;
}
