# USB CDC-NCM 1.0 (`en1`) 480 Mbps Ethernet Driver (OnePlus Ace 5 / SM8650)

Opt-in native USB 2.0 High-Speed **CDC-NCM 1.0 Ethernet (`en1`)** transport running alongside the existing COM7 CDC-ACM debug console on SM8650 DWC3 (`0x0a600000`).

## Strict Opt-In Safety Contract

- **Default (`giulia_usb_ncm=0` or absent)**:
  - Zero extra DMA pages are allocated.
  - Zero kernel worker threads or BSD `ifnet` interfaces are created.
  - USB Device (`1209:0001`), Configuration (`67 B` single CDC-ACM), Device Qualifier, and String descriptors, DWC3 endpoint programming (`EP 0, 1, 2, 3, 5`), `DALEPENA`, and COM7 ACM polling behavior remain **100% bit-for-bit identical** to ACM-only builds.
- **Opt-In (`vermeer_usb=1 giulia_usb_ncm=1`)**:
  - Exposes a **USB 2.0 Composite IAD (`EF/02/01`)** device (`VID 0x1209`, `PID 0x0002`, distinct PID to avoid Windows driver-cache collisions with single-function `1209:0001`):
    - **Function 0 (IAD IF 0..1)**: existing CDC-ACM debug console (`COMx` / `/dev/ttyACM0`)
    - **Function 1 (IAD IF 2..3)**: native USB-IF CDC-NCM 1.0 Ethernet (`en1`, `480 Mbps` HS / `12 Mbps` FS)
  - If `GHWPARAMS3` lacks endpoint capacity or any NCM DMA page allocation fails, the driver cleanly falls back to ACM-only mode so the serial debug console remains available.

## DWC3 Endpoint & DMA Architecture

### Physical Endpoint Map (`EPBASE(n) = 0xc800 + 16*n`)

| USB EP Addr | DWC3 Phys EP | Function | Type | MPS | TxFIFO | Activation |
| --- | --- | --- | --- | --- | --- | --- |
| `0x00` / `0x80` | `0` / `1` | Control EP0 | Control | 64 B | 0 | Always (`DALEPENA` bits 0, 1) |
| `0x01` | `2` | CDC-ACM Bulk OUT | Bulk | 512 / 64 B | RxFIFO | `SET_CONFIGURATION(1)` |
| `0x81` | `3` | CDC-ACM Bulk IN | Bulk | 512 / 64 B | 1 | `SET_CONFIGURATION(1)` |
| `0x02` | `4` | **CDC-NCM Bulk OUT (RX NTB16)** | Bulk | 512 / 64 B | RxFIFO | `SET_INTERFACE(3, 1)` only |
| `0x82` | `5` | CDC-ACM Interrupt IN | Interrupt | 16 B | 2 | `SET_CONFIGURATION(1)` |
| `0x83` | `7` | **CDC-NCM Bulk IN (TX NTB16)** | Bulk | 512 / 64 B | 3 | `SET_INTERFACE(3, 1)` only |
| `0x84` | `9` | **CDC-NCM Interrupt IN (Notify)** | Interrupt | 16 B | 4 | `SET_CONFIGURATION(1)` |

Transfer resources (`DEPXFERCFG`) are allocated once during `SET_CONFIGURATION(1)`. Subsequent `SET_INTERFACE(3, 0 <-> 1)` transitions stop active transfers with `DEPENDXFER (END | FORCE_REMOVE)`, toggle `DALEPENA` bits 4 and 7 without touching ACM endpoints, and reinitialize DATA0 sequence state via `DEPCFG(ConfigAction=0/INIT)` without ever exhausting DWC3 transfer resources.

### Isolated Permanent DMA Pages (Allocated Only When `giulia_usb_ncm=1`)

Existing ACM DMA (`u.dma`, `0x8000` = 32 KiB) is untouched. NCM allocates three independent single-page (`0x4000` = 16 KiB `PAGE_SIZE`) physically contiguous permanent buffers, each validated by `vusb_dma_allowed(pa, 0x4000, width)`:

- `ctl_dma` (`16 KiB`): 64-byte cache-line separated TRBs for EP 4 (`0x0000`), EP 7 (`0x0040`), EP 9 (`0x0080`), plus Interrupt IN notification payload buffer (`0x0100`).
- `rx_dma` (`16 KiB`): Full `16384 B` NTB16 Bulk OUT receive buffer (`dwNtbOutMaxSize = 16384`).
- `tx_dma` (`16 KiB`): Full `16384 B` NTB16 Bulk IN transmit buffer (`dwNtbInMaxSize = 16384`, coalescing up to 10 full 1514 B MTU frames per USB transfer, with NCM 1.0 ZLP termination on exact MPS boundaries).

### Lock-Free Decoupling & Darwin 22 BSD `ifnet`

- **Never touches `mbuf` or `ifnet_input` from DWC3 event processing**:
  - `usb_thread` unpacks received NTB16 datagrams into a 64-slot **lock-free SPSC RX ring** (`struct gusbncm_frame_ring`) and wakes `gncm_net_thread`.
  - `gncm_net_thread` attaches BSD Ethernet interface `en1` (falling back to `en2..en7` on `EEXIST`, never colliding with WCN7850 Wi-Fi `en0`) via `ifnet_allocate_extended` / `ifnet_attach` (`IFT_ETHER`, `IFNET_SUBFAMILY_USB`, MTU `1500`, `IFF_UP | IFF_RUNNING | IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST`), allocates `mbuf`s, sets `MBUF_BCAST`/`MBUF_MCAST` flags, strips the 14 B Ethernet header while preserving `pkthdr.header`, and calls `ifnet_input()` with **zero locks held**.
  - `gncm_if_output()` copies outbound frames directly into the 64-slot **TX ring** (serializing multi-core BSD producers via a producer-only mutex while the `usb_thread` consumer reads 100% lock-free) and wakes `usb_thread` immediately.
- **Deterministic Locally-Administered MAC Pair (`"GIUL"` + `01`/`02`)**:
  - Device (`en1` on Ace 5): `02:47:49:55:4c:01`
  - Host USB adapter (`iMACAddress` string index 4 & `GET_NET_ADDRESS`): `02:47:49:55:4c:02`
- **Supported EP0 Class-Specific Control Requests (Interface 2)**:
  - `GET_NTB_PARAMETERS` (`0x80`), `GET_NET_ADDRESS` (`0x81`), `SET_NET_ADDRESS` (`0x82`), `GET/SET_NTB_FORMAT` (`0x83`/`0x84`, NTB16), `GET/SET_NTB_INPUT_SIZE` (`0x85`/`0x86`, 4 B and 8 B forms), `GET/SET_MAX_DATAGRAM_SIZE` (`0x87`/`0x88`), `GET/SET_CRC_MODE` (`0x89`/`0x8a`, `NCM0` and IEEE 802.3 CRC32 `NCM1`), `SET_ETHERNET_PACKET_FILTER` (`0x43`).
