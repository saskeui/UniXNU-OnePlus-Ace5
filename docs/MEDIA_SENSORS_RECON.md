# SM8650 (OnePlus Ace 5 / `giulia`) Media, Camera, Sensors, GNSS & NFC Recon

> **Status (honest boundary):** Board-exact hardware reconnaissance, evidence manifest ([`hardware/sm8650-media-sensors.json`](../hardware/sm8650-media-sensors.json)), strictly read-only clock/GDSC-gated probe ([`ios16/platform/giulia_media_sensors_probe.h`](../ios16/platform/giulia_media_sensors_probe.h)), and host C11/C++14 ASan+UBSan + AArch64 freestanding verification ([`tests/ios16_media_sensors_probe.c`](../tests/ios16_media_sensors_probe.c)). **No live on-device video decode, camera capture, SSC sensor streaming, GNSS fix, or NFC NCI transaction has been executed yet.**

## 1. Ground-Truth Hardware Provenance

Every physical address, clock ID, GDSC offset, SMMU Stream ID (SID), GPIO number, PAS ID, and reserved-memory span in this document and probe header is extracted directly from OnePlus Ace 5 (`PKG110` / `giulia` / `oplusboot.prjname=23851`, SM8650 `pineapple`) live dumps and pinned BSP sources:

| Artifact | Path / Commit | SHA-256 |
|---|---|---|
| Live Android DTB | `/home/lzy/ace5-stock/dtb/runtime.dtb` | `ee9f9559abd1c4760d696fc7eef91e8dab250a862b07001809ae2eb873c7c50d` |
| Decoded Live DTS (36,679 lines) | `/home/lzy/ace5-stock/dtb/runtime.dts` | `81e398e3cc726c17a09eb76b3215d3250295937fbbb1a0b2e44379943c3681f9` |
| Live `/proc/iomem` | `/home/lzy/ace5-stock/gpt/iomem.txt` | `123443905bfc07dce86f5e527c00fee54ff1d63dff3139aa3978fbd437bab19b` |
| Stock `modem_a.img` PDR JSONs | `/image/{adspr,adsps,adspua,battmgr,cdspr,modemr}.jsn` | Read directly from `modem_a.img` FAT |
| OnePlus SM8650 Kernel BSP | `OnePlusOSS/android_kernel_oneplus_sm8650` | `d763ed47deec55451366c1187f813f2f309d88a7` |
| OnePlus SM8650 Modules & DT | `OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8650` | `453d8875f815bf9dfad9035982861226a4823a6c` |

### Gunyah Hypervisor & Reserved-Memory Exclusion Guard

`giulia_media_sensors_probe.h` enforces `gmsp_validate_phys_span()` and `gmsp_validate_mmio_access()` before every read:

- **Forbidden hypervisor spans (rejected with `GMSP_E_HYP_OVERLAP`):**
  - `/reserved-memory/gunyah_hyp_region@80000000` (`runtime.dts:L52-L56`): `0x80000000`, size `0x00e00000` (14 MiB, `no-map`)
  - `/reserved-memory/cpusys_vm_region@80e00000` (`runtime.dts:L58-L62`): `0x80e00000`, size `0x00400000` (4 MiB, `no-map`)
- **Firmware `no-map` regions (verified non-overlapping):**
  - `camera_region@9b300000` (`L235-L239`): `0x9b300000`, `0x00800000` (8 MiB, PAS 33, `CAMERA_ICP`)
  - `video_region@9bb00000` (`L241-L245`): `0x9bb00000`, `0x00800000` (8 MiB, PAS 9, `vpu33_4v.mbn`)
  - `cvp_region@9c300000` (`L247-L251`): `0x9c300000`, `0x00700000` (7 MiB, PAS 26, `evass`)
  - `adspslpi_region@9df00000` (`L271-L275`): `0x9df00000`, `0x05280000` (82.5 MiB, PAS 1, ADSP + `sensor_pd`)
  - `mpss_region@8bc00000` (`L146-L150`): `0x8bc00000`, `0x0f400000` (244 MiB, PAS 4, MPSS + `gps/gps_service`)

