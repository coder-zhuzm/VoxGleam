"""Linux: VOX_SCAN_TOOL=/abs/path/to/voxgleam-vst3-scan-worker python3 -B .../test_scan_cli.py

Empty synthetic packages only by default. To also verify a successful repair,
supply VOX_OWN_VST3 and VOX_OWN_VST3_SHA256 for your trusted local Linux
x86_64 VoxGleam build. This copies just that verified first-party image.
"""
import errno
import hashlib
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time
import unittest
from contextlib import contextmanager


@unittest.skipUnless(sys.platform == "linux" and os.environ.get("VOX_SCAN_TOOL"),
                     "requires the optional native Linux scanner")
class Inspector(unittest.TestCase):
    def setUp(self):
        self.tool = Path(os.environ["VOX_SCAN_TOOL"]).resolve(strict=True)
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.module = self.root / "selection & spaces" / "VoxGleam.vst3"
        self.module.mkdir(parents=True)
        self.env = dict(os.environ, TMPDIR=str(self.root))

    @contextmanager
    def terminal(self, module):
        master, slave = os.openpty()
        try:
            with subprocess.Popen([self.tool, "--inspect", module], env=self.env,
                                  stdin=slave, stdout=slave, stderr=slave) as process:
                os.close(slave)
                slave = -1
                transcript = bytearray()

                def read(target=b""):
                    deadline = time.monotonic() + 15
                    while not target or target not in transcript:
                        ready = select.select([master], [], [], max(0, deadline - time.monotonic()))[0]
                        self.assertTrue(ready, transcript)
                        try:
                            data = os.read(master, 8192)
                        except OSError as error:
                            if error.errno != errno.EIO:
                                raise
                            data = b""
                        if not data:
                            break
                        transcript.extend(data)
                    self.assertIn(target, transcript)
                    return bytes(transcript)

                def finish(code):
                    output = read()
                    self.assertEqual(process.wait(timeout=3), code, output)
                    self.assertFalse(list(self.root.glob("vgscan-*")))
                    return output

                try:
                    yield read, lambda line: os.write(master, line + b"\n"), finish
                finally:
                    if process.poll() is None:
                        process.kill()
        finally:
            os.close(master)
            if slave >= 0:
                os.close(slave)

    def test_pipe_refused(self):
        result = subprocess.run([self.tool, "--inspect", self.module], input=b"SCAN\n",
                                capture_output=True, env=self.env, timeout=5)
        self.assertEqual(result.returncode, 2)
        self.assertIn(b"interactive terminal", result.stderr)

    def test_alias_and_relative_refused(self):
        alias = self.root / "alias.vst3"
        alias.symlink_to(self.module)
        for path in (alias, "relative.vst3"):
            with self.terminal(path) as (_, _, finish):
                self.assertNotIn(b"Type SCAN", finish(2))

    def test_escaped_display_and_cancel(self):
        weird = self.root / "voice\n\x1b[31m.vst3"
        weird.mkdir()
        with self.terminal(weird) as (read, enter, finish):
            output = read(b"Type SCAN")
            self.assertIn(b"NOT a sandbox", output)
            self.assertIn(b"voice\\x0A\\x1B[31m", output)
            self.assertNotIn(b"\x1b", output)
            enter(b"SCAN ")
            self.assertNotIn(b"Quarantined", finish(4))

    def test_retry_renews_ticket_and_rejects_stale_input(self):
        with self.terminal(self.module) as (read, enter, finish):
            read(b"Type SCAN")
            enter(b"SCAN")
            self.assertIn(b"Quarantined", read(b"Type RETRY 1 "))
            enter(b"RETRY 1")
            read(b"Type RETRY 2 ")
            enter(b"RETRY 1")
            result = finish(3)
            self.assertEqual(result.count(b"Quarantined"), 2)
            self.assertNotIn(b"Effect classes:", result)

    @unittest.skipUnless(os.environ.get("VOX_OWN_VST3") and os.environ.get("VOX_OWN_VST3_SHA256"),
                         "requires a trusted first-party build receipt")
    def test_repair_with_own_factory(self):
        bundle = Path(os.environ["VOX_OWN_VST3"]).resolve(strict=True)
        self.assertEqual(bundle.name, "VoxGleam.vst3")
        image = Path("Contents/x86_64-linux/VoxGleam.so")
        binary = (bundle / image).read_bytes()
        self.assertEqual(hashlib.sha256(binary).hexdigest(), os.environ["VOX_OWN_VST3_SHA256"])
        with self.terminal(self.module) as (read, enter, finish):
            read(b"Type SCAN")
            enter(b"SCAN")
            read(b"Type RETRY 1 ")
            (self.module / image).parent.mkdir(parents=True)
            with (self.module / image).open("xb") as stream:
                stream.write(binary)
            enter(b"RETRY 1")
            result = finish(0)
            self.assertEqual(result.count(b"Quarantined"), 1)
            self.assertIn(b"Effect classes: 1", result)
            self.assertIn(b'ABCDEF019182FAEB56674C6D56673031  "VoxGleam"', result)
            self.assertEqual((self.module / image).read_bytes(), binary)


if __name__ == "__main__":
    unittest.main()
