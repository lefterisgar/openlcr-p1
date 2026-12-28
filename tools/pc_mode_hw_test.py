#!/usr/bin/env python3
"""Hardware regression for the OpenLCR PC-link v2 protocol.

Run with the tester in Tools -> PC Mode, all sockets open, and pass the
explicit CH341 serial port, for example:
    python3 tools/pc_mode_hw_test.py --port /dev/ttyUSB0
The script restores settings and exits PC Mode at SESSION_END (returning to
the Tools menu with PC Mode selected); on failure it attempts the same
cleanup before closing the port.
"""
import argparse
import os
from pathlib import Path
import re
import select
import struct
import sys
import time

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tools import win32serial

WINDOWS = sys.platform == "win32"
if not WINDOWS:
    import termios

PORT = None if WINDOWS else '/dev/ttyUSB0'
ROOT = Path(__file__).resolve().parents[1]


def config_version():
    """Read the firmware version from config.h so this script tracks releases."""
    config = (ROOT / 'firmware' / 'c' / 'include' / 'config.h').read_text(
        encoding='utf-8')
    parts = []
    for key in ('MAJOR', 'MINOR', 'PATCH'):
        match = re.search(
            rf'^#define\s+OPENLCR_VERSION_{key}\s+(\d+)\b', config, re.M)
        if not match:
            raise RuntimeError(f'missing OPENLCR_VERSION_{key} in config.h')
        parts.append(int(match.group(1)))
    return tuple(parts)


def crc8(data):
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 0x80:
                crc = ((crc << 1) ^ 0x07) & 0xff
            else:
                crc = (crc << 1) & 0xff
    return crc

def frame(seq, cmd, payload=b''):
    assert len(payload) <= 64
    body = bytes([len(payload), seq, cmd]) + payload
    return b'\xa5\x5a' + body + bytes([crc8(body)])

class SerialLink:
    def __init__(self, port):
        self.rx = bytearray()
        self.seq = 0
        self.win = None
        if WINDOWS:
            self.win = win32serial.WindowsSerial(port).__enter__()
            return
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        a = termios.tcgetattr(self.fd)
        a[0] = 0
        a[1] = 0
        a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        a[3] = 0
        a[4] = termios.B115200
        a[5] = termios.B115200
        a[6][termios.VMIN] = 0
        a[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, a)

    def close(self):
        if self.win:
            self.win.close()
        else:
            os.close(self.fd)

    def write(self, data):
        if self.win:
            self.win.write(data)
            return
        view = memoryview(data)
        while view:
            try:
                n = os.write(self.fd, view)
                view = view[n:]
            except BlockingIOError:
                select.select([], [self.fd], [], 0.1)

    def _read_some(self, timeout):
        if self.win:
            data = self.win.read(512, timeout)
            self.rx.extend(data)
            return bool(data)
        r, _, _ = select.select([self.fd], [], [], timeout)
        if not r:
            return False
        try:
            data = os.read(self.fd, 512)
        except BlockingIOError:
            return False
        if data:
            self.rx.extend(data)
            return True
        return False

    def recv_frame(self, timeout):
        deadline = time.monotonic() + timeout
        while True:
            # resync
            while len(self.rx) >= 2 and not (self.rx[0] == 0xA5 and self.rx[1] == 0x5A):
                del self.rx[0]
            if len(self.rx) >= 3 and self.rx[2] > 64:
                del self.rx[0]
                continue
            if len(self.rx) >= 3:
                total = 6 + self.rx[2]
                if len(self.rx) >= total:
                    raw = bytes(self.rx[:total])
                    del self.rx[:total]
                    if crc8(raw[2:-1]) != raw[-1]:
                        continue
                    return raw[3], raw[4], raw[5:-1], raw
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return None
            self._read_some(min(remaining, 0.1))

    def request(self, cmd, payload=b'', timeout=3.0):
        seq = self.seq & 0xff
        self.seq = (self.seq + 1) & 0xff
        self.write(frame(seq, cmd, payload))
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f'timeout waiting for response cmd=0x{cmd:02x} seq={seq}')
            got = self.recv_frame(remaining)
            if got is None:
                raise TimeoutError(f'timeout waiting for response cmd=0x{cmd:02x} seq={seq}')
            rseq, rcmd, rpayload, raw = got
            if rseq != seq or rcmd != (0x80 | cmd):
                raise AssertionError(f'unexpected response seq={rseq} cmd=0x{rcmd:02x} raw={raw.hex()}')
            return rpayload

