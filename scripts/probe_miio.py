#!/usr/bin/env python3
"""Probe a Xiaomi/Mi Home AC wifi module over UART, playing the MCU role.

Protocol (from midea-esp32-xiaomi-bridge firmware/miot_bridge.h):
  115200 8N1, ASCII, '\\r' terminated lines.
  MCU -> module: get_down / mcu_version <v> / model / net / version / mac / time /
                 result ... / error ... / properties_changed ... / restore
  module -> MCU: down <method> ... / down none / ok / model <id> / net <state> /
                 result ... / error ...

The module never speaks on its own, so a passive terminal always shows nothing.

usage:
  python probe_miio.py --mode listen            # just listen (boot log check)
  python probe_miio.py --mode mcu --seconds 15  # poll get_down, answer as MCU
  python probe_miio.py --mode mcu --query net --query model --query version
  python probe_miio.py --scan --seconds 3       # try several baud rates
"""
import argparse
import re
import sys
import time

import serial

# The ESP-IDF log is UTF-8 with ANSI colour codes; a GBK console would crash on it.
try:
    sys.stdout.reconfigure(errors="replace")
except AttributeError:
    pass
ANSI = re.compile(r"\x1b\[[0-9;]*m")

MCU_VERSION = "0264"
MODEL = "xiaomi.aircondition.c20"


def stamp():
    t = time.time()
    return time.strftime("%H:%M:%S", time.localtime(t)) + ".%03d" % (int(t * 1000) % 1000)


class Link:
    def __init__(self, port, baud, label=""):
        self.tag = label or str(baud)
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = baud
        self.ser.bytesize = serial.EIGHTBITS
        self.ser.parity = serial.PARITY_NONE
        self.ser.stopbits = serial.STOPBITS_ONE
        self.ser.timeout = 0.05
        self.ser.rtscts = False
        self.ser.dsrdtr = False
        self.ser.open()
        # Keep the adapter's handshake lines idle so nothing is held in reset.
        self.ser.setDTR(False)
        self.ser.setRTS(False)
        self.buf = b""
        self.rx_bytes = 0
        self.lines = 0
        self.log = []

    def send(self, text, echo=True):
        self.ser.write(text.encode() + b"\r")
        self.ser.flush()
        if echo:
            print("[%s] TX> %s" % (stamp(), text))

    def drain(self, on_line):
        data = self.ser.read(512)
        if not data:
            return False
        self.rx_bytes += len(data)
        text = ANSI.sub("", data.decode("utf-8", "replace"))
        printable = sum(c.isprintable() or c in "\r\n\t" for c in text) >= 0.9 * len(text)
        if not printable:  # text chunks are already shown per line below
            print("[%s] RX  %d bytes (hex): %s" % (stamp(), len(data), data.hex(" ")))
            print("[%s]     as text: %r" % (stamp(), text))
        self.buf += data
        while b"\r" in self.buf or b"\n" in self.buf:
            idx = min(i for i in (self.buf.find(b"\r"), self.buf.find(b"\n")) if i >= 0)
            raw, self.buf = self.buf[:idx], self.buf[idx + 1:]
            if not raw:
                continue
            self.lines += 1
            on_line(ANSI.sub("", raw.decode("utf-8", "replace")).strip())
        return True


def answer(link, line):
    """Act as the MCU side of the Xiaomi MCU serial protocol."""
    tokens = line.split()
    if not tokens:
        return
    if tokens[0] != "down":
        return
    method = tokens[1] if len(tokens) > 1 else ""
    if method == "MIIO_mcu_version_req":
        link.send("mcu_version " + MCU_VERSION)
    elif method == "MIIO_model_req":
        link.send("model " + MODEL)
    elif method == "MIIO_net_change":
        print("[%s] !! module reports net state: %s" % (stamp(), tokens[2] if len(tokens) > 2 else "?"))
    elif method == "get_properties":
        pairs = tokens[2:]
        out = "result"
        for i in range(0, len(pairs) - 1, 2):
            out += " %s %s -4003" % (pairs[i], pairs[i + 1])
        link.send(out)
    elif method == "set_properties":
        pairs = tokens[2:]
        out = "result"
        for i in range(0, len(pairs) - 2, 3):
            out += " %s %s -4004" % (pairs[i], pairs[i + 1])
        link.send(out)
    elif method == "update_fw":
        link.send('result "busy"')
    elif method == "none":
        pass
    else:
        print("[%s] !! unknown down method: %s" % (stamp(), method))
        link.send('error "unsupported MIoT method" -5001')


