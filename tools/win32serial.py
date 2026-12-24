"""Windows serial transport and COM port discovery (ctypes, standard library only).

Importable on every platform; the Win32 libraries are loaded on first use.
"""

from __future__ import annotations

import ctypes
from ctypes import wintypes
from functools import lru_cache
import re
import time

GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
OPEN_EXISTING = 3
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
MAXDWORD = 0xFFFFFFFF
PURGE_ALL = 0x000F  # abort and clear both directions

DIGCF_PRESENT = 0x02
DICS_FLAG_GLOBAL = 1
DIREG_DEV = 1
KEY_READ = 0x20019
SPDRP_SERVICE = 0x04
SPDRP_FRIENDLYNAME = 0x0C


class DCB(ctypes.Structure):
    _fields_ = [
        ("DCBlength", wintypes.DWORD), ("BaudRate", wintypes.DWORD),
        ("flags", wintypes.DWORD),  # the C bit fields, fBinary is bit 0
        ("wReserved", wintypes.WORD), ("XonLim", wintypes.WORD),
        ("XoffLim", wintypes.WORD), ("ByteSize", wintypes.BYTE),
        ("Parity", wintypes.BYTE), ("StopBits", wintypes.BYTE),
        ("XonChar", ctypes.c_char), ("XoffChar", ctypes.c_char),
        ("ErrorChar", ctypes.c_char), ("EofChar", ctypes.c_char),
        ("EvtChar", ctypes.c_char), ("wReserved1", wintypes.WORD),
    ]


class COMMTIMEOUTS(ctypes.Structure):
    _fields_ = [(name, wintypes.DWORD) for name in (
        "ReadIntervalTimeout", "ReadTotalTimeoutMultiplier", "ReadTotalTimeoutConstant",
        "WriteTotalTimeoutMultiplier", "WriteTotalTimeoutConstant")]


class GUID(ctypes.Structure):
    _fields_ = [("Data1", wintypes.DWORD), ("Data2", wintypes.WORD),
                ("Data3", wintypes.WORD), ("Data4", ctypes.c_ubyte * 8)]


class SP_DEVINFO_DATA(ctypes.Structure):
    _fields_ = [("cbSize", wintypes.DWORD), ("ClassGuid", GUID),
                ("DevInst", wintypes.DWORD), ("Reserved", ctypes.c_size_t)]


GUID_DEVCLASS_PORTS = GUID(0x4D36E978, 0xE325, 0x11CE,
                           (ctypes.c_ubyte * 8)(0xBF, 0xC1, 0x08, 0x00, 0x2B, 0xE1, 0x03, 0x18))


def _declare(function, restype, *argtypes):
    function.restype = restype
    function.argtypes = argtypes


@lru_cache(maxsize=None)
def _kernel32():
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    H, D, B, P = wintypes.HANDLE, wintypes.DWORD, wintypes.BOOL, ctypes.c_void_p
    _declare(k.CreateFileW, H, wintypes.LPCWSTR, D, D, P, D, D, H)
    _declare(k.CloseHandle, B, H)
    _declare(k.GetCommState, B, H, ctypes.POINTER(DCB))
    _declare(k.SetCommState, B, H, ctypes.POINTER(DCB))
    _declare(k.SetCommTimeouts, B, H, ctypes.POINTER(COMMTIMEOUTS))
    _declare(k.PurgeComm, B, H, D)
    _declare(k.ReadFile, B, H, P, D, ctypes.POINTER(D), P)
    _declare(k.WriteFile, B, H, P, D, ctypes.POINTER(D), P)
    _declare(k.FlushFileBuffers, B, H)
    return k


def _check(ok):
    if not ok:
        # Maps ERROR_ACCESS_DENIED to PermissionError, ERROR_FILE_NOT_FOUND likewise.
        raise ctypes.WinError(ctypes.get_last_error())


def normalize_name(name: str) -> str:
    r"""Turn 'com3', 'COM3:' or '\\.\COM3' into 'COM3'."""
    return name.strip().removeprefix("\\\\.\\").rstrip(":").upper()


