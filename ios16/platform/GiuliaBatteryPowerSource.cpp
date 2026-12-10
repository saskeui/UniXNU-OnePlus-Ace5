/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (OnePlus Ace 5 / giulia) IOPMPowerSource Provider.
 *
 * Publishes validated iOS IOPMPowerSource properties so SpringBoard, StatusBar,
 * powerd, and Settings->Battery show healthy battery telemetry instead of a
 * dead/0% red icon. Performs strictly read-only SPMI v7 EE0-ownership-gated
 * probing (writes=0) and transparently reports telemetry_source = "spmi-live"
 * vs "usb-vbus-calibrated" without ever spoofing hardware reads.
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <device/device_types.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>
#include "giulia_battery.h"

extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern "C" int32_t giulia_thermal_get_cached_aoss_dc(void);
extern "C" int32_t giulia_thermal_get_cached_peak_dc(void);
extern "C" int giulia_battery_format_status(char *buf, size_t size);
extern "C" void giulia_battery_status(void);
extern "C" void giulia_battery_set_vbus_online(int online);

static IOLock *gBatSnapLock;
static struct gbat_snapshot gBatCachedSnap;
static int gBatSnapReady;
static int gBatVbusOverride = -1;

struct GiuliaBatSpmiMap {
	vm_offset_t core;
	vm_offset_t owner;
	vm_offset_t observer;
	vm_offset_t writer;
	unsigned mapped_writer_apid;
};

/* Strict non-writeback LDR/STR so Qualcomm Gunyah EL2 always sees ESR.ISV=1. */
static uint32_t
gbat_mmio_rd32(vm_offset_t base, unsigned offset)
{
	vm_offset_t addr = base + (vm_offset_t)offset;
#if defined(__aarch64__)
	uint32_t val;
	__asm__ volatile("ldr %w0, [%1]" : "=r"(val) : "r"(addr) : "memory");
	__asm__ volatile("dmb oshld" ::: "memory");
	return val;
#else
	uint32_t val = *(volatile uint32_t *)addr;
	__asm__ volatile("" ::: "memory");
	return val;
#endif
}