def serve(port, baud, seconds, answer_from=None, poll_ms=None, queries=None):
    """Single loop for every mode; keeps going when the USB adapter is replugged."""
    deadline = time.time() + seconds
    total_bytes = total_lines = 0
    link = None
    queue = list(queries or [])
    next_poll = next_query = 0.0
    quiet = [0]  # 'down none' answers are the normal poll reply; do not flood
    while time.time() < deadline:
        try:
            if link is None:
                link = Link(port, baud)
                print("== %s open @ %d 8N1, %.0fs to go ==" % (port, baud, deadline - time.time()))
                next_poll = 0.0

            def on_line(line):
                if line in ("down none", "down_none"):
                    quiet[0] += 1
                    if quiet[0] % 50:
                        return
                    print("[%s] RX> down none  (%d polls answered)" % (stamp(), quiet[0]))
                else:
                    print("[%s] RX> %s" % (stamp(), line))
                if answer_from:
                    answer_from(link, line)

            link.drain(on_line)
            now = time.time()
            if poll_ms and now >= next_poll:
                link.send("get_down", echo=False)
                next_poll = now + poll_ms / 1000.0
            if queue and now >= next_query:
                link.send(queue.pop(0))
                next_query = now + 0.5
        except (serial.SerialException, OSError) as exc:
            if link:
                total_bytes += link.rx_bytes
                total_lines += link.lines
            print("!! port lost (%s); waiting for %s to come back..." % (exc, port))
            try:
                link.ser.close()
            except Exception:
                pass
            link = None
            time.sleep(1.0)
    if link:
        total_bytes += link.rx_bytes
        total_lines += link.lines
        link.ser.close()
    print("\n-- result: %d bytes, %d lines received --" % (total_bytes, total_lines))
    return total_bytes


def run_mcu(port, baud, seconds, poll_ms, queries):
    print("== MCU mode on %s @ %d 8N1 for %.0fs ==" % (port, baud, seconds))
    return serve(port, baud, seconds, answer_from=answer, poll_ms=poll_ms, queries=queries)


def run_listen(port, baud, seconds):
    print("== listen only on %s @ %d 8N1 for %.0fs (no TX) ==" % (port, baud, seconds))
    return serve(port, baud, seconds)


def run_tx_test(port, baud, seconds):
    """Drive 0x55 continuously so a DC voltmeter reads ~half of Vcc on the TX
    wire. A steady 5V or 0V then proves the wire does not reach that pin."""
    link = Link(port, baud)
    print("== TX test on %s: sending 0x55 nonstop for %.0fs ==" % (port, seconds))
    print("voltmeter DC: CH340 TXD and module 5V_RX1 should both read about half of Vcc")
    deadline = time.time() + seconds
    chunk = b"\x55" * 16
    # A voltmeter only needs a continuous toggle; run well under the wire rate
    # or the CH341 TX buffer fills and pyserial raises a bogus write timeout.
    pace = len(chunk) / (baud / 10.0) * 3
    while time.time() < deadline:
        try:
            link.ser.write(chunk)
        except serial.SerialTimeoutException:
            pass  # driver buffer full, the square wave is unaffected
        time.sleep(pace)
    link.ser.close()
    print("-- TX test done --")


