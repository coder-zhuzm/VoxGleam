"""Test the packaged VST3 via Pedalboard, not a Python recreation of its DSP."""
from pathlib import Path
import sys
import numpy as np
from pedalboard import load_plugin


def require(condition, description):
    if not condition:
        raise RuntimeError(description)


def run(bundle):
    instance = load_plugin(str(bundle.resolve(strict=True)))
    other = load_plugin(str(bundle.resolve()))
    require(instance.name == 'VoxGleam' and instance.is_effect, 'wrong plugin')
    require(instance.reported_latency_samples == 0, 'reported latency')
    require(not instance.test_eq_3_db_at_2_8_khz, 'test EQ must be off by default')
    original = instance.raw_state
    instance.test_eq_3_db_at_2_8_khz = True
    changed = instance.raw_state
    require(original != changed and not other.test_eq_3_db_at_2_8_khz, 'instance leak')
    other.raw_state = changed
    instance.raw_state = original
    require(other.test_eq_3_db_at_2_8_khz and not instance.test_eq_3_db_at_2_8_khz,
            'state did not transfer to separate plugin instance')
    cases = 0
    values = []
    for rate in (44100, 48000, 96000):
        # Non-aligned final block. Left only, then right only, detects crossfeed.
        tone = (.08 * np.sin(2*np.pi*2800*np.arange(rate//4 + 13)/rate)).astype('float32')
        for channels, source in ((1, 0), (2, 0), (2, 1)):
            x = np.zeros((channels, len(tone)), dtype='float32')
            x[source] = tone
            for block in (32, 64, 128, 256, 512, 1024):
                dry = instance.process(x.copy(), rate, buffer_size=block)
                wet = other.process(x.copy(), rate, buffer_size=block)
                require(np.array_equal(dry, x), 'default must be bit-exact')
                require(wet.shape == x.shape and np.all(np.isfinite(wet)), 'bad output')
                if channels == 2:
                    require(not np.any(wet[1-source]), 'channel leak')
                # Measure after any filter startup and parameter smoothing.
                tail = slice(len(tone)//2, None)
                gain = 20*np.log10(np.linalg.norm(wet[source, tail])/np.linalg.norm(tone[tail]))
                require(abs(gain - 3) < .02, f'{gain} dB at {rate}/{channels}/{block}')
                values.append(gain)
                cases += 1

    # Continuous stream, no per-call reset. Check finite output under rapid automation
    # and exact dry restoration after the final transition.
    rng = np.random.default_rng(8501)
    x = rng.uniform(-.1,.1,(2,137)).astype('float32')
    for n in range(100):
        instance.test_eq_3_db_at_2_8_khz = bool(n % 2)
        y = instance.process(x.copy(), 48000, buffer_size=64, reset=False)
        require(np.all(np.isfinite(y)) and np.max(np.abs(y)) < .5, 'unsafe automated output')
    instance.test_eq_3_db_at_2_8_khz = False
    end = np.tile(x, (1, 100))
    out = instance.process(end.copy(), 48000, buffer_size=128, reset=False)
    require(np.array_equal(out[:, -1024:], end[:, -1024:]), 'failed to return to dry')
    print(f'PASS: VST3 {instance.name} {instance.version}, {cases} cases, mono + L/R, '
          f'EQ gain {min(values):.5f}..{max(values):.5f} dB, 0 reported samples, '
          'exact dry, state transfer, two instances, 100 toggles')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('host_smoke.py /path/to/VoxGleam.vst3')
    run(Path(sys.argv[1]))