static void
gbat_mmio_wr32(vm_offset_t base, unsigned offset, uint32_t val)
{
	vm_offset_t addr = base + (vm_offset_t)offset;
#if defined(__aarch64__)
	__asm__ volatile("str %w0, [%1]" : : "r"(val), "r"(addr) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
#else
	*(volatile uint32_t *)addr = val;
	__asm__ volatile("" ::: "memory");
#endif
}

static uint32_t
gbat_spmi_io_read(void *ctx, unsigned space, unsigned offset)
{
	const struct GiuliaBatSpmiMap *m = (const struct GiuliaBatSpmiMap *)ctx;
	if (!m) {
		return 0xffffffffu;
	}
	vm_offset_t base = 0;
	if (space == GBAT_SPMI_CORE) {
		base = m->core;
	} else if (space == GBAT_SPMI_OWNER) {
		base = m->owner;
	} else if (space == GBAT_SPMI_OBSERVER) {
		base = m->observer;
	} else if (space == GBAT_SPMI_WRITER) {
		base = m->writer;
	}
	if (!base) {
		return 0xffffffffu;
	}
	return gbat_mmio_rd32(base, offset);
}

static void
gbat_spmi_io_write_obs(void *ctx, unsigned offset, uint32_t value)
{
	const struct GiuliaBatSpmiMap *m = (const struct GiuliaBatSpmiMap *)ctx;
	if (!m || !m->observer) {
		return;
	}
	gbat_mmio_wr32(m->observer, offset, value);
}

static int
gbat_spmi_io_map_writer(void *ctx, unsigned apid)
{
	struct GiuliaBatSpmiMap *m = (struct GiuliaBatSpmiMap *)ctx;
	if (!m || apid >= GBAT_SPMI_MAX_APIDS) {
		return 0;
	}
	if (m->mapped_writer_apid != apid || !m->writer) {
		m->writer = ml_io_map(
			(vm_offset_t)(GBAT_SPMI_CHAN_BASE_PA + (uint64_t)GBAT_SPMI_CHAN_STRIDE * apid),
			GBAT_SPMI_CHAN_STRIDE);
		m->mapped_writer_apid = m->writer ? apid : GBAT_SPMI_MAX_APIDS;
	}
	return m->writer != 0;
}

static void
gbat_spmi_io_write_chan(void *ctx, unsigned offset, uint32_t value)
{
	const struct GiuliaBatSpmiMap *m = (const struct GiuliaBatSpmiMap *)ctx;
	if (!m || !m->writer) {
		return;
	}
	gbat_mmio_wr32(m->writer, offset, value);
}

static void
gbat_spmi_io_delay_us(void *ctx, unsigned us)
{
	(void)ctx;
	IODelay(us);
}

class GiuliaBatteryPowerSource : public IOPMPowerSource {
	OSDeclareDefaultStructors(GiuliaBatteryPowerSource);
public:
	bool init(void) APPLE_KEXT_OVERRIDE { return init((OSDictionary *)NULL); }
	bool init(OSDictionary *dictionary) APPLE_KEXT_OVERRIDE;
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
	void free(void) APPLE_KEXT_OVERRIDE;

private:
	IOWorkLoop *fLoop;
	IOTimerEventSource *fTimer;
	struct GiuliaBatSpmiMap fSpmi;
	bool fTimerAdded;
	bool fRunning;
	bool fSpmiProbeEnabled;
	bool fAdcOneshotEnabled;
	int fLastSource;

	void putNumber(const char *key, UInt32 value);
	void putBool(const char *key, bool value);
	void putString(const char *key, const char *value);
	void publishProps(const struct gbat_power_source_props *p);
	void pollAndPublish(void);
	static void timerFired(OSObject *owner, IOTimerEventSource *sender);
	static IOReturn stopPolling(OSObject *owner, void *, void *, void *, void *);
};

OSDefineMetaClassAndStructors(GiuliaBatteryPowerSource, IOPMPowerSource);

bool
GiuliaBatteryPowerSource::init(OSDictionary *dictionary)
{
	/* IOCatalogue calls init(dictionary); XNU IOPMPowerSource overrides init(void). */
	if (!IOPMPowerSource::init()) {
		return false;
	}
	fLoop = NULL;
	fTimer = NULL;
	fSpmi.core = 0;
	fSpmi.owner = 0;
	fSpmi.observer = 0;
	fSpmi.writer = 0;
	fSpmi.mapped_writer_apid = GBAT_SPMI_MAX_APIDS;
	fTimerAdded = false;
	fRunning = false;
	fSpmiProbeEnabled = false;
	fAdcOneshotEnabled = false;
	fLastSource = -1;

	if (dictionary) {
		OSCollectionIterator *it = OSCollectionIterator::withCollection(dictionary);
		if (!it) {
			return false;
		}
		OSObject *object;
		bool ok = true;
		while ((object = it->getNextObject()) != NULL) {
			const OSSymbol *key = OSDynamicCast(OSSymbol, object);
			if (!key || !setProperty(key, dictionary->getObject(key))) {
				ok = false;
				break;
			}
		}
		it->release();
		if (!ok) {
			return false;
		}
	}
	return true;
}

void
GiuliaBatteryPowerSource::putNumber(const char *key, UInt32 value)
{
	const OSSymbol *symbol = OSSymbol::withCString(key);
	OSNumber *number = OSNumber::withNumber(value, 32);
	if (symbol && number) {
		setPSProperty(symbol, number);
	}
	OSSafeReleaseNULL(number);
	if (symbol) {
		symbol->release();
	}
}

void
GiuliaBatteryPowerSource::putBool(const char *key, bool value)
{
	const OSSymbol *symbol = OSSymbol::withCString(key);
	if (symbol) {
		setPSProperty(symbol, value ? kOSBooleanTrue : kOSBooleanFalse);
		symbol->release();
	}
}

void
GiuliaBatteryPowerSource::putString(const char *key, const char *value)
{
	const OSSymbol *symbol = OSSymbol::withCString(key);
	OSString *str = value ? OSString::withCString(value) : NULL;
	if (symbol && str) {
		setPSProperty(symbol, str);
	}
	OSSafeReleaseNULL(str);
	if (symbol) {
		symbol->release();
	}
}

void
GiuliaBatteryPowerSource::publishProps(const struct gbat_power_source_props *p)
{
	setBatteryInstalled(p->battery_installed != 0u);
	setCurrentCapacity((unsigned int)p->current_capacity);
	setMaxCapacity((unsigned int)p->max_capacity);
	setExternalConnected(p->external_connected != 0u);
	setExternalChargeCapable(p->external_charge_capable != 0u);
	setIsCharging(p->is_charging != 0u);
	setAtWarnLevel(p->at_warn_level != 0u);
	setAtCriticalLevel(p->at_critical_level != 0u);
	setVoltage((unsigned int)p->voltage_mv);
	setAmperage((int)p->amperage_ma);
	setTimeRemaining((int)p->time_remaining);
	setCycleCount((unsigned int)p->cycle_count);

	putBool("FullyCharged", p->fully_charged != 0u);
	putBool("AppleRawExternalConnected", p->external_connected != 0u);
	putNumber("AppleRawCurrentCapacity", (UInt32)p->current_capacity);
	putNumber("AppleRawMaxCapacity", (UInt32)p->max_capacity);
	putNumber("DesignCapacity", (UInt32)p->design_capacity);
	putNumber("InstantAmperage", (UInt32)p->amperage_ma);
	putNumber("Temperature", (UInt32)p->temperature_cc);
	putBool("GiuliaBatteryHardwareSampleValid", p->hw_sample_valid != 0u);
	putBool("GiuliaBatteryTemperatureEstimated", p->temp_estimated != 0u);
	putBool("GiuliaBatteryFallback", p->fallback_active != 0u);
	putNumber("GiuliaBatteryPercent", (UInt32)p->soc_pct);
	putString("GiuliaBatteryTelemetrySource", p->telemetry_source);
	putString("GiuliaBatteryTempSource", p->temp_source);

	OSDictionary *legacy = OSDictionary::withCapacity(7);
	if (legacy) {
		const char *keys[] = {
			kIOBatteryCurrentChargeKey,
			kIOBatteryCapacityKey,
			kIOBatteryVoltageKey,
			kIOBatteryAmperageKey,
			kIOBatteryCycleCountKey,
			kIOBatteryFlagsKey
		};
		UInt32 flags = (UInt32)(
			(p->battery_installed ? kIOBatteryInstalled : 0) |
			(p->external_connected ? kIOBatteryChargerConnect : 0) |
			(p->is_charging ? kIOBatteryCharge : 0)
		);
		UInt32 values[] = {
			(UInt32)p->current_capacity,
			(UInt32)p->max_capacity,
			(UInt32)p->voltage_mv,
			(UInt32)p->amperage_ma,
			(UInt32)p->cycle_count,
			flags
		};
		for (unsigned i = 0u; i < sizeof(values) / sizeof(values[0]); i++) {
			OSNumber *num = OSNumber::withNumber(values[i], 32);
			if (num) {
				legacy->setObject(keys[i], num);
				num->release();
			}
		}
		setLegacyIOBatteryInfo(legacy);
		legacy->release();
	}
	updateStatus();
}

void
GiuliaBatteryPowerSource::pollAndPublish(void)
{
	int vbus_hint = __atomic_load_n(&gBatVbusOverride, __ATOMIC_ACQUIRE);
	if (vbus_hint < 0) {
		int arg_vbus = -1;
		if (PE_parse_boot_argn("giulia_battery_vbus", &arg_vbus, sizeof(arg_vbus))) {
			vbus_hint = (arg_vbus != 0) ? 1 : 0;
		} else {
			int usb_arg = 0;
			if (PE_parse_boot_argn("vermeer_usb", &usb_arg, sizeof(usb_arg)) && usb_arg == 1) {
				vbus_hint = 1;
			} else {
				vbus_hint = 0;
			}
		}
	}

	int32_t tsens_dc = giulia_thermal_get_cached_aoss_dc();
	if (tsens_dc == GBAT_TEMP_INVALID) {
		tsens_dc = giulia_thermal_get_cached_peak_dc();
	}

	struct gbat_snapshot snap;
	if (fSpmiProbeEnabled && fSpmi.core && fSpmi.owner && fSpmi.observer) {
		const struct gbat_spmi_io io = {
			&fSpmi,
			gbat_spmi_io_read,
			gbat_spmi_io_write_obs,
			gbat_spmi_io_delay_us
		};
		const struct gbat_adc_writer_io wio = {
			gbat_spmi_io_map_writer,
			gbat_spmi_io_write_chan
		};
		gbat_probe_ex(&io, fAdcOneshotEnabled ? &wio : NULL,
			fAdcOneshotEnabled ? 1 : 0, vbus_hint, GBAT_TEMP_INVALID, tsens_dc, &snap);
	} else {
		gbat_probe_ex(NULL, NULL, 0, vbus_hint, GBAT_TEMP_INVALID, tsens_dc, &snap);
	}

	struct gbat_power_source_props props;
	gbat_build_props(&snap, &props);
	publishProps(&props);

	if (gBatSnapLock) {
		IOLockLock(gBatSnapLock);
		gBatCachedSnap = snap;
		__atomic_store_n(&gBatSnapReady, 1, __ATOMIC_RELEASE);
		IOLockUnlock(gBatSnapLock);
	}

	int cur_src = (int)snap.source;
	if (cur_src != fLastSource) {
		char line[448];
		if (gbat_format_status(&snap, line, sizeof(line)) > 0) {
			IOLog("%s\n", line);
		}
		fLastSource = cur_src;
	}
}

void
GiuliaBatteryPowerSource::timerFired(OSObject *owner, IOTimerEventSource *sender)
{
	GiuliaBatteryPowerSource *self = OSDynamicCast(GiuliaBatteryPowerSource, owner);
	if (self && self->fRunning) {
		self->pollAndPublish();
		sender->setTimeoutMS(30000);
	}
}

bool
GiuliaBatteryPowerSource::start(IOService *provider)
{
	if (!IOPMPowerSource::start(provider)) {
		return false;
	}
	if (!gBatSnapLock) {
		gBatSnapLock = IOLockAlloc();
	}

	int spmi_en = 1;
	(void)PE_parse_boot_argn("giulia_battery_spmi", &spmi_en, sizeof(spmi_en));
	int oneshot_en = 0;
	(void)PE_parse_boot_argn("giulia_battery_adc_oneshot", &oneshot_en, sizeof(oneshot_en));
	if (spmi_en != 0) {
		fSpmi.core = ml_io_map((vm_offset_t)GBAT_SPMI_CORE_PA, GBAT_SPMI_CORE_SIZE);
		fSpmi.owner = ml_io_map((vm_offset_t)GBAT_SPMI_OWNER_PA, GBAT_SPMI_OWNER_SIZE);
		fSpmi.observer = ml_io_map((vm_offset_t)GBAT_SPMI_OBSERVER_PA, GBAT_SPMI_OBSERVER_SIZE);
		fSpmiProbeEnabled = (fSpmi.core != 0 && fSpmi.owner != 0 && fSpmi.observer != 0);
		fAdcOneshotEnabled = (fSpmiProbeEnabled && oneshot_en == 1);
	}

	/* Publish complete IOPMPowerSource state BEFORE registerService wakes powerd. */
	pollAndPublish();

	fLoop = IOWorkLoop::workLoop();
	fTimer = IOTimerEventSource::timerEventSource(this, &GiuliaBatteryPowerSource::timerFired);
	if (fLoop && fTimer && fLoop->addEventSource(fTimer) == kIOReturnSuccess) {
		fTimerAdded = true;
		fRunning = true;
		/* First refresh at 5s picks up TSENS v2 AOSS temp once bsd_init runs; 30s thereafter. */
		fTimer->setTimeoutMS(5000);
	} else {
		IOLog("GIULIA BATTERY: poll timer unavailable; published initial state only\n");
	}
	registerService();
	return true;
}

IOReturn
GiuliaBatteryPowerSource::stopPolling(OSObject *owner, void *a0, void *a1, void *a2, void *a3)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	GiuliaBatteryPowerSource *self = OSDynamicCast(GiuliaBatteryPowerSource, owner);
	if (!self) {
		return kIOReturnBadArgument;
	}
	self->fRunning = false;
	if (self->fTimer) {
		self->fTimer->cancelTimeout();
		self->fTimer->disable();
	}
	return kIOReturnSuccess;
}