def run_tx_hold(port, baud, seconds):
    """Alternate a static LOW (BREAK) and a static HIGH so any DC voltmeter can
    trace the TX wire. A pin that never moves is not connected to our TX."""
    link = Link(port, baud)
    print("== TX level test on %s: LOW/HIGH in 8s steps for %.0fs ==" % (port, seconds))
    deadline = time.time() + seconds
    while time.time() < deadline:
        print("[%s] >>> line LOW  for 8s  (measure now: expect ~0V)   <<<" % stamp())
        try:
            link.ser.break_condition = True
            time.sleep(8)
            link.ser.break_condition = False
        except (serial.SerialException, OSError):
            end = time.time() + 8
            while time.time() < end:
                link.ser.write(b"\x00")
                time.sleep(0.001)
        print("[%s] >>> line HIGH for 8s  (measure now: expect ~Vcc) <<<" % stamp())
        end = time.time() + 8
        while time.time() < end:
            try:
                link.ser.write(b"\xff" * 8)
            except serial.SerialTimeoutException:
                pass
            time.sleep(0.004)
    link.ser.close()
    print("-- TX level test done --")


def run_loopback(port, baud, seconds):
    """Short the adapter's TX and RX pins together first: this proves the
    USB serial path works, so an empty result then points at the module."""
    link = Link(port, baud)
    print("== loopback on %s @ %d (jumper between adapter TX and RX) ==" % (port, baud))
    print("waiting for the jumper, sending get_down every 300ms...")
    deadline = time.time() + seconds
    next_poll = 0.0
    while time.time() < deadline and not link.rx_bytes:
        link.drain(lambda line: print("[%s] RX> %s" % (stamp(), line)))
        if time.time() >= next_poll:
            link.send("get_down", echo=False)
            next_poll = time.time() + 0.3
    link.ser.close()
    ok = link.rx_bytes > 0
    print("\n-- %s: %d bytes, %d lines --" % ("adapter OK" if ok else "NO echo, adapter/driver problem", link.rx_bytes, link.lines))


def run_scan(port, seconds):
    for baud in (115200, 9600, 57600, 38400, 230400):
        link = Link(port, baud)
        link.send("get_down", echo=False)
        deadline = time.time() + seconds
        raw = 0
        while time.time() < deadline:
            before = link.rx_bytes
            link.drain(lambda line: print("  [%d] RX> %s" % (baud, line)))
            if link.rx_bytes != before:
                raw = link.rx_bytes
        link.send("get_down", echo=False)
        link.drain(lambda line: print("  [%d] RX> %s" % (baud, line)))
        link.ser.close()
        print("baud %6d -> %d bytes%s" % (baud, link.rx_bytes, "  <== responds" if link.rx_bytes else ""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM22")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--mode", choices=["mcu", "listen"], default="mcu")
    ap.add_argument("--seconds", type=float, default=15)
    ap.add_argument("--poll-ms", type=int, default=300)
    ap.add_argument("--query", action="append", default=[])
    ap.add_argument("--scan", action="store_true", help="try several baud rates instead")
    ap.add_argument("--loopback", action="store_true", help="self-test with TX shorted to RX")
    ap.add_argument("--tx-test", action="store_true", help="drive 0x55 for voltmeter checks")
    ap.add_argument("--tx-hold", action="store_true", help="alternate static LOW/HIGH on TX")
    args = ap.parse_args()
    if args.loopback:
        run_loopback(args.port, args.baud, args.seconds)
    elif args.tx_hold:
        run_tx_hold(args.port, args.baud, args.seconds)
    elif args.tx_test:
        run_tx_test(args.port, args.baud, args.seconds)
    elif args.scan:
        run_scan(args.port, args.seconds)
    elif args.mode == "listen":
        run_listen(args.port, args.baud, args.seconds)
    else:
        run_mcu(args.port, args.baud, args.seconds, args.poll_ms, args.query)


if __name__ == "__main__":
    main()