- **Interrupt IN Notifications (EP 9 / `0x84`)**:
  - `SET_INTERFACE(3, 1)` emits `CONNECTION_SPEED_CHANGE(480000000, 480000000)` (or `12000000` at FS) **first**, followed immediately by `NETWORK_CONNECTION(1)` (matching USB CDC-NCM 1.0 sec. 7.2 and Windows `UsbNcm.sys`'s `NcmAdapter::SetLinkSpeed` -> `NcmAdapter::SetLinkState` ordering so Windows displays `LinkSpeed: 480 Mbps` instead of `0 bps`), and posts `KEV_DL_LINK_ON` to `en1`.
  - `SET_INTERFACE(3, 0)` emits `NETWORK_CONNECTION(0)` and posts `KEV_DL_LINK_OFF` to `en1`.

## Host Bring-Up Guide

### 1. Boot Arguments on Ace 5

Add `giulia_usb_ncm=1` alongside `vermeer_usb=1` in the boot command line:

```text
vermeer_usb=1 giulia_usb_ncm=1
```

On iOS / Ace 5 (via COM7 shell or startup script in `/var/jb`):

```sh
ifconfig en1 inet 10.77.0.2 netmask 255.255.255.0 up
```

### 2. Windows 10 / 11 (Inbox `UsbNcm.sys`, Zero Custom `.inf`)

Windows 10 (1903+) and Windows 11 ship `usbccgp.sys` + `usbser.sys` + `UsbNcm.sys` in-box. When `VID_1209&PID_0002` enumerates:
- Device Manager shows both **USB Serial Device (`COMx`)** and **UsbNcm Host Device** (MAC `02-47-49-55-4C-02`).
- Configure a static IPv4 on the USB NCM adapter (or use the helper script `scripts\ncm_host_setup.ps1` / `scripts\ncm_usb_net.py`):

```powershell
# Automated Windows 10/11 setup + 480 Mbps LinkSpeed check + live ARP/ICMP ping:
.\scripts\ncm_host_setup.ps1 -TriggerProbe -PingCount 10

# Or cross-platform Python companion:
python scripts\ncm_usb_net.py detect
python scripts\ncm_usb_net.py setup --enable-responder
python scripts\ncm_usb_net.py bench --mode icmp
```

### 3. Linux (Inbox `cdc_ncm` + `cdc_acm`)

Linux automatically binds `cdc_acm` (`/dev/ttyACM0`) to IF 0..1 and `cdc_ncm` (`enx024749554c02` / `usb0`) to IF 2..3:

```bash
IFACE=$(ip -o link | awk -F': ' '/02:47:49:55:4c:02/{print $2}')
sudo ip addr add 10.77.0.1/24 dev "$IFACE"
sudo ip link set "$IFACE" up
ping -c 4 10.77.0.2
scp payload.deb root@10.77.0.2:/var/jb/tmp/
```

### 4. macOS (Inbox `AppleUSBNCM`)

macOS attaches both `/dev/cu.usbmodemACE5DBG001*` and a USB Ethernet interface (`enX`):

```bash
sudo ifconfig enX inet 10.77.0.1 netmask 255.255.255.0 up
ssh root@10.77.0.2
```

## Diagnostics & Bring-Up Commands

The driver exports `extern void giulia_usb_ncm_status(void);` and `extern int giulia_usb_ncm_command(const char *cmd);`:

- `usb.ncm.status`: Read-only status line reporting link, DWC3 speed notification ACK, byte/packet/NTB counters, and responder state:
  ```text
  GIULIA NCM: enabled=1 altsetting=1 link_up=1 ifname=en1 failed=0 mps=512 crc=0 tx_pkts=... rx_pkts=... tx_ntb=... rx_ntb=... tx_drops=0 rx_errors=0 tx_bytes=... rx_bytes=... speed_notified=1 notify_cnt=2 ipv4=10.77.0.2 responder=0 arp_replies=0 icmp_replies=0
  ```
- `usb.ncm.txtest [1..32]` (aliases `usb.ncm.ping`, `usb.ncm.probe`; requires `giulia_debug=1 giulia_usb_ncm=1`): Enqueues `1..32` (default `4`) 60-byte Gratuitous ARP frames through the real DWC3 NTB16 Bulk IN TX DMA path (`tx_pkts > 0, tx_ntb > 0, tx_drops = 0`) even before userland configures `en1`.
- `usb.ncm.ipv4 [on|off|A.B.C.D]` (mutating forms require `giulia_debug=1 giulia_usb_ncm=1`): Enables/disables the opt-in in-kernel ARP + ICMPv4 Echo responder (default `off` so BSD `ifnet` owns all traffic once `ifconfig en1` is configured).
- `usb.ncm.renotify` (requires `giulia_debug=1 giulia_usb_ncm=1`): Re-emits `CONNECTION_SPEED_CHANGE` followed by `NETWORK_CONNECTION(1)` on Interrupt IN EP `0x84`.

## Host & Profile Verification

```bash
clang -std=c11 -Wall -Wextra -Werror -Wshorten-64-to-32 -fsanitize=address,undefined -fno-sanitize-recover=all tests/ios16_usb_ncm.c -o /tmp/usb-ncm-test && /tmp/usb-ncm-test
clang -std=c11 -Wall -Wextra -Werror -Wshorten-64-to-32 -fsanitize=address,undefined -fno-sanitize-recover=all tests/ios16_usb_ncm_runtime.c -o /tmp/usb-ncm-runtime-test && /tmp/usb-ncm-runtime-test
python3 -m unittest discover -s tests -p test_ncm_usb_net.py -v
python3 scripts/check-driver-modules.py
python3 tests/ios16_terminal_profile.py <generated-profile-dir>
```
