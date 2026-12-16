import json, math, pathlib, struct, subprocess, sys, tempfile
exe = pathlib.Path(sys.argv[1]).resolve()
def wav(fmt, bits, rate, samples, ch=1):
    step=bits//8
    if fmt==3:
        raw=struct.pack('<'+'f'*len(samples), *samples)
    else:
        full_scale=1<<(bits-1)
        raw=b''.join(max(-full_scale,min(full_scale-1,round(x*full_scale))).to_bytes(step,'little',signed=True) for x in samples)
    s=b'WAVEfmt '+struct.pack('<IHHIIHH',16,fmt,ch,rate,rate*step*ch,step*ch,bits)+b'data'+struct.pack('<I',len(raw))+raw
    if len(raw)%2: s+=b'\0'
    return b'RIFF'+struct.pack('<I',len(s))+s
def read(p):
    b=p.read_bytes()
    assert b[:4]==b'RIFF'
    where=b.index(b'data')+4
    n=struct.unpack_from('<I',b,where)[0]
    assert where+4+n==len(b)
    return struct.unpack_from('<'+'f'*(n//4),b,where+4)
with tempfile.TemporaryDirectory() as temp:
    root=pathlib.Path(temp)
    def run(i, o, expected=0):
        r=subprocess.run([exe,'--input',i,'--out',o],capture_output=True)
        assert r.returncode==expected,(r.returncode,r.stderr)
    for rate in (44100,48000):
      for fmt,bits in [(1,16),(1,24),(3,32)]:
        input=root/f'{rate}-{bits}.wav'
        raw=wav(fmt,bits,rate,[.15*math.sin(n*math.tau*2800/rate) for n in range(rate)])
        input.write_bytes(raw)
        output=root/f'out-{rate}-{bits}'
        run(input,output)
        dry,eq=read(output/'dry.wav'),read(output/'eq.wav')
        step=bits//8
        source=[struct.unpack_from('<f',raw,44+i*step)[0] if fmt==3 else int.from_bytes(raw[44+i*step:44+(i+1)*step],'little',signed=True)/(1<<(bits-1)) for i in range(rate)]
        assert len(eq)==len(dry)==rate
        assert max(abs(x-y) for x,y in zip(dry,source))<=1e-6
        rms=lambda v: math.sqrt(sum(x*x for x in v[len(v)//2:])/(len(v)//2))
        gain=20*math.log10(rms(eq)/rms(dry)); assert abs(gain-3)<.03
        report=json.loads((output/'report.json').read_text())
        assert report['schemaVersion']==1 and report['input']['sampleRateHz']==rate
        assert report['input']['sampleCount']==rate and len(report['candidates'])==1
        assert set(x.name for x in output.iterdir())=={'dry.wav','eq.wav','report.json'}
        replay=root/f'replay-{rate}-{bits}'; run(input,replay)
        assert all(x.read_bytes()==(replay/x.name).read_bytes() for x in output.iterdir())
        snapshot=(output/'report.json').read_bytes(); run(input,output,2)
        assert input.read_bytes()==raw and (output/'report.json').read_bytes()==snapshot
    invalid=[wav(1,16,48000,[.1,.2,.3,.4],2),wav(1,16,96000,[.1,.2]),
         wav(3,32,48000,[float('nan')]),wav(1,16,48000,[.1,.2])[:-1],b'not a WAV']
    for k,data in enumerate(invalid):
        p=root/f'bad-{k}.wav'; o=root/f'bad-out-{k}';p.write_bytes(data)
        run(p,o,2);assert p.read_bytes()==data and not o.exists()
print('PASS: 6 rate/format paths; gain, identity, repeatability, no-overwrite; 5 invalid WAV paths')