class WindowsSerial:
    """Blocking-style 115200 8N1 transport with the same interface as LinuxSerial."""

    def __init__(self, path):
        self.name = normalize_name(str(path))
        self.handle = None

    def __enter__(self) -> WindowsSerial:
        k = _kernel32()
        # Share mode 0 gives exclusive access; \\.\ is required for COM10 and up.
        handle = k.CreateFileW("\\\\.\\" + self.name, GENERIC_READ | GENERIC_WRITE,
                               0, None, OPEN_EXISTING, 0, None)
        _check(handle != INVALID_HANDLE_VALUE)
        self.handle = handle
        try:
            dcb = DCB(DCBlength=ctypes.sizeof(DCB))
            _check(k.GetCommState(handle, ctypes.byref(dcb)))
            dcb.BaudRate = 115200
            dcb.ByteSize = 8
            dcb.Parity = 0
            dcb.StopBits = 0  # ONESTOPBIT
            # fBinary only: no flow control, DTR and RTS disabled.
            dcb.flags = 1
            _check(k.SetCommState(handle, ctypes.byref(dcb)))
            _check(k.PurgeComm(handle, PURGE_ALL))
            return self
        except BaseException:
            self.close()
            raise

    def close(self):
        if self.handle is not None:
            handle, self.handle = self.handle, None
            _kernel32().CloseHandle(handle)

    def __exit__(self, typ, val, tb):
        self.close()

    def _set_timeouts(self, read_ms: int = 0, write_ms: int = 0):
        # MAXDWORD interval (and multiplier) makes ReadFile return as soon as
        # any bytes are available, waiting at most read_ms for the first one.
        timeouts = COMMTIMEOUTS(MAXDWORD, MAXDWORD if read_ms else 0, read_ms, 0, write_ms)
        _check(_kernel32().SetCommTimeouts(self.handle, ctypes.byref(timeouts)))

    def write(self, data: bytes, timeout: float = 10.0):
        deadline = time.monotonic() + timeout
        view = bytes(data)
        while view:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("Serial write timed out.")
            self._set_timeouts(write_ms=max(1, int(remaining * 1000)))
            written = wintypes.DWORD()
            _check(_kernel32().WriteFile(self.handle, view, len(view),
                                         ctypes.byref(written), None))
            view = view[written.value:]

    def drain(self):
        _check(_kernel32().FlushFileBuffers(self.handle))

    def read(self, size: int, timeout: float) -> bytes:
        self._set_timeouts(read_ms=max(0, int(timeout * 1000)))
        buffer = ctypes.create_string_buffer(size)
        count = wintypes.DWORD()
        _check(_kernel32().ReadFile(self.handle, buffer, size, ctypes.byref(count), None))
        return buffer.raw[:count.value]


def parse_instance_id(instance_id: str) -> tuple[str, str]:
    r"""Return (vendor, product) from an ID such as USB\VID_1A86&PID_7523\..."""
    match = re.match(r"USB\\VID_([0-9A-F]{4})&PID_([0-9A-F]{4})", instance_id, re.IGNORECASE)
    return (match[1].lower(), match[2].lower()) if match else ("", "")


def list_ports() -> list[tuple[str, str, str, str, str]]:
    """Present COM ports as (name, vendor, product, driver, description), without opening them."""
    import winreg

    api = ctypes.WinDLL("setupapi", use_last_error=True)
    H, D, B, P = wintypes.HANDLE, wintypes.DWORD, wintypes.BOOL, ctypes.c_void_p
    info_p = ctypes.POINTER(SP_DEVINFO_DATA)
    _declare(api.SetupDiGetClassDevsW, H, ctypes.POINTER(GUID), wintypes.LPCWSTR, H, D)
    _declare(api.SetupDiEnumDeviceInfo, B, H, D, info_p)
    _declare(api.SetupDiGetDeviceInstanceIdW, B, H, info_p, wintypes.LPWSTR, D, P)
    _declare(api.SetupDiGetDeviceRegistryPropertyW, B, H, info_p, D, P, P, D, P)
    _declare(api.SetupDiOpenDevRegKey, H, H, info_p, D, D, D, D)
    _declare(api.SetupDiDestroyDeviceInfoList, B, H)

    devices = api.SetupDiGetClassDevsW(ctypes.byref(GUID_DEVCLASS_PORTS), None, None,
                                       DIGCF_PRESENT)
    _check(devices != INVALID_HANDLE_VALUE)

    def text_property(info, prop):
        buffer = ctypes.create_unicode_buffer(512)
        ok = api.SetupDiGetDeviceRegistryPropertyW(
            devices, ctypes.byref(info), prop, None, buffer, ctypes.sizeof(buffer), None)
        return buffer.value if ok else ""

    result = []
    try:
        index = 0
        while True:
            info = SP_DEVINFO_DATA(cbSize=ctypes.sizeof(SP_DEVINFO_DATA))
            if not api.SetupDiEnumDeviceInfo(devices, index, ctypes.byref(info)):
                break
            index += 1
            key = api.SetupDiOpenDevRegKey(devices, ctypes.byref(info), DICS_FLAG_GLOBAL,
                                           0, DIREG_DEV, KEY_READ)
            if key == INVALID_HANDLE_VALUE:
                continue
            try:
                name = str(winreg.QueryValueEx(key, "PortName")[0])
            except OSError:
                continue
            finally:
                winreg.CloseKey(key)
            if not name.upper().startswith("COM"):
                continue  # the Ports class also holds LPT devices
            instance = ctypes.create_unicode_buffer(512)
            api.SetupDiGetDeviceInstanceIdW(devices, ctypes.byref(info), instance,
                                            len(instance), None)
            vendor, product = parse_instance_id(instance.value)
            result.append((name, vendor, product, text_property(info, SPDRP_SERVICE),
                           text_property(info, SPDRP_FRIENDLYNAME)))
    finally:
        api.SetupDiDestroyDeviceInfoList(devices)
    return sorted(result, key=lambda row: (len(row[0]), row[0]))
