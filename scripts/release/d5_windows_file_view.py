"""Windows-only, no-follow file views for the D5 developer generator."""
from contextlib import contextmanager
import ctypes
from ctypes import wintypes
import hashlib
import msvcrt
import os
import stat
from typing import NamedTuple

from preflight import require

_KERNEL = ctypes.WinDLL("kernel32", use_last_error=True)
_INVALID = ctypes.c_void_p(-1).value
_READ_ATTRIBUTES = 0x80
_GENERIC_READ = 0x80000000
_SHARE_READ, _SHARE_WRITE, _SHARE_DELETE = 1, 2, 4
_OPEN_EXISTING = 3
_FILE_TYPE_DISK = 1
_OPEN_REPARSE_POINT = 0x00200000
_BACKUP_SEMANTICS = 0x02000000
_FILE_BASIC_INFO, _FILE_STANDARD_INFO, _FILE_ID_INFO = 0, 1, 18


class _Basic(ctypes.Structure):
    _fields_ = [("created", ctypes.c_int64), ("accessed", ctypes.c_int64),
                ("written", ctypes.c_int64), ("changed", ctypes.c_int64),
                ("attributes", wintypes.DWORD)]


class _Standard(ctypes.Structure):
    _fields_ = [("allocation", ctypes.c_int64), ("size", ctypes.c_int64),
                ("links", wintypes.DWORD), ("delete_pending", ctypes.c_ubyte),
                ("directory", ctypes.c_ubyte)]


class _Id(ctypes.Structure):
    _fields_ = [("volume", ctypes.c_uint64), ("identifier", ctypes.c_ubyte * 16)]


class FileView(NamedTuple):
    st_dev: int
    file_id: bytes
    st_mode: int
    st_nlink: int
    st_size: int
    attributes: int
    created: int
    written: int
    changed: int


_CREATE = _KERNEL.CreateFileW
_CREATE.argtypes = (wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                    wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE)
_CREATE.restype = wintypes.HANDLE
_CLOSE = _KERNEL.CloseHandle
_CLOSE.argtypes = (wintypes.HANDLE,)
_CLOSE.restype = wintypes.BOOL
_INFO = _KERNEL.GetFileInformationByHandleEx
_INFO.argtypes = (wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD)
_INFO.restype = wintypes.BOOL
_TYPE = _KERNEL.GetFileType
_TYPE.argtypes = (wintypes.HANDLE,)
_TYPE.restype = wintypes.DWORD
_DRIVE_TYPE = _KERNEL.GetDriveTypeW
_DRIVE_TYPE.argtypes = (wintypes.LPCWSTR,)
_DRIVE_TYPE.restype = ctypes.c_uint


def fixed_drive(anchor):
    return _DRIVE_TYPE(anchor) == 3


class _Opened:
    def __init__(self, handle):
        self.handle = handle

    def take_read_fd(self):
        # A successful CRT conversion transfers ownership. If conversion
        # raises, the context still owns and closes the original handle.
        fd = msvcrt.open_osfhandle(self.handle, os.O_RDONLY | os.O_BINARY)
        self.handle = None
        return fd


@contextmanager
def _open(path, read=False):
    access = _READ_ATTRIBUTES | (_GENERIC_READ if read else 0)
    share = _SHARE_READ if read else _SHARE_READ | _SHARE_WRITE | _SHARE_DELETE
    handle = _CREATE(os.fspath(path), access, share, None, _OPEN_EXISTING,
                     _OPEN_REPARSE_POINT | _BACKUP_SEMANTICS, None)
    if handle in (None, _INVALID):
        raise ctypes.WinError(ctypes.get_last_error())
    selected = _Opened(handle)
    try:
        yield selected
    finally:
        if selected.handle is not None:
            _CLOSE(selected.handle)


def _information(handle, category, record):
    outside = record()
    if not _INFO(handle, category, ctypes.byref(outside), ctypes.sizeof(outside)):
        raise ctypes.WinError(ctypes.get_last_error())
    return outside


def _view(handle):
    require(_TYPE(handle) == _FILE_TYPE_DISK, "not_a_disk_file")
    basic = _information(handle, _FILE_BASIC_INFO, _Basic)
    require(not basic.attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT, "linked_entry")
    require(not basic.attributes & stat.FILE_ATTRIBUTE_OFFLINE, "offline_member")
    standard = _information(handle, _FILE_STANDARD_INFO, _Standard)
    node = _information(handle, _FILE_ID_INFO, _Id)
    identifier = bytes(node.identifier)
    require(bool(standard.directory) == bool(basic.attributes & stat.FILE_ATTRIBUTE_DIRECTORY)
            and not standard.delete_pending and standard.size >= 0 and standard.links > 0
            and node.volume and any(identifier), "invalid_native_file_identity")
    return FileView(node.volume, identifier, stat.S_IFDIR if standard.directory else stat.S_IFREG,
                    standard.links, standard.size, basic.attributes,
                    basic.created, basic.written, basic.changed)


def observe(path):
    with _open(path) as selected:
        return _view(selected.handle)


def measure(path, before, capture):
    # Reuse the descriptor's real handle for both observations around the
    # read. Last access is deliberately not identity: the read may set it.
    with _open(path, read=True) as selected:
        require(_view(selected.handle) == before, "file_changed_while_opening")
        fd = selected.take_read_fd()
        try:
            native = msvcrt.get_osfhandle(fd)
            sha, data, remaining = hashlib.sha256(), bytearray(), before.st_size
            with os.fdopen(fd, "rb", closefd=False) as stream:
                while remaining:
                    chunk = stream.read(min(128 * 1024, remaining))
                    require(bool(chunk), "file_truncated")
                    remaining -= len(chunk)
                    sha.update(chunk)
                    if capture:
                        data.extend(chunk)
                require(not stream.read(1) and _view(native) == before
                        and observe(path) == before, "file_changed_while_reading")
            return sha.hexdigest(), before, bytes(data)
        finally:
            os.close(fd)
