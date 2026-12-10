/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Input sink contract. The GUI adapter implements it; physical drivers do
 * not access display objects, HID classes, or each other's private state.
 * Returns are acceptance/readiness, not hardware readiness guarantees.
 */
#ifndef GIULIA_INPUT_PROVIDER_H
#define GIULIA_INPUT_PROVIDER_H
#ifdef __cplusplus
extern "C" {
#endif
int giulia_physical_button(unsigned usage, unsigned down);
int giulia_slider_ring(unsigned enabled);
unsigned giulia_remote_ready(void);
void sweet_hid_touch(int finger, int down, int x, int y);
int giulia_display_is_off(void);
void giulia_display_register_wake(void (*callback)(void));
void giulia_display_unregister_wake(void (*callback)(void));
void giulia_display_register_power_state(void (*callback)(int));
void giulia_display_unregister_power_state(void (*callback)(int));
void giulia_cpufreq_boost(void);
void giulia_power_on_display_state(int display_on);
int giulia_display_dpu_status(void);
int giulia_display_dpu_flip(void);
int giulia_display_set_brightness_pct(unsigned percent);
int giulia_display_set_hz(unsigned hz);
#ifdef __cplusplus
}
#endif
#endif
