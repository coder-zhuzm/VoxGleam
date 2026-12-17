"""Bounded, read-only import and meter-export inspection for D8 x64 PE files."""
import re
import struct

import preflight as pf

# Approved inbox dependency *names*. Does not prove the target OS can load them.
WINDOWS = set("""
advapi32 avrt bcrypt cabinet cfgmgr32 comctl32 comdlg32 crypt32 cryptbase
cryptnet d2d1 d3d11 d3d12 d3dcompiler_47 dbghelp dcomp dnsapi dsound
dwmapi dwrite dxgi gdi32 gdiplus hid imm32 iphlpapi kernel32 kernelbase
mf mfplat mfreadwrite mmdevapi mpr msacm32 msvcrt ncrypt netapi32
ntdll ole32 oleacc oleaut32 powrprof propsys psapi rpcrt4 secur32
setupapi shcore shell32 shlwapi ucrtbase user32 userenv usp10 version
windowscodecs winhttp wininet winmm wintrust ws2_32 wtsapi32
""".split())
UCRT = set("""
conio convert environment filesystem heap locale math multibyte private
process runtime stdio string time utility
""".split())
VC = set("""
concrt140 msvcp140 msvcp140_1 msvcp140_2 msvcp140_atomic_wait
msvcp140_codecvt_ids vcruntime140 vcruntime140_1
""".split())
METER_EXPORTS = {
    b"ebur128_init", b"ebur128_destroy", b"ebur128_add_frames_float",
    b"ebur128_loudness_global", b"ebur128_true_peak", b"ebur128_get_version",
}