---

## 2. Hardware Video Codec: SM8650 Iris VPU v3.3 (`qcom,sm8650-vidc-v2`)

### 2.1 Verified Hardware Map

- **Core MMIO:** `/soc/qcom,vidc@aa00000` (`runtime.dts:L24537-L24607`, `iomem.txt`: `0aa00000-0aaeffff`), `reg = <0xaa00000 0xf0000>` (960 KiB), GIC SPI 174 (INTID 206).
- **Clock Controller (`videocc-v2`):** `/soc/clock-controller@aaf0000` (`L8865-L8876`, `iomem.txt`: `0aaf0000-0aafffff`), `compatible = "qcom,pineapple-videocc-v2"`, `reg = <0xaaf0000 0x10000>`.
- **PAS & Firmware:** PAS ID **9** (`msm_vidc_pineapple.c:2914-2917`), firmware `vpu33_4v.mbn` (`VPU_VERSION_IRIS33`), loaded into `/reserved-memory/video_region@9bb00000` (8 MiB).
- **GCC Prerequisites (`0x00100000`, `gcc-pineapple.c`):**
  - `gcc_video_ahb_clk` (ID `0xbb`, CBCR `0x32004`, `L4367`) — **Gate 1 before touching `0x0aaf0000`**
  - `gcc_video_xo_clk` (CBCR `0x32030`, `L4368`)
  - `gcc_video_axi0_clk` (ID `0xbc`, CBCR `0x32018`, HWCG bit 1, `L4036`) — **Required for Iris VPU**
  - `gcc_video_axi1_clk` (ID `0xbd`, CBCR `0x32024`, HWCG bit 1, `L4051`) — CVP/EVA (`qcom,cvp@ab00000`, PAS 26)
- **VideoCC v2 GDSCs & Clocks (`0x0aaf0000`, `runtime.dts:L16353-L16401`, `videocc-pineapple.c`):**
  - `video_cc_mvs0c_gdsc` (`0x0aaf804c`, offset `0x804c`, parent MMCX `pm_v6d_s3_mmcx_voter_level`) — controller/Xtensa domain (**Gate 2**)
  - `video_cc_mvs0c_clk` (CBCR `0x8064`) — controller clock (**Gate 2**)
  - `video_cc_mvs0_gdsc` (`0x0aaf80a4`, offset `0x80a4`, parent `mvs0c`, HW-trigger capable) — codec core domain (**Gate 3**)
  - `video_cc_mvs0_clk` (CBCR `0x80b8`, HWCG bit 1), `video_cc_mvs0_clk_src` (`0x8000`)
- **APPS SMMU (`0x15000000`) Context Banks (`runtime.dts:L24555-L24606`):**
  - `non_secure_pixel_cb`: SID `0x1947` (mask `0x00`), IOVA `[0x00100000, 0xe0000000)`, `dma-coherent`
  - `non_secure_cb`: SID `0x1940` (mask `0x00`), IOVA `[0x25800000, 0xe0000000)`, `dma-coherent` (firmware + HFI queues + bitstream)
  - Secure CBs: `secure_non_pixel_cb` (SID `0x1944`, VMID 11), `secure_bitstream_cb` (SID `0x1941` mask `0x04`, VMID 9), `secure_pixel_cb` (SID `0x1943`, VMID 10)
- **Codec Capabilities (`msm_vidc_pineapple.c:285-291,404-442`):**
  - Decode: H.264/AVC, H.265/HEVC, VP9 (up to 4K), AV1, HEIC — up to 8192×8192, 8× 4K or 2× 8K sessions.
  - Encode: H.264/AVC, H.265/HEVC, HEIC — up to 8192×8192.

### 2.2 `VideoToolbox` / `libredwood-vt` Bridge Feasibility & Roadmap

