import argparse
import gzip
import hashlib
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile

PROJECT = "bd1e3a7418878bff782cc963106c553881c2505d"
JUCE = "d6181bde38d858c283c3b7bf699ce6340c050b5d"
METER = "67b33abe1558160ed76ada1322329b0e9e058b02"
REPO = "https://github.com/coder-zhuzm/VoxGleam"
JREPO = "https://github.com/juce-framework/JUCE"
EREPO = "https://github.com/jiixyj/libebur128"
UCD = "https://www.unicode.org/Public/16.0.0/ucd/ReadMe.txt"
TEXT_CAP = 1024 * 1024
INPUT_PATHS = ("LICENSE", "README.md", "CMakeLists.txt", "apps", "cmake", "contracts",
               "core", "docs", "examples", "plugins", "scripts", "tests")
EXTERNAL = {
    "AGPL-3.0.txt": (
        "0c97efd25b5974b974ed9a8a18207bc4f55bb338",
        "https://raw.githubusercontent.com/spdx/license-list-data/v3.27.0/text/AGPL-3.0-only.txt"),
    "Unicode-3.0.txt": (
        "11f2842a303a7935740f7a1d09139b0b9c28c3b6",
        "https://raw.githubusercontent.com/spdx/license-list-data/v3.27.0/text/Unicode-3.0.txt"),
    "libogg-COPYING.txt": (
        "6111c6c5a6b95057e43d36b7c217b073bf5f9b22",
        "https://raw.githubusercontent.com/xiph/ogg/bada45718453ac27b56773ae663f7e65112f6a6e/COPYING"),
}
JNOTICES = (
    ("JUCE Framework (AGPLv3 route for this combined work)", "LICENSE.md"),
    ("Xiph.org Ogg/Vorbis interface notices", "modules/juce_audio_formats/codecs/oggvorbis/Ogg Vorbis Licence.txt"),
    ("Xiph.org libvorbis 1.3.7", "modules/juce_audio_formats/codecs/oggvorbis/libvorbis-1.3.7/COPYING"),
    ("HarfBuzz", "modules/juce_graphics/fonts/harfbuzz/COPYING"),
    ("SheenBidi", "modules/juce_graphics/unicode/sheenbidi/LICENSE"),
    ("Independent JPEG Group", "modules/juce_graphics/image_formats/jpglib/README"),
    ("PNG Reference Library", "modules/juce_graphics/image_formats/pnglib/LICENSE"),
    ("zlib", "modules/juce_core/zip/zlib/LICENSE"),
)
EMOJI = "modules/juce_graphics/fonts/harfbuzz/hb-unicode-emoji-table.hh"
ENV = dict(os.environ, GIT_NO_LAZY_FETCH="1", GIT_TERMINAL_PROMPT="0",
           GIT_OPTIONAL_LOCKS="0", GIT_LFS_SKIP_SMUDGE="1")
LICENSE_HEADER = """VoxGleam — Windows x64 desktop verification candidate

This combined desktop build is conveyed under the GNU Affero General Public
License version 3. The VoxGleam original source retains its MIT license.
Third-party notices accompany this package in THIRD-PARTY-NOTICES.txt.
The complete corresponding source, recipes, and license provenance are
available alongside this binary from the same place at no further charge;
see SOURCE-PROVENANCE.md and the matching project source archive.
No Windows signing or public release is implied.
"""

def require(ok, reason):
    if not ok:
        raise ValueError(reason)

def sha(data):
    return hashlib.sha256(data).hexdigest()