C = {
    'PING':0x00,'HELLO':0x01,'STATUS_GET':0x02,'SESSION_END':0x03,
    'DIAG_GET':0x04,'SETTINGS_GET':0x06,'SETTINGS_SET':0x07,
    'FUNCTION_START':0x10,'FUNCTION_STOP':0x11,'RESULT_GET':0x12,
    'MANUAL_GET':0x20,'MANUAL_HOLD':0x21,
    'IR_GET':0x28,'IR_HISTORY_GET':0x29,'IR_RESET':0x2A,
    'READ_CHUNK':0x40,
}
ST = {
    'OK':0x00,'BAD_PAYLOAD':0x01,'UNSUPPORTED_CMD':0x02,'BAD_ARG':0x03,
    'BAD_STATE':0x04,'NO_DATA':0x06,'VERSION_UNSUPPORTED':0x07,
}
FN = {'NONE':0,'COMPONENT':1,'ZENER':2,'CONTINUITY':3,'LIVE_R':4,'POT':5,'DHT':6,'IR':7,'ONEWIRE':8}
KIND_NAMES = ['UNKNOWN','INDUCTOR','RESISTANCE','DUAL_RESISTANCE','DIODE','DUAL_DIODE',
              'NPN','PNP','JFET_N','JFET_P','MOSFET_N','MOSFET_P','IGBT_N','IGBT_P',
              'SCR','TRIAC','CAPACITOR','ZENER']

passed = 0
def ok(cond, name):
    global passed
    if not cond:
        raise AssertionError('FAIL: ' + name)
    passed += 1
    print(f'PASS: {name}')

def expect_status(resp, code, name, exact_len=None):
    ok(len(resp) >= 1 and resp[0] == code, f'{name} status={code:#04x}')
    if exact_len is not None:
        ok(len(resp) == exact_len, f'{name} length={exact_len}')
    elif code != 0:
        ok(len(resp) == 1, f'{name} error payload is single byte')

def get_status(link):
    r = link.request(C['STATUS_GET'])
    expect_status(r, ST['OK'], 'STATUS_GET', 7)
    fn, flags = r[1], r[2]
    uptime = struct.unpack_from('<I', r, 3)[0]
    return {'fn':fn,'flags':flags,'uptime':uptime,'raw':r}

def manual_get(link, timeout=3):
    return link.request(C['MANUAL_GET'], timeout=timeout)

def check_result_get(link, expect_seq, expect_kind=None, name='RESULT_GET'):
    r = link.request(C['RESULT_GET'])
    ok(len(r) >= 6 and r[0] == ST['OK'], f'{name} OK')
    seq = struct.unpack_from('<I', r, 1)[0]
    kind = r[5]
    ok(seq == expect_seq, f'{name} seq={expect_seq}')
    if expect_kind is not None:
        ok(kind == expect_kind, f'{name} kind={expect_kind} ({KIND_NAMES[kind]})')
    # documented compact lengths
    lens = [6, 17, 13, 28, 14, 15, 21, 21, 25, 25, 19, 19, 17, 17, 11, 11, 16, 9]
    ok(len(r) == lens[kind], f'{name} compact length for kind {kind} ({KIND_NAMES[kind]})={lens[kind]} actual={len(r)}')
    return r, seq, kind

