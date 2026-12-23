#!/usr/bin/env python3
"""Build/start experimental XLXD in a temp dir on loopback only; no installer."""
import argparse, contextlib, hashlib, pathlib, re, shutil, socket, struct, subprocess, tempfile, time
p=argparse.ArgumentParser()
p.add_argument("--mbe-include",required=True,type=pathlib.Path)
p.add_argument("--mbe-generated-include",required=True,type=pathlib.Path)
p.add_argument("--mbe-library",required=True,type=pathlib.Path)
args=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[1]
def route_test(ports):
    def cs(name): return name.encode().ljust(8,b" ")
    def client(port):
        s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
        s.bind(("127.0.0.1",0))
        s.connect(("127.0.0.1",port))
        s.settimeout(2)
        return s
    def ds_link(s,call,module):
        s.send(cs(call)+b"B"+module.encode()+b"\0")
        assert s.recv(100).endswith(b"ACK\0"), "DExtra link rejected"
    def dm_link(s,ident,module):
        r=ident.to_bytes(4,"big")
        s.send(b"RPTL"+r)
        reply=s.recv(100)
        assert reply.startswith(b"RPTACK") and len(reply)==10
        s.send(b"RPTK"+r+hashlib.sha256(reply[6:]+b"local-test").digest())
        assert s.recv(100)==b"RPTACK"
        s.send(dm_packet(ident,4001+ord(module)-65,0xE1,30))
    def dm_packet(ident,dst,flags,sid,seq=0):
        payload=bytearray(33)
        if flags&0x30==0x20:
            payload[13:20]=bytes.fromhex("0dff57d75df5d0")
        else:
            # A repeatable non-speech AMBE+2 test pattern, three 9-byte frames.
            voice=bytes.fromhex("b9e881526173002a6b")*3
            payload[:14]=voice[:14]
            payload[13]&=0xf0
            payload[19:]=voice[13:]
            payload[19]&=0x0f
        return (b"DMRD"+bytes([seq])+ident.to_bytes(3,"big")+dst.to_bytes(3,"big")+
                ident.to_bytes(4,"big")+bytes([flags])+struct.pack("<I",sid)+payload+b"\0\0")
    def ds_packet(module,sid,n=None,end=False):
        prefix=b"DSVT"+bytes([0x10 if n is None else 0x20])+bytes.fromhex("00000020000102")+struct.pack("<H",sid)
        if n is None:
            data=b"\0"*3+cs("XRF999 "+module)+cs("N0TST  B")+cs("CQCQCQ")+cs("N0TST")+b"TEST"
            crc=0xffff
            for x in data:
                crc^=x
                for _ in range(8): crc=(crc>>1)^ (0x8408 if crc&1 else 0)
            return prefix+b"\x80"+data+struct.pack("<H",crc^0xffff)
        return prefix+bytes([n%21 | (0x40 if end else 0)])+bytes.fromhex("9e8d3288261a3f61e8704f93")
    def collect(s,tag,sid):
        result=[]
        deadline=time.monotonic()+0.45
        while time.monotonic()<deadline:
            s.settimeout(max(0.001,deadline-time.monotonic()))
            try: b=s.recv(1024)
            except socket.timeout: break
            if b.startswith(tag) and int.from_bytes(b[12:14] if tag==b"DSVT" else b[16:20],"little")==sid:
                result.append(b)
        s.settimeout(2)
        return result
    def no_leak(sockets,tag,sid):
        for s in sockets:
            s.setblocking(False)
            try:
                while True:
                    b=s.recv(1024)
                    assert not (b.startswith(tag) and int.from_bytes(
                        b[12:14] if tag==b"DSVT" else b[16:20],"little")==sid), "cross-module leak"
            except BlockingIOError:
                pass
            finally:
                s.settimeout(2)
    with contextlib.ExitStack() as stack:
        stations=[]
        for i in range(26):
            module=chr(65+i)
            ds=stack.enter_context(client(ports["DEXTRA"]))
            dm=stack.enter_context(client(ports["DMRMMDVM"]))
            ident=1234600+i
            ds_link(ds,"N0T"+module,module)
            dm_link(dm,ident,module)
            stations.append((module,ds,dm,ident,100+10*i))
        time.sleep(.10)
        for module,ds,dm,ident,base in stations:
            # Refresh listeners throughout the ~35 s run (DExtra times out at 30 s).
            if (ord(module)-65)%5==0:
                for m,d,r,identity,_ in stations:
                    d.send(cs("N0T"+m)+b"\0")
                    r.send(b"RPTPING"+identity.to_bytes(4,"big"))
                time.sleep(.10)
            ds.send(ds_packet(module,base))
            for n in (0,2,3,4,5,6,7,7,8):
                ds.send(ds_packet(module,base,n)); time.sleep(.02)
            ds.send(ds_packet(module,base,9,end=True))
            packets=collect(dm,b"DMRD",base)
            flags=[b[15] for b in packets]
            assert flags==[0xa1,0x81,0x82,0xa2], (module,"D-Star to DMR",flags)
            no_leak((m for _,_,m,_,_ in stations if m is not dm),b"DMRD",base)
            # DMR burst 1 is absent and burst 2 is duplicated.
            sid=base+1
            dm.send(dm_packet(ident,9,0xa1,sid))
            for burst in (0,2,2,3):
                dm.send(dm_packet(ident,9,0x90 if burst==0 else 0x80|burst,sid,burst+1))
                time.sleep(.06)
            dm.send(dm_packet(ident,9,0xa2,sid))
            packets=collect(ds,b"DSVT",sid)
            headers=[b for b in packets if len(b)==56]
            voice=[b[14] for b in packets if len(b)==27 and not b[14]&0x40]
            ends=[b for b in packets if len(b)==27 and b[14]&0x40]
            assert headers and len(ends)==1 and voice==[0,1,2,6,7,8,9,10,11], (module,"DMR to D-Star",len(headers),voice,len(ends))
            no_leak((d for _,d,_,_,_ in stations if d is not ds),b"DSVT",sid)
            print(f"Module {module}: live UDP both directions, incomplete burst dropped, DMR gap/duplicates preserved, no leakage to other module.")

with tempfile.TemporaryDirectory(prefix="xlxd-software-smoke-") as td:
    work=pathlib.Path(td)
    shutil.copytree(root/"xlxd/src",work/"src",ignore=shutil.ignore_patterns("*.o","xlxd","xlxd-software",".software-obj*"))
    shutil.copytree(root/"xlxd/config",work/"config")
    # Local, fictional station directory; never contact external services.
    (work/"config/dmrid.dat").write_text("1234501;N0TST;\n"+"".join(
        f"{1234600+i};N0L{chr(65+i)};\n" for i in range(26)))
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
            route_test(ports)
        except BaseException:
            print((work/"run.log").read_text())
            raise
        finally:
            proc.terminate()
            proc.wait(timeout=10)