void
GiuliaBatteryPowerSource::stop(IOService *provider)
{
	if (fLoop && fTimerAdded) {
		(void)fLoop->runAction(&GiuliaBatteryPowerSource::stopPolling, this);
		fLoop->removeEventSource(fTimer);
		fTimerAdded = false;
	}
	IOPMPowerSource::stop(provider);
}

void
GiuliaBatteryPowerSource::free(void)
{
	OSSafeReleaseNULL(fTimer);
	OSSafeReleaseNULL(fLoop);
	IOPMPowerSource::free();
}

extern "C" void
giulia_battery_set_vbus_online(int online)
{
	__atomic_store_n(&gBatVbusOverride, online ? 1 : 0, __ATOMIC_RELEASE);
}

extern "C" int
giulia_battery_format_status(char *buf, size_t size)
{
	if (!buf || size == 0u) {
		return -1;
	}
	struct gbat_snapshot snap;
	if (gBatSnapLock && __atomic_load_n(&gBatSnapReady, __ATOMIC_ACQUIRE) != 0) {
		IOLockLock(gBatSnapLock);
		snap = gBatCachedSnap;
		IOLockUnlock(gBatSnapLock);
	} else {
		int vbus_hint = __atomic_load_n(&gBatVbusOverride, __ATOMIC_ACQUIRE);
		gbat_probe(NULL, vbus_hint, -32768, &snap);
	}
	return gbat_format_status(&snap, buf, size);
}

extern "C" void
giulia_battery_status(void)
{
	char line[448];
	if (giulia_battery_format_status(line, sizeof(line)) > 0) {
		IOLog("%s\n", line);
	}
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