On iOS 16, `VideoToolbox.framework` delegates hardware decode/encode to Apple's `AppleVXD` / `AppleAVE` IOKit user-clients and expects zero-copy NV12 (`420v`/`420f`) or 10-bit P010 (`x420`) `IOSurface` planes. On SM8650:

1. **Why hardware decode is feasible (and where the boundary is):**
   - Non-secure decode (`non_secure_cb` `0x1940` + `non_secure_pixel_cb` `0x1947`) requires NO Widevine/DRM TA — only PAS 9 TZ authentication (`vpu33_4v.mbn` into `0x9bb00000`), MMCX + `mvs0c`/`mvs0` GDSCs, and APPS SMMU Stage-1 mappings for HFI queues + `IOSurface` backing pages.
   - Iris VPU v3.3 natively outputs linear NV12 / P010 (as well as Qualcomm UBWC NV12); requesting linear NV12/P010 via HFI v2 avoids UBWC tile-conversion overhead and maps directly onto standard iOS `IOSurface` 2-plane buffers consumed by `IOMobileFramebuffer` / Adreno 750v2.
   - **DRM / FairPlay boundary:** Secure playback (`secure_*_cb`, VMIDs 9/10/11) requires Qualcomm TrustZone CPZ/HDCP session keys and cannot emulate Apple FairPlay DRM. Non-DRM H.264/HEVC/AV1/VP9 (Safari web video, Photos, local MP4/MKV, screen recording) is the realistic target.
2. **Phased Bring-Up Plan:**
   - **Phase V1 (Done here):** Clock/GDSC-gated read-only probe (`gmsp_probe_iris_vpu_ro`) + `platform.pas.probe` check confirming `PAS 9 (iris_vpu)` is supported by Ace 5 TZ.
   - **Phase V2:** Extract stock `vpu33_4v.mbn` from `/vendor/firmware`, boot via SCM PAS 9 (`INIT` / `MEM_SETUP(0x9bb00000, 8 MiB)` / `AUTH_AND_RESET`) after enabling MMCX + `mvs0c` + `mvs0` GDSCs, and verify `CPU_CS_CTRL_STATUS & HFI_CTRL_READY` (`0x0aa00000 + 0x0a004c`).
   - **Phase V3:** Implement minimal Iris HFI v2 ring-buffer transport in an XNU IOKit driver (`GiuliaIrisVPU`) using APPS SMMU SIDs `0x1940`/`0x1947`, exposing a clean `IOUserClient` for H.264/HEVC Annex-B bitstream in -> NV12 `IOSurface` out.
   - **Phase V4 (`libredwood-vt` / VideoToolbox):** Register a userland VideoToolbox decoder plugin (or `libredwood-vt` shim loaded via `/var/jb` into `mediaserverd`/apps) backed by `GiuliaIrisVPU` for H.264/HEVC/AV1 decode, retaining Apple's software decoder as automatic fallback.

---

## 3. Multi-Camera Subsystem: Spectra / Titan 880 ISP

### 3.1 Verified Hardware Map

