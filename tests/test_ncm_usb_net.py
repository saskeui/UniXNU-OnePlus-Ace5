"""Unit tests for scripts/ncm_usb_net.py host USB CDC-NCM companion."""
import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("ncm_usb_net", ROOT / "scripts/ncm_usb_net.py")
MOD = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(MOD)


class NcmUsbNetTests(unittest.TestCase):
    def test_parse_ncm_status_line(self):
        line = (
            "GIULIA NCM: enabled=1 altsetting=1 link_up=1 ifname=en1 failed=0 mps=512 crc=0 "
            "tx_pkts=16 rx_pkts=123 tx_ntb=4 rx_ntb=117 tx_drops=0 rx_errors=0 "
            "tx_bytes=2400 rx_bytes=18450 speed_notified=1 notify_cnt=2 "
            "ipv4=10.77.0.2 responder=1 arp_replies=2 icmp_replies=10"
        )
        parsed = MOD.parse_ncm_status_line(line)
        self.assertIsNotNone(parsed)
        self.assertEqual(parsed["enabled"], 1)
        self.assertEqual(parsed["ifname"], "en1")
        self.assertEqual(parsed["tx_pkts"], 16)
        self.assertEqual(parsed["rx_pkts"], 123)
        self.assertEqual(parsed["speed_notified"], 1)
        self.assertEqual(parsed["ipv4"], "10.77.0.2")
        self.assertEqual(parsed["icmp_replies"], 10)
        self.assertIsNone(MOD.parse_ncm_status_line("unrelated log line"))

    def test_windows_adapter_selection_and_link_speed(self):
        sample_json = (
            '[{"Name":"WLAN","InterfaceDescription":"Intel Wi-Fi","Status":"Up",'
            '"LinkSpeed":"961 Mbps","MacAddress":"A0-59-50-B1-3D-25","ifIndex":4},'
            '{"Name":"Ethernet 3","InterfaceDescription":"Giulia Lab Ace 5 XNU Debug",'
            '"Status":"Up","LinkSpeed":"480 Mbps","MacAddress":"02-47-49-55-4C-02","ifIndex":19}]'
        )
        adapters = MOD.parse_windows_adapters_json(sample_json)
        self.assertEqual(len(adapters), 2)
        picked = MOD.select_ncm_adapter(adapters)
        self.assertIsNotNone(picked)
        self.assertEqual(picked["if_index"], 19)
        self.assertEqual(MOD.parse_link_speed_bps(picked["link_speed"]), 480_000_000)
        self.assertEqual(MOD.parse_link_speed_bps("0 bps"), 0)
        self.assertEqual(MOD.parse_link_speed_bps("1 Gbps"), 1_000_000_000)

    def test_parse_ping_windows_and_linux(self):
        win_cn = (
            "来自 10.77.0.2 的回复: 字节=1400 时间<1ms TTL=64\n"
            "来自 10.77.0.2 的回复: 字节=1400 时间=1ms TTL=64\n"
            "    数据包: 已发送 = 2，已接收 = 2，丢失 = 0 (0% 丢失)，\n"
        )
        r_win = MOD.parse_ping_output(win_cn)
        self.assertEqual(r_win["loss_pct"], 0.0)
        self.assertEqual(r_win["samples"], 2)
        self.assertEqual(r_win["avg_ms"], 1.0)

        lin = (
            "64 bytes from 10.77.0.2: icmp_seq=1 ttl=64 time=0.42 ms\n"
            "64 bytes from 10.77.0.2: icmp_seq=2 ttl=64 time=0.58 ms\n"
            "2 packets transmitted, 2 received, 0% packet loss, time 1001ms\n"
            "rtt min/avg/max/mdev = 0.420/0.500/0.580/0.080 ms\n"
        )
        r_lin = MOD.parse_ping_output(lin)
        self.assertEqual(r_lin["loss_pct"], 0.0)
        self.assertAlmostEqual(r_lin["avg_ms"], 0.5)

    def test_command_and_ipv4_validation(self):
        self.assertEqual(MOD.format_ncm_command("usb.ncm.status"), b"usb.ncm.status\n")
        self.assertEqual(MOD.format_ncm_command("usb.ncm.txtest"), b"usb.ncm.txtest\n")
        self.assertEqual(MOD.format_ncm_command("usb.ncm.txtest 16"), b"usb.ncm.txtest 16\n")
        self.assertEqual(MOD.format_ncm_command("usb.ncm.ping 4"), b"usb.ncm.ping 4\n")
        self.assertEqual(MOD.format_ncm_command("usb.ncm.ipv4 10.77.0.2"), b"usb.ncm.ipv4 10.77.0.2\n")
        self.assertEqual(MOD.format_ncm_command("usb.ncm.ipv4 off"), b"usb.ncm.ipv4 off\n")
        self.assertEqual(MOD.format_ncm_command("usb.ncm.renotify"), b"usb.ncm.renotify\n")

        for bad in (
            "usb.ncm.txtest 0",
            "usb.ncm.txtest 33",
            "usb.ncm.ipv4 127.0.0.1",
            "usb.ncm.ipv4 224.0.0.1",
            "usb.ncm.ipv4 10.77.0.2;ping",
            "usb.ncm.status\nping",
            "ping",
        ):
            with self.assertRaises(ValueError):
                MOD.format_ncm_command(bad)


if __name__ == "__main__":
    unittest.main()