def main():
    link = SerialLink(PORT)
    original = None
    restore_needed = False
    session_open = True
    try:
        # No unsolicited chatter outside/at start of PC mode
        time.sleep(0.25)
        idle = link.rx
        link._read_some(0.2)
        ok(len(link.rx) == 0, 'no unsolicited UART bytes in PC Mode')

        # PING / HELLO / errors
        expect_status(link.request(C['PING']), ST['OK'], 'PING', 1)
        r = link.request(C['HELLO'], b'\x02')
        ok(len(r) == 18 and r[0] == ST['OK'], 'HELLO OK length=18')
        ok(r[1:5] == b'OLCR', 'HELLO magic OLCR')
        fw_version = config_version()
        ok(r[5] == 2 and tuple(r[6:9]) == fw_version,
           f'HELLO protocol major=2 firmware={fw_version[0]}.{fw_version[1]}.{fw_version[2]}')
        ok(r[9] == 64, 'HELLO max_payload=64')
        caps = struct.unpack_from('<I', r, 10)[0]
        ok((caps & 0x000087FF) == 0x000087FF,
           f'HELLO baseline + 1-Wire capabilities present={caps:#010x}')
        layout, engine_size = struct.unpack_from('<HH', r, 14)
        ok(layout == 1 and engine_size == 236,
           f'HELLO engine_layout={layout} engine_size={engine_size}')
        # Repeatable HELLO preserves state
        r2 = link.request(C['HELLO'], b'\x02')
        ok(r2 == r, 'HELLO repeatable with identical payload')
        expect_status(link.request(C['HELLO'], b'\x01'), ST['VERSION_UNSUPPORTED'], 'HELLO rejects v1 major')
        expect_status(link.request(C['HELLO'], b''), ST['BAD_PAYLOAD'], 'HELLO bad payload length')
        expect_status(link.request(0x30), ST['UNSUPPORTED_CMD'], 'unknown opcode')
        expect_status(link.request(C['STATUS_GET'], b'\x00'), ST['BAD_PAYLOAD'], 'STATUS_GET bad payload')
        for i, bad_cmd in enumerate((0x70, 0x7F, 0x80, 0xFF)):
            link.write(frame(0x60 + i, bad_cmd))
        time.sleep(0.1)
        link._read_some(0.2)
        ok(len(link.rx) == 0, 'out-of-range opcodes silently discarded')
        expect_status(link.request(C['PING']), ST['OK'], 'PING after out-of-range opcodes')

        # Bad CRC silently discarded, then parser recovers
        bad = bytearray(frame(0x77, C['PING']))
        bad[-1] ^= 0xFF
        link.write(bytes(bad))
        time.sleep(0.1)
        link._read_some(0.2)
        ok(len(link.rx) == 0, 'bad CRC frame silently discarded')
        expect_status(link.request(C['PING']), ST['OK'], 'PING after bad CRC')

        # STATUS_GET
        st0 = get_status(link)
        ok(st0['fn'] == FN['NONE'] and st0['flags'] == 0,
           'STATUS initial idle/NONE, flags clear')
        time.sleep(0.15)
        st1 = get_status(link)
        ok(st1['uptime'] >= st0['uptime'], 'STATUS uptime advances/non-decreasing')

        # DIAG_GET combined diagnostics and read-only calibration fields
        r = link.request(C['DIAG_GET'])
        expect_status(r, ST['OK'], 'DIAG_GET', 9)
        batt = struct.unpack_from('<H', r, 1)[0]
        ok(batt < 65535, f'DIAG battery_mv inferred {batt}')
        ok((r[3] & ~0x03) == 0, 'DIAG only IR/cal flags')
        ok((r[3] & 0x02) == 0x02, 'DIAG cal_record_valid flag set')
        scale = struct.unpack_from('<H', r, 4)[0]
        ok(3000 <= scale <= 7000, f'DIAG adc_scale plausible {scale}')
        print(f'  DIAG: battery_mv={batt}, flags=0x{r[3]:02x}, scale={scale}, '
              f't={r[6]},{r[7]},{r[8]}')
        expect_status(link.request(0x05), ST['UNSUPPORTED_CMD'], 'reserved opcode 0x05')

        # SETTINGS read/write validation/restore (3 named fields)
        r = link.request(C['SETTINGS_GET'])
        expect_status(r, ST['OK'], 'SETTINGS_GET', 4)
        original = bytes(r[1:4])
        print(f'  SETTINGS original={original.hex()}')
        bad = bytes([0, 1, 4])  # continuity_code out of range
        expect_status(link.request(C['SETTINGS_SET'], bad), ST['BAD_ARG'], 'SETTINGS_SET invalid field reject')
        ok(bytes(link.request(C['SETTINGS_GET'])[1:4]) == original, 'SETTINGS unchanged after rejected write')
        trial = bytes([0, 3, 3])  # buzzer off, autooff 300s, continuity 100ohm
        restore_needed = True
        r = link.request(C['SETTINGS_SET'], trial)
        expect_status(r, ST['OK'], 'SETTINGS_SET valid', 2)
        ok(r[1] == 1, f'SETTINGS_SET stored=1 ({r[1]})')
        ok(bytes(link.request(C['SETTINGS_GET'])[1:4]) == trial, 'SETTINGS_GET reflects new settings')
        r = link.request(C['SETTINGS_SET'], original)
        expect_status(r, ST['OK'], 'SETTINGS_SET restore', 2)
        ok(r[1] == 1, 'SETTINGS restore stored')
        restore_needed = False

        # READ_CHUNK validation and full raw snapshot
        expect_status(link.request(C['READ_CHUNK'], bytes([2,0,0,1])), ST['BAD_ARG'], 'READ_CHUNK unknown region')
        expect_status(link.request(C['READ_CHUNK'], bytes([1,0,0,0])), ST['BAD_ARG'], 'READ_CHUNK length 0')
        expect_status(link.request(C['READ_CHUNK'], bytes([1,0,0,57])), ST['BAD_ARG'], 'READ_CHUNK length 57')
        offset_total = bytes([1, engine_size & 0xff, (engine_size >> 8) & 0xff, 1])
        expect_status(link.request(C['READ_CHUNK'], offset_total), ST['BAD_ARG'],
                      'READ_CHUNK offset == total')
        expect_status(link.request(C['READ_CHUNK'], bytes([1,0,0,1]), timeout=3), ST['OK'], 'READ_CHUNK first byte')
        raw_engine = bytearray()
        offset = 0
        while offset < engine_size:
            n = min(56, engine_size - offset)
            req = bytes([1, offset & 0xff, (offset >> 8) & 0xff, n])
            r = link.request(C['READ_CHUNK'], req)
            expect_status(r, ST['OK'], f'READ_CHUNK offset {offset} len {n}')
            ok(len(r) == 7 + n, f'READ_CHUNK header+data length {7+n}')
            ok(r[1] == 1 and struct.unpack_from('<H', r, 2)[0] == offset, f'READ_CHUNK echoed offset {offset}')
            ok(struct.unpack_from('<H', r, 4)[0] == engine_size,
               f'READ_CHUNK total={engine_size}')
            ok(r[6] == n, f'READ_CHUNK actual length {n}')
            raw_engine.extend(r[7:])
            offset += n
        ok(len(raw_engine) == engine_size, 'READ_CHUNK full engine snapshot collected')
        # final clamping request
        r = link.request(C['READ_CHUNK'], bytes([1,230,0,56]))
        expect_status(r, ST['OK'], 'READ_CHUNK clamp past end')
        ok(r[6] == 6 and len(r) == 13, 'READ_CHUNK clamps to remaining 6 bytes')

        # Function control initial state
        expect_status(link.request(C['RESULT_GET']), ST['NO_DATA'], 'RESULT_GET before acquisition')
        expect_status(link.request(C['FUNCTION_START'], b'\x00'), ST['BAD_ARG'], 'FUNCTION_START fn=0')
        expect_status(link.request(C['FUNCTION_START'], b'\x09'), ST['BAD_ARG'], 'FUNCTION_START fn=9')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP idle')
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['ONEWIRE']])), ST['OK'], 'FUNCTION_START ONEWIRE', 1)
        ok(get_status(link)['fn'] == FN['ONEWIRE'], 'STATUS function=ONEWIRE')
        m = manual_get(link)
        expect_status(m, ST['OK'], 'MANUAL_GET ONEWIRE detecting', 32)
        ok((m[1] & 0x01) != 0 and m[2] == 0, 'MANUAL_GET ONEWIRE detecting/family=0')
        ok(m[24:32] == bytes(8), 'MANUAL_GET ONEWIRE detecting ROM zero')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP ONEWIRE', 1)

        # COMPONENT acquisition (open sockets)
        t0=time.monotonic()
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['COMPONENT']]), timeout=30), ST['OK'], 'FUNCTION_START COMPONENT', 1)
        print(f'  component acquisition elapsed {time.monotonic()-t0:.2f}s')
        st = get_status(link)
        ok(st['fn'] == FN['COMPONENT'], 'STATUS function=COMPONENT after completion')
        ok((st['flags'] & ~0x07) == 0, 'STATUS reserved flags zero')
        ok((st['flags'] & 0x01) != 0, 'STATUS result_ready set')
        rr, seq, kind = check_result_get(link, 1, name='RESULT_GET COMPONENT#1')
        ok(kind in (0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17), 'RESULT kind valid')
        print(f'  COMPONENT result seq={seq} kind={kind} ({KIND_NAMES[kind]}) len={len(rr)} hex={rr.hex()}')
        rr2 = link.request(C['RESULT_GET'])
        ok(rr2 == rr, 'RESULT_GET repeatable/latched')
        # COMPONENT second acquisition increments seq and clears prior first
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['COMPONENT']]), timeout=30), ST['OK'], 'FUNCTION_START COMPONENT#2', 1)
        rr3, seq3, kind3 = check_result_get(link, 2, name='RESULT_GET COMPONENT#2')
        ok(seq3 == 2, 'sequence increments on completed acquisition')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP keeps result', 1)
        ok(get_status(link)['fn'] == FN['NONE'], 'STATUS function=NONE after stop')
        rr4, seq4, _ = check_result_get(link, 2, name='RESULT_GET preserved after stop')
        ok(rr4 == rr3, 'latched result unchanged by FUNCTION_STOP')

        # ZENER acquisition
        t0=time.monotonic()
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['ZENER']]), timeout=30), ST['OK'], 'FUNCTION_START ZENER', 1)
        print(f'  zener acquisition elapsed {time.monotonic()-t0:.2f}s')
        st = get_status(link)
        ok(st['fn'] == FN['ZENER'], 'STATUS function=ZENER')
        ok((st['flags'] & 0x01) != 0, 'STATUS result_ready after Zener')
        rz, seqz, kindz = check_result_get(link, 3, expect_kind=17, name='RESULT_GET ZENER')
        vz, zf = struct.unpack_from('<HB', rz, 6)
        print(f'  ZENER result vz_mv={vz} flags=0x{zf:02x} hex={rz.hex()}')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP after Zener')

        # Manual functions
        # Continuity
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['CONTINUITY']])), ST['OK'], 'FUNCTION_START CONTINUITY', 1)
        ok(get_status(link)['fn'] == FN['CONTINUITY'], 'STATUS function=CONTINUITY')
        time.sleep(0.6)
        m = manual_get(link)
        expect_status(m, ST['OK'], 'MANUAL_GET CONTINUITY', 12)
        ok((m[1] & ~0x03) == 0, 'MANUAL_GET continuity reserved flag bits zero')
        res_deci = struct.unpack_from('<Q', m, 4)[0]
        print(f'  CONTINUITY flags=0x{m[1]:02x} roles={m[2]},{m[3]} res_deci={res_deci}')
        expect_status(link.request(C['MANUAL_HOLD'], b'\x01'), ST['OK'], 'MANUAL_HOLD continuity hold=1')
        m = manual_get(link)
        ok(len(m) == 12 and (m[1] & 0x02) != 0, 'MANUAL_GET shows hold flag')
        expect_status(link.request(C['MANUAL_HOLD'], b'\x01'), ST['OK'], 'MANUAL_HOLD idempotent hold=1')
        expect_status(link.request(C['MANUAL_HOLD'], b'\x02'), ST['BAD_ARG'], 'MANUAL_HOLD bad arg')
        expect_status(link.request(C['MANUAL_HOLD'], b'\x00'), ST['OK'], 'MANUAL_HOLD resume=0')
        m = manual_get(link)
        ok((m[1] & 0x02) == 0, 'MANUAL_GET hold flag clears on resume')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP CONTINUITY')

        # Live R
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['LIVE_R']])), ST['OK'], 'FUNCTION_START LIVE_R', 1)
        time.sleep(0.6)
        m = manual_get(link)
        expect_status(m, ST['OK'], 'MANUAL_GET LIVE_R', 12)
        print(f'  LIVE_R flags=0x{m[1]:02x} roles={m[2]},{m[3]} res_deci={struct.unpack_from("<Q",m,4)[0]}')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP LIVE_R')

        # Potentiometer
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['POT']])), ST['OK'], 'FUNCTION_START POT', 1)
        time.sleep(0.6)
        m = manual_get(link)
        expect_status(m, ST['OK'], 'MANUAL_GET POT', 61)
        ok((m[1] & ~0x0f) == 0, 'MANUAL_GET pot reserved flag bits zero')
        print(f'  POT flags=0x{m[1]:02x} track={m[2]} wiper={m[3]} endpoints={m[4]},{m[5]} pos={m[6]}')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP POT')

        # DHT
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['DHT']])), ST['OK'], 'FUNCTION_START DHT', 1)
        time.sleep(1.5)
        m = manual_get(link)
        expect_status(m, ST['OK'], 'MANUAL_GET DHT', 24)
        ok((m[1] & ~0x1f) == 0, 'MANUAL_GET dht reserved flag bits zero')
        humi = struct.unpack_from('<H', m, 7)[0]
        temp = struct.unpack_from('<h', m, 9)[0]
        frames = struct.unpack_from('<I', m, 16)[0]
        errors = struct.unpack_from('<I', m, 20)[0]
        print(f'  DHT flags=0x{m[1]:02x} type={m[2]} last_status={m[3]} pins={m[4]},{m[5]},{m[6]} humi={humi} temp={temp} frames={frames} errors={errors}')
        expect_status(link.request(C['MANUAL_HOLD'], b'\x01'), ST['OK'], 'MANUAL_HOLD DHT hold=1')
        m = manual_get(link)
        ok(len(m) == 24 and (m[1] & 0x10) != 0, 'MANUAL_GET DHT hold flag')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP DHT')

        # Manual commands invalid after stop
        expect_status(manual_get(link), ST['BAD_STATE'], 'MANUAL_GET without active manual function')
        expect_status(link.request(C['MANUAL_HOLD'], b'\x01'), ST['BAD_STATE'], 'MANUAL_HOLD without active manual function')

        # IR
        expect_status(link.request(C['FUNCTION_START'], bytes([FN['IR']])), ST['OK'], 'FUNCTION_START IR', 1)
        st = get_status(link)
        ok(st['fn'] == FN['IR'], 'STATUS function=IR')
        ok((st['flags'] & 0x04) != 0, 'STATUS ir_capture_active set')
        r = link.request(C['IR_GET'])
        expect_status(r, ST['OK'], 'IR_GET', 30)
        ok(r[1] & 0x02, 'IR_GET capture_active bit set')
        ok((r[1] & ~0x07) == 0, 'IR_GET reserved flag bits zero')
        ok(r[2:22] == bytes(20), 'IR_GET decoded fields zero before frame')
        frames, errors = struct.unpack_from('<II', r, 22)
        ok(frames == 0 and errors == 0, 'IR_GET counters initially zero')
        r = link.request(C['IR_HISTORY_GET'])
        expect_status(r, ST['OK'], 'IR_HISTORY_GET', 27)
        ok(r[1] == 0 and r[2:] == bytes(25), 'IR_HISTORY empty initially')
        expect_status(link.request(C['IR_RESET']), ST['OK'], 'IR_RESET', 1)
        r = link.request(C['IR_GET'])
        expect_status(r, ST['OK'], 'IR_GET after reset', 30)
        ok(r[1] & 0x02, 'IR_GET still capture_active after reset')
        expect_status(link.request(C['FUNCTION_STOP']), ST['OK'], 'FUNCTION_STOP IR')
        expect_status(link.request(C['IR_GET']), ST['BAD_STATE'], 'IR_GET without active IR')
        expect_status(link.request(C['IR_HISTORY_GET']), ST['BAD_STATE'], 'IR_HISTORY without active IR')
        expect_status(link.request(C['IR_RESET']), ST['BAD_STATE'], 'IR_RESET without active IR')

        # Final state and result still preserved
        st = get_status(link)
        ok(st['fn'] == FN['NONE'], 'STATUS final function NONE')
        check_result_get(link, 3, expect_kind=17, name='RESULT_GET preserved at end')

        # SESSION_END response then serial silence (exits PC mode)
        r = link.request(C['SESSION_END'])
        expect_status(r, ST['OK'], 'SESSION_END OK', 1)
        session_open = False
        # Verify device exited PC Mode: PING gets no response and no unsolicited bytes
        link.write(frame(0xAA, C['PING']))
        time.sleep(0.5)
        link._read_some(0.3)
        ok(len(link.rx) == 0, 'no response after SESSION_END (Tools menu)')

        print(f'ALL {passed} CHECKS PASSED')
    finally:
        try:
            if restore_needed and original is not None:
                try:
                    link.request(C['SETTINGS_SET'], original, timeout=1.0)
                except Exception as exc:
                    print(f'cleanup: settings restore failed: {exc}', file=sys.stderr)
            if session_open:
                try:
                    link.request(C['SESSION_END'], timeout=1.0)
                except Exception as exc:
                    print(f'cleanup: SESSION_END failed: {exc}', file=sys.stderr)
        finally:
            link.close()

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', default=PORT, required=PORT is None,
                        help='explicit CH341 serial port (Linux default: /dev/ttyUSB0; '
                             'required on Windows, for example COM3)')
    args = parser.parse_args()
    globals()['PORT'] = args.port
    main()