- **CamCC v2:** `/soc/clock-controller@ade0000` (`L8800-L8813`, `iomem.txt`: `0ade0000-0adfffff`), `compatible = "qcom,pineapple-camcc-v2"`, `reg = <0xade0000 0x20000>`, gated on `gcc_camera_ahb_clk` (`0x26004`).
- **Cam CRM / CESTA:** `/soc/crm@add7000` (`L8503-L8514`, `0x0add7000/0x2000`, SPI 121).
- **CamCC GDSCs (`L15925-L16058`):** `titan_top` (`0x0adf32bc`, offset `0x132bc`), `bps` (`0x10004`), `ipe0` (`0x10080`), `sbi` (`0x100e4`), `ife0` (`0x11004`), `ife1` (`0x12004`), `ife2` (`0x12054`), `sfe0..2` (`0x13058`/`0x130a8`/`0x130f8`).
- **Core ISP Blocks:**
  - `qcom,cam-cpas@ac13000` (`L33408-L34142`): CPAS Top `0x0ac13000/0x1000` (`+0x00` `CAM_VERSION`, `+0x04` `CPAS_VERSION`), CAMNOC `0x0ac19000/0xac80`, SPI 459.
  - `qcom,icp@ac00000` (`L34657-L34686`): `qcom,cam-icp_v2_1`, CSR `0x0ac01000/0x1000` (`+0x0c` `SYS_STATUS`), WD0 `0x0ac04000/0x1000`, **`fw-pas-id = 33` (`0x21`)**, `fw_name = "CAMERA_ICP"`, `camera_region@9b300000` (8 MiB), SPI 463.
  - Front-end / Back-end pipelines: 3× `qcom,vfe880` (`ife0@ac62000`, `ife1@ac71000`, `ife2@ac80000`), 2× `qcom,vfe-lite880` (`ife-lite0@accb000`, `ife-lite1@acd0000`), `ipe0@ac42000` (`qcom,cam-ipe680`), `bps@ac2c000` (`qcom,cam-bps880`), `cre@acfc000`, `jpegenc0@ac2a000`, `jpegdma0@ac2b000`.
  - 3× CCI controllers: `cci0@ac15000` (SPI 426), `cci1@ac16000` (SPI 427), `cci2@ac17000` (SPI 428).
  - 6× CSIPHY v2.2.0 (`0x0ace4000..0x0acee000`, 8 KiB each; `csiphy1` carries board-specific `qcom,csiphy-v2.2.0-enhance_giulia`).
  - Camera SMMU CBs (`L33210-L33406`, on `apps-smmu@15000000`): `ife/sfe` (`0x0800` mask `0x20`), `jpeg` (`0x18a0` mask `0x40`), `icp` (`0x1820/0x18c0/0x1800/0x1840/0x1880`), `rt-cdm` (`0x1860`), `cre` (`0x18e0`).
- **Flash LED:** PM8550 SPMI SID 1 `qcom,flash_led@ee00` (`L12794-L12913`, PPID `0x1ee`, `flash_0` & `flash_3` max 1500 mA, `torch_0` & `torch_3` max 500 mA).

### 3.2 Exact Ace 5 (`giulia`) 4-Camera Sensor Topology

| Index | Role | DT Node & Lines | Control Bus | CSIPHY | MCLK / Reset GPIO | Rails (RPMh) | Companion Nodes | SKU-Corroborated Sensor\* |
|---|---|---|---|---|---|---|---|---|
| 0 | Rear Main (Wide) | `cci0/qcom,cam-sensor0` (`L32855-L32898`) | CCI0 M1 (`0x0ac15000`, GPIO 115/116) | CSIPHY1 (`0xace6000`) | MCLK1 GPIO 101 / RST1 GPIO 82 | `pm8010m` L6/L3/L1/L5/L7 | `actuator0`, `ois@0`, `eeprom0` (`0xa0`), `flash1` | **Sony IMX906** 50 MP + OIS (QSC `0x2210`/`0xc00`) |
| 1 | Rear Ultrawide | `cci0/qcom,cam-sensor1` (`L32930-L32963`) | CCI0 M0 (`0x0ac15000`, GPIO 113/114) | CSIPHY0 (`0xace4000`) | MCLK2 GPIO 102 / RST2 GPIO 14 | `pm8010m` L5/L4 + `pm_v6g_l2` | `eeprom1`, `flash3` | **Sony IMX355** 8 MP 120° |
| 2 | Rear Macro | `cci1/qcom,cam-sensor2` (`L33085-L33117`) | CCI1 M0 (`0x0ac16000`, GPIO 117/118) | CSIPHY3 (`0xacea000`) | MCLK0 GPIO 100 / RST5 GPIO 110 | `pm8010m` L4/L5 (no VDIG) | `eeprom2`, `flash2` | **OmniVision OV02B** 2 MP |
| 3 | Front Selfie (AON) | `qupv3_2/i2c@884000/qcom,cam-sensor3` (`L17885-L17918`) | QUPv3_2 SE1 I2C (`0x00884000`, 1 MHz, addr `0x20`, GPIO 4/5) | CSIPHY4 (`0xacec000`) | MCLK4 GPIO 104 / RST4 GPIO 7 | `pm8010m` L4/L2/L5 | `eeprom3` (`0x54`) | **Sony IMX480** 16 MP (`roll=270°`, `aon-camera-id=0`) |

