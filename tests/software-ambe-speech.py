#!/usr/bin/env python3
"""Local generated-voice diagnostics. NOT a speech intelligibility certification."""
import argparse, json, pathlib, subprocess, tempfile
import numpy as np
from scipy import signal
p=argparse.ArgumentParser()
p.add_argument("probe",type=pathlib.Path)
p.add_argument("--output",type=pathlib.Path,required=True)
args=p.parse_args()
probe=args.probe.resolve()
args.output.mkdir(parents=True,exist_ok=True)
sentences=[("kal","the quick brown fox jumps over the lazy dog"),
           ("rms","good morning the weather is clear and the radio signal is strong"),
           ("slt","testing the reflector audio from one module to another")]
rows=[]
def rms(x): return float(np.sqrt(np.mean(x*x)))
for voice, phrase in sentences:
    inp=args.output/(voice+".raw")
    subprocess.run(["ffmpeg","-hide_banner","-loglevel","error","-f","lavfi","-i",f"flite=text={phrase}:voice={voice}","-ar","8000","-ac","1","-f","s16le","-y",str(inp)],check=True)
    x=np.fromfile(inp,dtype="<i2").astype(np.float64)
    for mode in ("dstar","dmr"):
        out=args.output/(voice+"-"+mode+".raw")
        with inp.open("rb") as src,out.open("wb") as dst:
            result=subprocess.run([str(probe),mode],stdin=src,stdout=dst,stderr=subprocess.PIPE,check=True,text=True)
        y=np.fromfile(out,dtype="<i2").astype(np.float64)
        assert len(x)==len(y) and rms(y)>0
        window=160; n=len(x)//window
        ex=np.sqrt(np.mean(x[:n*window].reshape(n,window)**2,axis=1))
        ey=np.sqrt(np.mean(y[:n*window].reshape(n,window)**2,axis=1))
        # Find coarse envelope delay within +/- 5 20ms frames; this is an
        # objective dynamics diagnostic only, not an intelligibility score.
        candidates=[]
        for lag in range(-5,6):
            a=ex[max(0,-lag):n-max(0,lag)]
            b=ey[max(0,lag):n-max(0,-lag)]
            if a.std()>0 and b.std()>0: candidates.append((float(np.corrcoef(a,b)[0,1]),lag))
        corr,lag=max(candidates)
        rows.append(dict(voice=voice,direction=mode,seconds=round(len(x)/8000,3),frames=result.stderr.strip(),input_rms=round(rms(x),2),output_rms=round(rms(y),2),clipped_samples=int(np.sum(np.abs(y)>=32767)),envelope_corr=round(corr,4),envelope_lag_ms=lag*20))
        subprocess.run(["ffmpeg","-hide_banner","-loglevel","error","-f","s16le","-ar","8000","-ac","1","-i",str(out),"-y",str(out.with_suffix(".wav"))],check=True)
report={"scope":"synthetic speech, acoustic diagnostics only; intelligibility unverified","utterances":rows}
(args.output/"results.json").write_text(json.dumps(report,indent=2)+"\n")
print(json.dumps(report,indent=2))
