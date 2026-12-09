#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""
n564-gnss: talk to the Qualcomm modem's QMI LOC (GNSS) service over QRTR and
publish NMEA sentences.

The APQ8009 modem firmware on the MiTAC N564 carries a GPS/GLONASS engine but
no cellular stack, so ModemManager ignores it. QMI LOC only delivers reports
to the client that started the session, so registration, start and reading
all happen in this one process.

Output: NMEA lines on stdout, and (with --pty) on a pseudo-terminal whose
path is symlinked to /run/gnss-nmea for gpsd.

Requires: kernel QRTR, modem booted (rmtfs, pd-mapper, tqftpserv running).
"""
import argparse, os, select, socket, struct, sys, time

AF_QIPCRTR = getattr(socket, "AF_QIPCRTR", 42)
QRTR_PORT_CTRL = 0xFFFFFFFE
QRTR_TYPE_NEW_SERVER = 4
QRTR_TYPE_NEW_LOOKUP = 10

QMI_SVC_LOC = 16
# QMI LOC message ids
MSG_INFORM_CLIENT_REVISION = 0x0020
MSG_REG_EVENTS = 0x0021
MSG_START = 0x0022
MSG_STOP = 0x0023
IND_POSITION_REPORT = 0x0024
IND_GNSS_SV_INFO = 0x0025
IND_NMEA = 0x0026
# event masks
EV_POSITION_REPORT = 0x01
EV_GNSS_SV_INFO = 0x02
EV_NMEA = 0x04

QMI_REQUEST, QMI_RESPONSE, QMI_INDICATION = 0, 2, 4


def log(*a):
    print("n564-gnss:", *a, file=sys.stderr, flush=True)


def find_service(sock, service, timeout=5.0):
    """Ask the QRTR name service where `service` lives -> (node, port)."""
    node = sock.getsockname()[0]  # (node, port)
    pkt = struct.pack("<5I", QRTR_TYPE_NEW_LOOKUP, service, 0, 0, 0)
    sock.sendto(pkt, (node, QRTR_PORT_CTRL))
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([sock], [], [], end - time.time())
        if not r:
            break
        data, _ = sock.recvfrom(4096)
        if len(data) < 20:
            continue
        cmd, svc, inst, n, p = struct.unpack("<5I", data[:20])
        if cmd == QRTR_TYPE_NEW_SERVER:
            if svc == 0 and n == 0 and p == 0:
                break  # end of lookup results
            if svc == service:
                return n, p
    return None


def tlv(t, payload):
    return struct.pack("<BH", t, len(payload)) + payload


def parse_tlvs(body):
    out, i = {}, 0
    while i + 3 <= len(body):
        t, ln = struct.unpack_from("<BH", body, i)
        out[t] = body[i + 3:i + 3 + ln]
        i += 3 + ln
    return out


class LocClient:
    def __init__(self):
        self.sock = socket.socket(AF_QIPCRTR, socket.SOCK_DGRAM)
        where = find_service(self.sock, QMI_SVC_LOC)
        if not where:
            raise SystemExit("QMI LOC service not found (is the modem up? check qrtr-lookup)")
        self.addr = where
        self.txn = 1
        log(f"LOC service at node {where[0]} port {where[1]}")

    def request(self, msg_id, tlvs=b"", timeout=5.0):
        txn = self.txn
        self.txn = (self.txn + 1) & 0xFFFF or 1
        hdr = struct.pack("<BHHH", QMI_REQUEST, txn, msg_id, len(tlvs))
        self.sock.sendto(hdr + tlvs, self.addr)
        end = time.time() + timeout
        while time.time() < end:
            r, _, _ = select.select([self.sock], [], [], end - time.time())
            if not r:
                break
            data, _ = self.sock.recvfrom(65536)
            kind, rtxn, rmsg, ln = struct.unpack_from("<BHHH", data)
            if kind == QMI_RESPONSE and rtxn == txn and rmsg == msg_id:
                res = parse_tlvs(data[7:7 + ln]).get(0x02, b"\0\0\0\0")
                result, error = struct.unpack("<HH", res[:4])
                if result != 0:
                    raise RuntimeError(f"QMI LOC 0x{msg_id:04x} failed: error {error}")
                return
            self.handle(data)  # an indication arrived first
        raise TimeoutError(f"no response to QMI LOC 0x{msg_id:04x}")

    def handle(self, data):
        if len(data) < 7:
            return
        kind, _, msg, ln = struct.unpack_from("<BHHH", data)
        if kind != QMI_INDICATION:
            return
        tl = parse_tlvs(data[7:7 + ln])
        if msg == IND_NMEA and 0x01 in tl:
            for line in tl[0x01].split(b"\0")[0].decode("ascii", "replace").splitlines():
                line = line.strip()
                if line:
                    self.emit(line)

    def emit(self, line):  # replaced by main()
        print(line, flush=True)

    def start(self, interval_ms):
        self.request(MSG_INFORM_CLIENT_REVISION, tlv(0x01, struct.pack("<I", 2)))
        mask = EV_NMEA | EV_POSITION_REPORT | EV_GNSS_SV_INFO
        self.request(MSG_REG_EVENTS, tlv(0x01, struct.pack("<Q", mask)))
        # session id 0, periodic fixes, minimum interval
        req = (tlv(0x01, struct.pack("<B", 0)) +
               tlv(0x10, struct.pack("<I", 1)) +
               tlv(0x13, struct.pack("<I", interval_ms)))
        self.request(MSG_START, req)
        log("tracking started")

    def stop(self):
        try:
            self.request(MSG_STOP, tlv(0x01, struct.pack("<B", 0)), timeout=2)
        except Exception as e:  # best effort on shutdown
            log("stop:", e)

    def run(self):
        while True:
            data, _ = self.sock.recvfrom(65536)
            self.handle(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--pty", metavar="LINK", nargs="?", const="/run/gnss-nmea",
                    help="also write NMEA to a pseudo-terminal symlinked at LINK")
    ap.add_argument("--interval", type=int, default=1000, help="fix interval in ms")
    ap.add_argument("--quiet", action="store_true", help="no NMEA on stdout")
    a = ap.parse_args()

    master = None
    if a.pty:
        master, slave = os.openpty()
        name = os.ttyname(slave)
        try:
            os.unlink(a.pty)
        except FileNotFoundError:
            pass
        os.symlink(name, a.pty)
        log(f"NMEA pty {name} -> {a.pty}")

    loc = LocClient()

    def emit(line):
        if not a.quiet:
            print(line, flush=True)
        if master is not None:
            os.write(master, (line + "\r\n").encode())
    loc.emit = emit

    loc.start(a.interval)
    try:
        loc.run()
    except KeyboardInterrupt:
        pass
    finally:
        loc.stop()


if __name__ == "__main__":
    main()