*\*Note on honesty:* `runtime.dts` binds generic `qcom,cam-sensor` / `qcom,cam-i2c-sensor` nodes; the specific sensor model names are corroborated by the physical Ace 5 BOM **and** matching DT electrical signatures (main QSC `0x2210` + OIS/VCM; macro 2-rail VANA+VIO without VDIG; front `roll=270°` + `aon-camera-id=0` on QUP I2C `0x20`/`0x54`). Live chip-ID readback over CCI0/QUP2-SE1 will confirm exact silicon IDs.

### 3.3 Camera Bring-Up Roadmap

1. **Phase C1 (Done here):** Strictly read-only CamCC/CPAS/CCI/ICP/QUP2-SE1/TLMM probe (`gmsp_probe_camera_ro`).
2. **Phase C2 (Sensor Identity):** Power up `pm8010m` LDOs via existing RPMh client, enable `titan_top_gdsc` + `cci0`/`mclk1` (or QUP2 SE1 for front cam), release reset GPIO, and read IMX906/IMX480 chip-ID registers + EEPROM calibration header.
3. **Phase C3 (RAW / IFE-Lite Frame Capture):** Bring up CSIPHY1 + CSID-lite0 + IFE-lite0 (`0x0accb000`, bypasses full ICP firmware!) streaming RAW10 frames via APPS SMMU SID `0x0800` into an `IOSurface` with software debayer preview first.
4. **Phase C4 (Full ISP & iOS `AVCapture`):** Boot `CAMERA_ICP` via PAS 33 into `0x9b300000`, bring up IFE880 + BPS880 + IPE680 + OIS (`ois@0`), and bridge frames to iOS 16 `mediaserverd` / `AVCaptureDevice`.

---

## 4. Sensors: ADSP SSC (`msm/adsp/sensor_pd`) & Direct Hall Sensor

### 4.1 Verified Hardware Map

- **Critical SM8650 Finding:** Ace 5 has **NO standalone SLPI DSP**. Sensors execute inside the merged ADSP+SLPI image (`adspslpi_region@9df00000`, 82.5 MiB, PAS 1) as Protection Domain **`msm/adsp/sensor_pd`**, proven directly by stock `modem_a.img/image/adsps.jsn` (`sr_domain = msm/adsp/sensor_pd`, `qmi_instance_id = 74`) and `/soc/qcom,msm_fastrpc` (`runtime.dts:L30412`: `qcom,fastrpc-adsp-sensors-pdr`).
- **Transports on `/soc/remoteproc-adsp@03000000` (`L14413-L14494`, remote PID 2, IPCC client 3):**
  - **QMI over GLINK `IPCRTR`** (`L14446-L14451`, `net-id = 2`): carries Qualcomm Sensors Core (SSC) QMI client service (`0x190`, note `qcom,no-wake-svc = <0x190>` right in `L14450`!) — **this is the lowest-friction path to read IMU (accel/gyro), magnetometer, ALS, proximity, and barometer without needing full FastRPC userland DSP shared-heap bring-up!**
  - **FastRPC over GLINK `fastrpcglink-apps-dsp`** (`L14462-L14466`) + `/soc/qcom,msm_fastrpc` (`L30408-L30619`, ADSP SMMU CBs `cb10..cb14`, SIDs `0x1003..0x1007`, 12 MiB `adsp_heap_region`).
  - **Oplus sensor nodes:** `/soc/sensor_fb` (`L32409-L32414`, SMEM ID `0x260`), `/soc/ssc_interactive` (`L32416-L32428`), `/soc/oplus_sensor` (`L32430-L32439`).