def file_sha(path):
    regular(path)
    h = hashlib.sha256()
    with path.open("rb") as data:
        for chunk in iter(lambda: data.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()

def blob(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()

def regular(path):
    info = path.lstat()
    require(stat.S_ISREG(info.st_mode), "not a regular file: " + path.name)
    return info

def plain_dir(path):
    require(stat.S_ISDIR(path.lstat().st_mode), "not an existing ordinary directory: " + path.name)
    return path.resolve(strict=True)

def text(data, label):
    require(0 < len(data) < TEXT_CAP, "text is empty/oversized: " + label)
    decoded = data.decode("utf-8")
    require(bool(decoded.strip()) and "\0" not in decoded, "unusable text: " + label)
    return data

def read_text(path):
    require(regular(path).st_size < TEXT_CAP, "text is oversized: " + path.name)
    return text(path.read_bytes(), path.name)

def git_cmd(repo, *args):
    return ["git", "-C", str(repo), "-c", "core.fsmonitor=false", "-c", "tar.umask=0022", *args]

def git(repo, *args):
    return subprocess.check_output(git_cmd(repo, *args), env=ENV)

def check_repo(path, commit, label):
    require(Path(git(path, "rev-parse", "--show-toplevel").decode().strip()).resolve(strict=True) == path,
            label + " must be the exact git worktree root")
    require(git(path, "rev-parse", "HEAD").decode().strip() == commit, label + " commit does not match pin")
    require(not git(path, "status", "--porcelain", "--untracked-files=no", "--ignore-submodules=none"),
            label + " has tracked changes")

def git_text(path, commit, filename):
    return text(git(path, "show", commit + ":" + filename), filename)

def heading(label, url, data):
    title = ("\n--- " + label + " ---\nSource: " + url + "\n\n").encode("utf-8")
    # Do not normalize, wrap, or translate third-party license text.
    return title + data + (b"" if data.endswith(b"\n") else b"\n")

def archive(path, repo):
    with tempfile.TemporaryFile() as tar:
        subprocess.run(git_cmd(repo, "archive", "--format=tar",
                               "--prefix=VoxGleam-" + PROJECT[:7] + "/", PROJECT, *INPUT_PATHS),
                       check=True, env=ENV, stdout=tar)
        tar.seek(0)
        with path.open("xb") as target, gzip.GzipFile(filename="", fileobj=target, mode="wb", mtime=0) as zipped:
            for chunk in iter(lambda: tar.read(1024 * 1024), b""):
                zipped.write(chunk)

def new_file(path, data):
    with path.open("xb") as out:
        out.write(data)

def exists_any(path):
    try:
        path.lstat()
        return True
    except FileNotFoundError:
        return False

def within(a, b):
    return a == b or b in a.parents

def main():
    p = argparse.ArgumentParser(description="Assemble pinned local license notices and corresponding-source metadata; no network.")
    for opt in ("project", "juce", "meter-source", "meter-dll", "program", "stage", "licenses", "build-recipe", "out"):
        p.add_argument("--" + opt, type=Path, required=True)
    args = p.parse_args()
    project, juce, meter, stage, texts = (plain_dir(getattr(args, name)) for name in
                                         ("project", "juce", "meter_source", "stage", "licenses"))
    for path, pin, name in ((project, PROJECT, "VoxGleam"), (juce, JUCE, "JUCE"), (meter, METER, "libebur128")):
        check_repo(path, pin, name)
    out = plain_dir(args.out.parent) / args.out.name
    require(args.out.name not in ("", ".", "..") and not exists_any(out), "output directory must be new")
    require(not within(out,stage) and not within(stage,out), "metadata output must be outside the app stage")
    require(not any(within(location, src) for src in (project,juce,meter,texts) for location in (out,stage)),
            "stage and output must be outside input trees")
    license_dest, notices_dest = stage / "LICENSE.txt", stage / "THIRD-PARTY-NOTICES.txt"
    require(not exists_any(license_dest) and not exists_any(notices_dest), "stage notices already exist")
    app = args.program
    app_hash = file_sha(app)
    meter_hash = file_sha(args.meter_dll)
    recipe = read_text(args.build_recipe)
    external = {}
    for name, (wanted, _url) in EXTERNAL.items():
        data = read_text(texts / name)
        require(blob(data) == wanted, "external license blob differs from pin: " + name)
        external[name] = data
    mit = git_text(project, PROJECT, "LICENSE")
    meter_notice = git_text(meter, METER, "COPYING")
    report = []
    licenses = LICENSE_HEADER.encode("utf-8")
    licenses += heading("GNU Affero General Public License version 3 (complete text, unmodified)",
                        EXTERNAL["AGPL-3.0.txt"][1], external["AGPL-3.0.txt"])
    licenses += heading("VoxGleam original source — MIT (preserved original notice)",
                        f"{REPO}/blob/{PROJECT}/LICENSE", mit)
    for label, name in JNOTICES:
        data = git_text(juce, JUCE, name)
        report.append((label, f"{JREPO}/blob/{JUCE}/{name.replace(' ', '%20')}", data))
    for title, name in (("Xiph.org libogg container", "libogg-COPYING.txt"),
                        ("Unicode data permission notice", "Unicode-3.0.txt")):
        report.append((title, EXTERNAL[name][1], external[name]))
    emoji_notice = git_text(juce, JUCE, EMOJI).decode().splitlines()
    unicode_origin = [x.split("# ", 1)[1] for x in emoji_notice[:20] if "# " in x]
    require(any("2024" in x and "Unicode" in x for x in unicode_origin), "Unicode provenance not found")
    report.append(("Unicode data attribution (HarfBuzz generated-table input header)",
                   f"{JREPO}/blob/{JUCE}/{EMOJI}", ("\n".join(unicode_origin) + "\n").encode()))
    report.append(("libebur128 1.2.6 — MIT", f"{EREPO}/blob/{METER}/COPYING", meter_notice))
    queue_path = "ebur128/queue/sys/queue.h"
    queue_header = git_text(meter, METER, queue_path).split(b"*/", 1)[0] + b"*/\n"
    require(b"University of California" in queue_header and b"SUCH DAMAGE" in queue_header, "missing BSD notice")
    report.append(("libebur128 queue.h - BSD notice", f"{EREPO}/blob/{METER}/{queue_path}", queue_header))
    notices = b"VoxGleam Windows desktop: third-party notices\n"
    notices += b"This software is based in part on the work of the Independent JPEG Group.\n"
    for label, url, data in report:
        notices += heading(label, url, data)
    text(licenses, "LICENSE.txt")
    text(notices, "THIRD-PARTY-NOTICES.txt")
    zip_name = f"VoxGleam-project-source-{PROJECT[:7]}.tar.gz"
    provenance = f"""# VoxGleam Windows desktop: corresponding-source provenance

This is local assembly evidence, not release/signing authorization or a native
execution receipt. It is scoped to the Windows x64 desktop verification build.
Verify the exact extracted EXE and DLL and complete the native acceptance separately.

| Input/output | Frozen value |
| --- | --- |
| VoxGleam source | [{PROJECT}]({REPO}/commit/{PROJECT}) |
| JUCE 8.0.8 corresponding upstream source | [{JUCE}]({JREPO}/archive/{JUCE}.tar.gz) |
| libebur128 1.2.6 corresponding upstream source | [{METER}]({EREPO}/archive/{METER}.tar.gz) |
| Actual native app executable SHA-256 | `{app_hash}` |
| Actual input libebur128 DLL SHA-256 | `{meter_hash}` |
| Runtime LICENSE.txt SHA-256 | `{sha(licenses)}` |
| Runtime THIRD-PARTY-NOTICES.txt SHA-256 | `{sha(notices)}` |
| Exact builder-provided recipe SHA-256 | `{sha(recipe)}` |

- Project source: `{zip_name}`, made with git archive of the exact
  commit. Its inputs include the app/core/CMake/support, build and stage scripts.
  It excludes the standalone marketing site and repository automation metadata.
  `BUILD-RECIPE.txt` is Python 3.11+; use a native VS 2022 x64 shell with CMake and pwsh.
  Run `python -B BUILD-RECIPE.txt PATH_TO_CLEAN_FROZEN_GIT_CHECKOUT` alongside
  the supplied license-inputs and helper scripts. It uses fresh runner scratch space,
  clones pinned dependencies, builds an auxiliary CLI for an offline synthetic test
  and starts then closes the extracted GUI. Run only on an isolated test machine.
  No installation, signing or audio I/O tests are performed.
- Actual build configuration must be recorded in the recipe and matched to
  the native log: staged adjacent meter DLL, JUCE GUI basics + audio formats + audio devices,
  Vorbis waveform preview ON, desktop VST3/AU/FLAC/MP3 OFF.
  The assembler binds bytes and pins but cannot infer the flags from the artifact.
- On the AGPLv3 distribution path, offer the exact archive and recipe together
  with the binary, with equivalent access to these frozen upstream sources at no
  extra charge. Retain upstream availability while offering the binary; if
  mirroring, review the precise needed JUCE subset and do not include irrelevant
  VST3/AAX SDKs by default. Preserve all notices and original MIT rights.
- Runtime bundle app/meter files are not this source archive; no proprietary Windows
  SDK, compiler, credentials, third-party plug-in, or recordings are enclosed.
- Unicode data origin: {UCD}. All three external license inputs were verified
  against immutable Git blob IDs before local assembly.

| Third-party notice / provenance | Exact source | Text SHA-256 |
| --- | --- | --- |
"""
    provenance += "".join(f"| {label} | <{url}> | `{sha(data)}` |\n" for label,url,data in report)
    created_stage = []
    os.mkdir(out,0o700)  # destination is exclusive; never merge into one
    try:
        archive(out / zip_name, project)
        new_file(out / "BUILD-RECIPE.txt", recipe)
        new_file(out / "SOURCE-PROVENANCE.md", provenance.encode("utf-8"))
        files = (zip_name, "BUILD-RECIPE.txt", "SOURCE-PROVENANCE.md")
        sums = "".join(f"{file_sha(out / name)}  {name}\n" for name in files).encode("ascii")
        require(file_sha(app)==app_hash and file_sha(args.meter_dll)==meter_hash,
                "candidate app or meter changed during assembly")
        for dest, data in ((license_dest,licenses), (notices_dest,notices)):
            with dest.open("xb") as f:
                created_stage.append(dest)
                f.write(data)
        new_file(out / "SHA256SUMS.txt", sums) # only a complete output receives checksums
    except BaseException:
        for file in created_stage:
            file.unlink(missing_ok=True)
        # Leave an incomplete owned output tree without a checksum receipt; it
        # must not be delivered. Retry in a fresh path. Never clean caller dirs.
        raise
    print("Local assembly only; no upload or distribution authorized.")
    print(f"{sha(licenses)}  stage/LICENSE.txt")
    print(f"{sha(notices)}  stage/THIRD-PARTY-NOTICES.txt")
    print(sums.decode("ascii"), end="")
    return 0

try:
    sys.exit(main())
except (OSError, subprocess.CalledProcessError, ValueError) as error:
    sys.exit("Assembly refused: " + str(error))
