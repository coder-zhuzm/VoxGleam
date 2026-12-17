"""Windows x64 desktop acceptance build only; no artifacts, releases or publishing."""
from pathlib import Path
import gzip, hashlib, json, math, os, shutil, subprocess, sys, tarfile, tempfile, zipfile

SOURCE = "bd1e3a7418878bff782cc963106c553881c2505d"
JUCE = "d6181bde38d858c283c3b7bf699ce6340c050b5d"
METER = "67b33abe1558160ed76ada1322329b0e9e058b02"
VERSION = "0.1.0"
HERE = Path(__file__).resolve().parent

def require(ok, why):
    if not ok:
        raise RuntimeError(why)

def run(*args):
    subprocess.run(args, check=True)

def capture(*args):
    return subprocess.check_output(args)

def sha(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def check(path, pin):
    require(capture("git", "-C", path, "rev-parse", "HEAD").decode().strip() == pin, "source mismatch")
    require(not capture("git", "-C", path, "status", "--porcelain", "--untracked-files=all"), "dirty checkout")

def native_build(src, work, *options, targets):
    run("cmake", "-S", src, "-B", work, "-G", "Visual Studio 17 2022", "-A", "x64",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5", "-DCMAKE_POLICY_DEFAULT_CMP0091=NEW",
        "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded", "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=/INCREMENTAL:NO /Brepro /OPT:REF /OPT:ICF",
        "-DCMAKE_SHARED_LINKER_FLAGS_RELEASE=/INCREMENTAL:NO /Brepro /OPT:REF /OPT:ICF", *options)
    run("cmake", "--build", work, "--config", "Release", "--parallel", "2", "--target", *targets)

def main(src):
    require(sys.platform == "win32" and sys.maxsize > 2**32 and sys.version_info >= (3,11), "native Windows x64 + Python 3.11+ only")
    src = src.resolve(strict=True)
    check(src, SOURCE)
    os.chdir(src)
    os.environ["GIT_TERMINAL_PROMPT"] = "0"
    os.environ["PYTHONUTF8"] = "1"
    q = Path(tempfile.mkdtemp(prefix="vgwin-", dir=os.getenv("RUNNER_TEMP"))).resolve(strict=True)
    require(src not in q.parents and HERE not in q.parents, "scratch inside checkout")
    juce, meter = q / "juce", q / "meter"
    for dep, branch, url, pin in (
        (juce, "8.0.8", "https://github.com/juce-framework/JUCE.git", JUCE),
        (meter, "v1.2.6", "https://github.com/jiixyj/libebur128.git", METER)):
        run("git", "clone", "--config", "core.autocrlf=false", "--depth", "1", "--branch", branch, url, dep)
        check(dep,pin)
    native_build(meter,q/"mb","-DBUILD_SHARED_LIBS=ON","-DENABLE_TESTS=OFF",targets=["ebur128"])
    run("cmake","--install",q/"mb","--config","Release","--prefix",q/"installed")
    dll = q / "installed/bin/ebur128.dll"
    dll_sha = sha(dll)
    build = q / "build"
    native_build(src,build,"-DBUILD_TESTING=OFF","-DVOXGLEAM_BUILD_DESKTOP=ON",
        "-DVOXGLEAM_BUILD_VST3=OFF","-DVOXGLEAM_ENABLE_DESKTOP_SMOKE=OFF","-DVOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD=OFF",
        "-DVOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE=OFF","-DVOXGLEAM_BUILD_VST3_SCAN_WORKER=OFF",
        "-DVOXGLEAM_BUILD_RACK_PROBE=OFF","-DVOXGLEAM_BUILD_LOCAL_REVIEW_TOOLS=OFF",
        "-DVOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW=ON","-DVOXGLEAM_ENABLE_FLAC_BACKING_PREVIEW=OFF",
        "-DVOXGLEAM_JUCE_SOURCE_DIR="+str(juce),targets=["VoxGleamDesktop","voxgleam"])
    for path, pin in ((src,SOURCE),(juce,JUCE),(meter,METER)):
        check(path,pin)
    exe = build / "apps/desktop/VoxGleamDesktop_artefacts/Release/VoxGleam.exe"
    cli = build / "Release/voxgleam.exe"
    exe_sha = sha(exe)
    print("Source",SOURCE,"Desktop",exe_sha,"Meter",dll_sha,flush=True)
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    dumpbins = capture(vswhere, "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                       "-find", r"VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe","-utf8").decode("utf-8-sig").splitlines()
    require(dumpbins,"MSVC dumpbin not found")
    dump = Path(sorted(dumpbins)[-1])
    for p in (exe,dll):
        run(dump,"/NOLOGO","/DEPENDENTS",p)
    run(dump,"/NOLOGO","/EXPORTS",dll)
    docs, stage, meta, assets = q/"docs",q/"stage",q/"metadata",q/"assets"
    docs.mkdir()
    assets.mkdir()
    (docs/"VERSION.txt").write_text(VERSION+"\n",encoding="utf-8")
    (docs/"QUICKSTART.txt").write_text(f"""VoxGleam · 声择 | Windows x64 | {VERSION} | {SOURCE}
内部桌面验收候选，未做 Windows 发布者签名。非安装程序、不含插件。
1. 解压至新的空目录，保留 VoxGleam.exe 和 ebur128.dll 在同一目录。不要从 ZIP 里直接运行。
2. 双击 VoxGleam.exe。若系统或浏览器阻止，请停止并记录原始提示，不要修改安全设置。
3. 先用合成示例，或导入已授权的 WAV 副本；选空目录输出，完成分析、盲听、揭晓、导出。
4. 保存工程后完全退出，再启动打开工程。请保留来源文件和输出供核对。
首次离线验收不需要声卡、插件或 OBS；不代表实际设备或 Windows 10/11 兼容性已经验证。
Unsigned x64 desktop acceptance only. Extract all files before launch. If blocked, stop.
No CLI, VST3, ASIO, third-party plug-ins or installer. Ogg Vorbis is waveform preview only.
See LICENSE.txt and THIRD-PARTY-NOTICES.txt plus the adjacent corresponding-source archive.
""", encoding="utf-8-sig")
    py = [sys.executable,"-B"]
    run(*py,HERE/"assemble-windows-licensing.py","--project",src,"--juce",juce,"--meter-source",meter,
        "--meter-dll",dll,"--program",exe,"--stage",docs,"--licenses",HERE/"license-inputs",
        "--build-recipe",Path(__file__).resolve(),"--out",meta)
    common = ["--package","desktop","--source-commit",SOURCE,"--meter-commit",METER,
              "--meter-sha256",dll_sha,"--program-sha256",exe_sha]
    stager = [*py,"scripts/release/stage_windows.py"]
    receipt = capture(*stager,"stage",*common,"--program",exe,"--meter",dll,"--docs",docs,"--output",stage)
    payload = json.loads(receipt)
    require(payload["distribution"]=="blocked" and payload["sourceCommitClaim"]==SOURCE and
            not payload["dependencyPolicy"]["externalVCRuntimePrerequisiteDLLs"],"unexpected stage")
    def verify(path):
        require(receipt == capture(*stager,"verify",*common,"--stage",path),"receipt mismatch")
    verify(stage)
    print(receipt.decode(),flush=True)
    rec = assets/"stage-receipt.json"
    rec.write_bytes(receipt)
    arch = json.loads(capture(*py,"scripts/release/archive_candidate.py","--target","windows-x64","--component","desktop",
                              "--stage",stage,"--receipt",rec,"--write-zip-to",assets))["archive"]
    require(arch["entriesReopenedAndVerified"] is True,"no archive verification")
    archive = assets / arch["name"]
    binary = assets / f"VoxGleam-{VERSION}-windows-x64-{SOURCE[:12]}-desktop.zip"
    archive.rename(binary)
    require(sha(binary)==arch["sha256"],"ZIP mismatch")
    unpack = q / "unpacked"
    unpack.mkdir()
    with zipfile.ZipFile(binary) as z:
        require(z.testzip() is None and len(z.infolist())==6 and set(z.namelist())==set(payload["files"]), "ZIP entries")
        z.extractall(unpack)
    verify(unpack)
    # Exercise this exact adjacent DLL through the non-shipping CLI, separately from GUI startup.
    fixture = q / "fixture"
    run(*py,"examples/make_demo.py",fixture)
    wav = fixture / "take.wav"
    initial = sha(wav)
    shutil.copyfile(unpack / "ebur128.dll", cli.with_name("ebur128.dll"))
    out = q / "audition"
    run(cli,"audition","--input",wav,"--out",out,"--seed","42","--goal","clarity")
    tracks = json.loads((out/"levels.json").read_text(encoding="utf-8"))["tracks"]
    levels = [t["integratedLufs"] for t in tracks]
    peaks = [t["truePeakDbtp"] for t in tracks]
    require(2 <= len(levels) <= 4 and all(math.isfinite(x) for x in levels+peaks) and
            max(levels)-min(levels) <= 0.5 and max(peaks) <= -1.0 and initial==sha(wav), "audition levels")
    print("PASS auxiliary CLI with packaged meter, unchanged synthetic input; integrated LUFS",levels,"dBTP",peaks,flush=True)
    run("pwsh","-NoProfile","-NonInteractive","-File",HERE/"window-smoke.ps1","-Desktop",unpack/"VoxGleam.exe","-Meter",unpack/"ebur128.dll")
    verify(unpack)
    print("PASS native desktop stage and ZIP extraction reverified after launch",flush=True)
    shutil.copytree(HERE/"license-inputs",meta/"license-inputs")
    for name in ("assemble-windows-licensing.py","window-smoke.ps1"):
        shutil.copyfile(HERE/name,meta/name)
    sources = assets / f"VoxGleam-corresponding-source-{SOURCE[:12]}.tar.gz"
    expected = {f"VoxGleam-project-source-{SOURCE[:7]}.tar.gz","BUILD-RECIPE.txt","SOURCE-PROVENANCE.md",
                "SHA256SUMS.txt","assemble-windows-licensing.py","window-smoke.ps1",
                "license-inputs/AGPL-3.0.txt","license-inputs/Unicode-3.0.txt","license-inputs/libogg-COPYING.txt"}
    require({x.relative_to(meta).as_posix() for x in meta.rglob("*") if x.is_file()}==expected,"unexpected source tree")
    with sources.open("xb") as stream, gzip.GzipFile(fileobj=stream,filename="",mode="wb",mtime=0) as gz, tarfile.open(fileobj=gz,mode="w",format=tarfile.USTAR_FORMAT) as tar:
        for name in sorted(expected):
            p = meta / name
            require(p.is_file() and not p.is_symlink() and p.stat().st_nlink==1,"unexpected source file")
            info = tarfile.TarInfo(name)
            info.size = p.stat().st_size
            info.mode = 0o644
            with p.open("rb") as item:
                tar.addfile(info,item)
    with tarfile.open(sources) as tar:
        require(tar.getnames()==sorted(expected),"source contents")
        for item in tar:
            require(item.isfile() and tar.extractfile(item).read()==(meta/item.name).read_bytes(),"source verification")
    sums = assets / "SHA256SUMS"
    sums.write_bytes("".join(f"{sha(p)}  {p.name}\n" for p in (binary,sources,rec)).encode("ascii"))
    print(sums.read_text(),end="")
    print(sha(sums)," SHA256SUMS")
    print("Local acceptance only. No upload, installation, signing, device or release actions.",flush=True)
    if os.getenv("GITHUB_ENV"):
        with open(os.environ["GITHUB_ENV"],"a",encoding="utf-8") as f:
            f.write(f"VOX_DRAFT_WORK={q}\nVOX_DRAFT_BINARY={binary.name}\nVOX_DRAFT_SOURCE_ASSET={sources.name}\n")

if __name__ == "__main__":
    main(Path(sys.argv[1]))