- **Direct AP I2C Sensor (Alert Slider):** `/soc/qcom,qupv3_i2c_geni_se@9c0000/i2c@9a0000/magnachip@10` (`L18842-L18863`, `oplus,dhall-ak09970`, I2C Hub SE8 `0x009a0000`, addr `0x10`, GPIO 99 IRQ, `pm_humu_l1` 1.8 V) — already mapped in [`hardware/sm8650-hall-native.json`](../hardware/sm8650-hall-native.json).

### 4.2 Sensors Roadmap (`CoreMotion` / `IOHIDEventService`)

1. **Phase S1:** Confirm UEFI `FULL_ADSP` already-running state via `platform.smem.status` (`adsp(boot=prior-running,rx=1)` in Wave 4C) and open GLINK `IPCRTR` to ADSP.
2. **Phase S2:** Query QRTR service discovery on ADSP for `SNS_CLIENT_SVC` (`0x190` / 400) and `pd-mapper` `msm/adsp/sensor_pd` (`instance=74`); send protobuf-encoded `SNS_SUID_REQ` to enumerate Ace 5's physical IMU, magnetometer, ALS, and proximity SUIDs.
3. **Phase S3:** Subscribe to accel/gyro/mag/ALS streams over QMI `0x190` and publish Apple `IOHIDEventService` motion & ambient-light events into `backboardd` / `CoreMotion` (auto-rotation, auto-brightness, proximity screen-blank).

---

## 5. GNSS: MPSS `gps/gps_service` via QMI LOC (`0x10`)

### 5.1 Verified Hardware Map

- **Architecture:** Zero standalone GNSS UART or external GNSS IC exists in `runtime.dts`. GNSS is integrated inside the Snapdragon X75 MPSS subsystem (`/soc/remoteproc-mss@04080000`, `L14496-L14540`, PAS 4 / DTB PAS 38, `mpss_region@8bc00000` 244 MiB, remote PID 1, IPCC client 2).
- **Stock PDR Proof (`modem_a.img/image/modemr.jsn`):**
  - `sr_domain = msm/modem/root_pd`, `qmi_instance_id = 180`
  - `sr_service` explicitly lists **`{"provider": "gps", "service": "gps_service"}`** alongside `tms/servreg`.
- **Transport:** MPSS GLINK `IPCRTR` (`L14529-L14533`) -> QRTR -> **QMI LOC (Service ID `0x10` / 16)**, plus `pd-mapper` / `rmtfs` (strictly LUN 5 read-only CoW overlay from Wave 4C!).
- **iOS 16 Alignment:** [`hardware/ios16-modem-abi.json`](../hardware/ios16-modem-abi.json) already documents Apple's baseband `"ABPInterfaceProtocol": "gnss"` alongside `QMIControl` (`qmi::ServiceType`).

### 5.2 GNSS Roadmap (`CoreLocation` / `locationd`)

1. **Phase G1:** Bring up MPSS PAS 4 + LUN 5 read-only `rmtfs` + QRTR `IPCRTR` (shared with cellular modem roadmap).
2. **Phase G2:** Query QRTR for QMI Service `0x10` (`LOC`), register `QMI_LOC_REG_EVENTS_REQ` (`POSITION_REPORT | GNSS_SV_INFO | NMEA`), and issue `QMI_LOC_START_REQ` for NMEA/fix indications.
3. **Phase G3:** Feed parsed latitude/longitude/altitude/velocity/SV fixes into iOS 16 `locationd` via the `ABPInterfaceProtocol: gnss` / `CoreLocation` bridge.

---

## 6. NFC: NXP SN220T (`qcom,sn-nci`, I2C `0x28` on QUPv3_1 SE0)

### 6.1 Verified Hardware Map