class PE:
    def __init__(self, stream, size, role):
        self.stream, self.size = stream, size
        header = self.file(0, min(pf.MB, size))
        self.metadata = pf.inspect_pe(header, size, role)
        pe = struct.unpack_from("<I", header, 60)[0]
        section_count = struct.unpack_from("<H", header, pe + 6)[0]
        optional_size = struct.unpack_from("<H", header, pe + 20)[0]
        optional = pe + 24
        self.image_size, self.headers_size = struct.unpack_from("<II", header, optional + 56)
        section_table = optional + optional_size
        pf.require(section_table + section_count * 40 <= self.headers_size <= size, "pe_header_span")
        directory_count = struct.unpack_from("<I", header, optional + 108)[0]
        self.directories = [struct.unpack_from("<II", header, optional + 112 + i * 8)
                            for i in range(min(directory_count, 16))]
        self.sections = []
        for i in range(section_count):
            entry = section_table + i * 40
            virtual_size, start, raw_size, raw = struct.unpack_from("<IIII", header, entry + 8)
            flags = struct.unpack_from("<I", header, entry + 36)[0]
            pf.require(start >= self.headers_size and start + max(raw_size, virtual_size) <= self.image_size,
                       "pe_section_virtual_span")
            if raw_size:
                pf.require(self.headers_size <= raw and raw + raw_size <= size, "pe_section_file_span")
            self.sections.append((start, start + max(raw_size, virtual_size), raw, raw_size, flags))
        virtual = sorted((start, end) for start, end, _, _, _ in self.sections if start != end)
        physical = sorted((raw, raw + size) for _, _, raw, size, _ in self.sections if size)
        for spans in (virtual, physical):
            pf.require(all(a[1] <= b[0] for a, b in zip(spans, spans[1:])), "pe_overlapping_sections")

    def file(self, offset, count):
        pf.require(0 <= offset <= self.size and 0 < count <= self.size - offset, "pe_file_span")
        self.stream.seek(offset)
        data = self.stream.read(count)
        pf.require(len(data) == count, "file_changed")
        return data

    def raw_rva(self, rva):
        for start, _, raw, size, flags in self.sections:
            delta = rva - start
            if 0 <= delta < size:
                return raw + delta, size - delta, flags
        raise pf.Rejected("pe_unmapped_rva")

    def rva(self, rva, count):
        offset, available, _ = self.raw_rva(rva)
        pf.require(0 < count <= available, "pe_rva_span")
        return self.file(offset, count)

    def string(self, rva):
        offset, available, _ = self.raw_rva(rva)
        name, zero, _ = self.file(offset, min(available, 256)).partition(b"\0")
        pf.require(bool(name and zero), "pe_unterminated_name")
        return name

    def directory(self, index):
        if index >= len(self.directories):
            return 0, 0
        start, size = self.directories[index]
        pf.require(bool(start) == bool(size), "pe_directory_span")
        return start, size

    def imports(self, delay=False):
        start, size = self.directory(13 if delay else 1)
        if not start:
            return []
        stride = 32 if delay else 20
        pf.require(stride <= size <= 64 * 1024, "pe_import_directory")
        table = self.rva(start, size)
        names = set()
        for i in range(0, size - stride + 1, stride):
            row = table[i:i + stride]
            if not any(row):
                return sorted(names)
            if delay:
                attrs, name_offset = struct.unpack_from("<II", row)
                pf.require(attrs == 1, "pe_delay_import_requires_rva")
            else:
                name_offset = struct.unpack_from("<I", row, 12)[0]
            name = self.string(name_offset)
            pf.require(re.fullmatch(rb"[A-Za-z0-9_.-]{1,96}\.dll", name, re.IGNORECASE)
                       and b".." not in name, "pe_import_basename_required")
            names.add(name.decode("ascii").lower())
        raise pf.Rejected("pe_import_terminator")

    def meter_exports(self):
        start, size = self.directory(0)
        pf.require(start and 40 <= size <= pf.MB, "pe_meter_export_directory")
        fields = struct.unpack("<IIHHIIIIIII", self.rva(start, 40))
        _, _, _, _, dll_name, _, function_count, name_count, addresses, names, ordinals = fields
        pf.require(self.string(dll_name).lower() == b"ebur128.dll", "pe_meter_internal_name")
        pf.require(0 < name_count <= function_count <= 4096, "pe_meter_export_count")
        addr_data = self.rva(addresses, 4 * function_count)
        name_data = self.rva(names, 4 * name_count)
        ordinal_data = self.rva(ordinals, 2 * name_count)
        found = set()
        for n in range(name_count):
            name = self.string(struct.unpack_from("<I", name_data, n * 4)[0])
            if name not in METER_EXPORTS:
                continue
            ordinal = struct.unpack_from("<H", ordinal_data, n * 2)[0]
            pf.require(ordinal < function_count and name not in found, "pe_meter_export_ordinal")
            address = struct.unpack_from("<I", addr_data, ordinal * 4)[0]
            pf.require(not start <= address < start + size, "pe_meter_forwarded_export")
            _, _, flags = self.raw_rva(address)
            pf.require(flags & 0x20000000, "pe_meter_export_not_code")
            found.add(name)
        pf.require(found == METER_EXPORTS, "pe_meter_missing_export")
        return sorted(name.decode("ascii") for name in found)


def classify(imports, role, allow_vc):
    prerequisites = set()
    for dll in sorted(imports):
        stem = dll[:-4]
        if stem in WINDOWS or (dll.startswith("api-ms-win-crt-") and dll.endswith("-l1-1-0.dll")
                               and dll.removeprefix("api-ms-win-crt-").removesuffix("-l1-1-0.dll") in UCRT):
            continue
        if dll == "ebur128.dll" and role != "meter":
            continue  # This exact companion is always included and inspected.
        if stem in VC:
            pf.require(allow_vc, "vc_runtime_prerequisite_not_declared:" + dll)
            prerequisites.add(dll)
        else:
            raise pf.Rejected("unapproved_import:" + dll)
    return prerequisites


def require_portable(prerequisites):
    pf.require(not prerequisites, "windows_portable_requires_no_external_vc_runtime")


def inspect_stream(stream, size, role, allow_vc):
    image = PE(stream, size, role)
    normal = image.imports()
    delayed = image.imports(delay=True)
    pf.require(bool(normal), "pe_no_static_imports")
    runtime = classify(set(normal) | set(delayed), role, allow_vc)
    exports = image.meter_exports() if role == "meter" else []
    return {**image.metadata, "imports": normal, "delayImports": delayed,
            "requiredMeterExports": exports}, runtime


def inspect(path, state, role, allow_vc):
    with path.open("rb") as stream:
        return inspect_stream(stream, state.st_size, role, allow_vc)
