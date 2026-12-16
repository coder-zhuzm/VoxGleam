"""Build receipt for CMake's own VST3 fixture and scanner targets, not a loader.

Only the explicit native Linux x64 test target invokes this script. Binding
comes from its build graph, not from a CLI path accepted by the fixture or
from a fingerprint list in a scene. No module is opened as code here.
"""
import hashlib
import os
from pathlib import Path
import sys


def exact_path(arg):
    path = Path(arg)
    if not path.is_absolute() or path.resolve(strict=True) != path:
        raise ValueError("expected exact canonical build target")
    return path


def digest(path):
    if not path.is_file() or path.is_symlink() or not 0 < path.stat().st_size <= 256 * 1024 * 1024:
        raise ValueError("invalid first-party artifact file")
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(128 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def cpp_bytes(name, text):
    # Generate byte literals rather than embedding unescaped source paths.
    values = ",".join(f"static_cast<char>(0x{x:02x})" for x in text.encode("utf-8"))
    return f"inline constexpr char {name}[] = {{{values},0}};\n"


def make(bundle_arg, binary_arg, scanner_arg, output_arg):
    bundle, binary, scanner = map(exact_path, (bundle_arg, binary_arg, scanner_arg))
    binary_rel = Path("Contents/x86_64-linux/VoxGleam.so")
    manifest_rel = Path("Contents/Resources/moduleinfo.json")
    if (bundle.name != "VoxGleam.vst3" or not bundle.is_dir()
            or binary != bundle / binary_rel or not scanner.is_file()
            or scanner.name != "voxgleam-vst3-scan-worker" or not os.access(scanner, os.X_OK)):
        raise ValueError("not the first-party native Linux build layout")
    for entry in bundle.rglob("*"):
        if entry.is_symlink() or (not entry.is_dir() and entry.relative_to(bundle) not in {binary_rel, manifest_rel}):
            raise ValueError("unexpected entry in first-party build layout")
    data = [
        ("bundle", str(bundle)),
        ("scanner", str(scanner)),
        ("binaryRelative", binary_rel.as_posix()),
        ("binarySha256", digest(binary)),
        ("manifestSha256", digest(bundle / manifest_rel)),
    ]
    output = Path(output_arg)
    output.parent.mkdir(parents=True, exist_ok=True)
    body = "namespace vgLabBuild {\n" + "".join(cpp_bytes(*pair) for pair in data) + "}\n"
    # This output lives in the build tree and is reproducible for fixed inputs.
    stage = output.with_suffix(".hpp.stage")
    stage.write_text(body, encoding="ascii")
    stage.replace(output)


if __name__ == "__main__":
    if len(sys.argv) != 5:
        raise SystemExit("needs bundle, native executable, scanner and output build targets")
    try:
        make(*sys.argv[1:])
    except (OSError, ValueError) as error:
        raise SystemExit(f"cannot generate stopped own VST3 fixture receipt: {error}") from None
