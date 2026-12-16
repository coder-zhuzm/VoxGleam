"""Create synthetic inputs, not recordings and not an audio-quality benchmark."""
import argparse
from pathlib import Path
import random
import runpy

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("output",type=Path,help="new directory; existing paths are refused")
parser.add_argument("--rate",type=int,choices=(44100,48000),default=48000)
args=parser.parse_args()
args.output.mkdir()
helpers=runpy.run_path(str(Path(__file__).resolve().parents[1]/"tests/offline_e2e.py"))
helpers["wav"](args.output/"take.wav",helpers["phrase"](args.rate),args.rate)
rng=random.Random(20)
helpers["wav"](args.output/"room.wav",(rng.uniform(-1,1)*.000974 for _ in range(2*args.rate)),args.rate)
print("Generated synthetic take.wav and room.wav in",args.output)