- **Exact Chipset (`runtime.dts:L32404-L32407`):** `/soc/nfc_chipset` -> `chipset-23851 = "SN220T"` (NXP SN220T with integrated S-zone / eSE; no separate SPI eSE node — all unused SPI SEs are disabled).
- **QUPv3_1 Controller & I2C Bus (`L17122-L17172`, `iomem.txt`):**
  - Wrapper: `/soc/qcom,qupv3_1_geni_se@ac0000` (`0x00ac0000/0x2000`, SMMU SID `0x00a3`, GCC `m-ahb` `0x8f` CBCR `0x2313c` vote1 bit 20, `s-ahb` `0x90` CBCR `0x23140` vote1 bit 21).
  - SE0 I2C: `/soc/qcom,qupv3_1_geni_se@ac0000/i2c@a80000` (`0x00a80000/0x4000`, 400 kHz, GIC SPI 353 / INTID 385, GCC `se-clk` `0x64` CBCR `0x18004` vote1 bit 22, RCG `0x18010`, GPI-DMA `/soc/qcom,gpi-dma@a00000`).
  - Device: `nq@28` (`compatible = "qcom,sn-nci"`, 7-bit I2C address **`0x28`**, `qcom,sn-szone = "enable"`).
- **TLMM GPIOs (`0x0f100000`, `L1448-L1476`, `L5418-L5479`, `L17160-L17163`, `pinctrl-pineapple.c`):**
  - `GPIO 32` (`qup1_se0_l0`, mux 1): I2C SDA
  - `GPIO 33` (`qup1_se0_l1`, mux 1): I2C SCL
  - `GPIO 34` (`qcom,sn-ven`, mux 0): VEN power-enable (active-high; SN220T requires no separate FW-download pin per `nfc/common.c:77`)
  - `GPIO 35` (`qcom,sn-clkreq`, mux 0): Clock request
  - `GPIO 75` (`qcom,sn-irq`, mux 0, pull-down): Active-high NCI frame-ready IRQ
  - `GPIO 177` (`0xb1`, `nxp,sn-vbat`, mux 0): VBAT monitor

### 6.2 NFC Bring-Up Roadmap (`CoreNFC` / NCI 2.0)

1. **Phase N1 (Done here):** Clock-gated read-only QUPv3_1 SE0 + TLMM GPIO probe (`gmsp_probe_nfc_ro` + `gmsp_nfc_ready_for_i2c_probe`).
2. **Phase N2 (NCI 2.0 Bring-Up):** Enable QUP1 `m-ahb`/`s-ahb`/`s0` clocks (note: check `fifo_enabled`; if QUP1 SE0 is GPI-DMA-only like touch SE4, either configure GPI-DMA ring or GPIO-I2C bitbang fallback), assert `VEN` GPIO 34 high, wait for IRQ GPIO 75, and exchange NCI 2.0 `CORE_RESET_CMD` (`20 00 01 00`) + `CORE_INIT_CMD` (`20 01 02 00 00`) at I2C `0x28` to confirm SN220T firmware version.
3. **Phase N3 (`CoreNFC` Tag Reading):** Implement ISO-DEP / Type-A/B/F/V RF discovery (`RF_DISCOVER_CMD`) and expose NDEF tag reader sessions to iOS `nfcd` / `CoreNFC`. *(Honest security boundary: Apple Pay / Wallet EMV provisioning depends on Apple-signed Stockholm SE hardware attestation and is out of scope on NXP SN220T.)*

---

## 7. Zero-Conflict Source Registration (Deferred to Merge)

Per Wave 5D file scope, `scripts/ios16_sources.py` was not modified in this patch. When merging, register the new header in `SPECIAL` (`scripts/ios16_sources.py`):

```python
    'giulia_media_sensors_probe.h': 'platform',
```

Then expose a read-only debug terminal command (e.g. `media.probe`) calling `gmsp_probe_all_ro(&io, &rep)` followed by `giulia_media_sensors_format_status(&rep, buf, sizeof(buf))`.
