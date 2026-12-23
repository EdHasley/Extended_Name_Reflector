#!/usr/bin/env python3
"""Build/start experimental XLXD in a temp dir on loopback only; no installer."""
import argparse, pathlib, re, shutil, socket, subprocess, tempfile, time
p=argparse.ArgumentParser()
p.add_argument("--mbe-include",required=True,type=pathlib.Path)
p.add_argument("--mbe-generated-include",required=True,type=pathlib.Path)
p.add_argument("--mbe-library",required=True,type=pathlib.Path)
args=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="xlxd-software-smoke-") as td:
    work=pathlib.Path(td)
    shutil.copytree(root/"xlxd/src",work/"src",ignore=shutil.ignore_patterns("*.o","xlxd","xlxd-software",".software-obj*"))
    shutil.copytree(root/"xlxd/config",work/"config")
    header=work/"src/main.h"
    original=header.read_text().replace("#define RUN_AS_DAEMON","// RUN_AS_DAEMON disabled for smoke")
    original=original.replace("/xlxd/",str(work/"config")+"/").replace("/var/log/",str(work)+"/")
    for key in ("DMRIDDB_USE_RLX_SERVER","YSFNODEDB_USE_RLX_SERVER"):
        original=re.sub(r"(#define\s+"+key+r"\s+)1",r"\g<1>0",original)
    enabled={"DEXTRA","DMRMMDVM"}
    original=re.sub(r"(#define\s+ENABLE_(\w+)\s+)[01]",lambda m:m[1]+("1" if m[2] in enabled else "0"),original)
    ports={"DEXTRA":34401,"DMRMMDVM":34404,"TRANSCODER":34415}
    for name,port in ports.items():
        original=re.sub(r"(#define\s+"+name+r"_PORT\s+)\d+",lambda m:m[1]+str(port),original)
    header.write_text(original)
    with (work/"build.log").open("w") as log:
        subprocess.run(["make","-f","makefile.software","-j4","MODULES=26",
                        f"MBE_INCLUDE={args.mbe_include.resolve()}",f"MBE_GENERATED_INCLUDE={args.mbe_generated_include.resolve()}",
                        f"MBE_LIBRARY={args.mbe_library.resolve()}"],cwd=work/"src",stdout=log,stderr=log,check=True)
    def available(port):
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
            try: s.bind(("127.0.0.1",port)); return True
            except OSError as e:
                if e.errno!=98: raise
                return False
    assert all(available(port) for port in ports.values()), "test ports already in use"
    with (work/"run.log").open("w") as log:
        proc=subprocess.Popen([str(work/"src/xlxd-software"),"XLX999","127.0.0.1","127.0.0.1"],stdout=log,stderr=log)
        try:
            expected={ports["DEXTRA"],ports["DMRMMDVM"]}
            for _ in range(100):
                if proc.poll() is not None: raise RuntimeError((work/"run.log").read_text())
                if all(not available(port) for port in expected): break
                time.sleep(.1)
            assert all(not available(port) for port in expected)
            assert available(ports["TRANSCODER"]), "software mode opened the AMBED controller port"
            assert "Experimental local software AMBE backend enabled" in (work/"run.log").read_text()
            print("26-module software build: loopback protocol listeners",sorted(expected),
                  "verified; AMBED controller port",ports["TRANSCODER"],"remained unbound.")
        finally:
            proc.terminate()
            proc.wait(timeout=10)
