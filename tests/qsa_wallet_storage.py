"""Local Unix-socket wallet storage regression. Optional --count 10000 runs the scale test."""
import argparse
import contextlib
import http.client
import json
import os
from pathlib import Path
import resource
import signal
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time


class UnixHTTP(http.client.HTTPConnection):
    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(10)
        self.sock.connect(self.host)


@contextlib.contextmanager
def wallet(binary, path, limit=None):
    # A killed process leaves a socket inode; isolate each service lifetime.
    sock = str(path/f"wallet-{time.monotonic_ns()}.sock")
    def restrict():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE,(limit,limit))
    with open(os.devnull,"wb") as out:
        p = subprocess.Popen([binary,"--config-dir",path,"--data-dir",path,"--unix-socket-path",sock],
                             stdout=out,stderr=out,preexec_fn=restrict if limit else None)
        try:
            for _ in range(100):
                if Path(sock).exists() and p.poll() is None: break
                time.sleep(.05)
            def rpc(method,args,fail=False):
                c=UnixHTTP(sock)
                try:
                    c.request("POST","/v1/wallet/"+method,json.dumps(args),{"Host":"localhost"})
                    r=c.getresponse()
                    data=r.read()
                    assert (r.status>=400)==fail,(method,r.status)
                    return None if fail else json.loads(data)
                finally:
                    c.close()
            yield rpc,p
        finally:
            if p.poll() is None:
                p.terminate()
            p.wait(timeout=15)


def run(binary,path,count):
    file=path/"test.wallet"
    with wallet(binary,path) as (rpc,_):
        password=rpc("create","test")
        rpc("create_key",["test","K1"])
    original=file.read_bytes()
    with wallet(binary,path,len(original)) as (rpc,_):
        rpc("open","test"); rpc("unlock",["test",password])
        rpc("create_key",["test","K1"],fail=True)
    assert file.read_bytes()==original
    # A short write during first-store migration must leave the JSON wallet intact.
    with wallet(binary,path,4096) as (rpc,_):
        rpc("open","test"); rpc("unlock",["test",password])
        rpc("create_key",["test","ML-DSA-65"],fail=True)
    assert file.read_bytes()==original
    with wallet(binary,path) as (rpc,p):
        rpc("open","test"); rpc("unlock",["test",password])
        first=rpc("create_key",["test","ML-DSA-65"])
        # A competing writer causes a real database commit failure, not a successful
        # create_key response without a durable seed.
        with sqlite3.connect(file) as db:
            db.execute("BEGIN EXCLUSIVE")
            rpc("create_key",["test","ML-DSA-65"],fail=True)
            db.rollback()
        assert rpc("prove_quantum_key",first)
        times=[]
        for i in range(1,count+1):
            start=time.monotonic()
            last=rpc("create_key",["test","ML-DSA-65"])
            times.append((time.monotonic()-start)*1000)
            if i in (1000,count):
                print(f"{i} inserts: {file.stat().st_size} bytes, p95 {sorted(times)[int(.95*(len(times)-1))]:.2f} ms",flush=True)
        p.kill(); p.wait()  # abrupt exit after an acknowledged commit
    # Kill a separate writer after dirty pages spill but before COMMIT.
    # This database is disposable; the real daemon must recover its hot journal.
    interrupted=subprocess.run([sys.executable,"-c", """
import os, signal, sqlite3, sys
db=sqlite3.connect(sys.argv[1])
db.execute('pragma cache_size=1')
db.execute('begin immediate')
db.execute('update seeds set payload=zeroblob(60)')
os.kill(os.getpid(),signal.SIGKILL)
""",str(file)])
    assert interrupted.returncode==-signal.SIGKILL
    with wallet(binary,path) as (rpc,_):
        rpc("open","test"); rpc("unlock",["test",password])
        assert rpc("prove_quantum_key",first) and rpc("prove_quantum_key",last)
        rpc("remove_key",["test",password,last])
        rpc("prove_quantum_key",last,fail=True)
        assert rpc("prove_quantum_key",first)
    with sqlite3.connect(file) as db:
        assert db.execute("pragma integrity_check").fetchone()==("ok",)
        assert db.execute("select count(*) from seeds").fetchone()==(count,)
    print("PASS: failed conversion preserved legacy file, abrupt restart, key proof and explicit retirement")


if __name__=="__main__":
    ap=argparse.ArgumentParser()
    ap.add_argument("binary",type=Path)
    ap.add_argument("--count",type=int,default=5)
    args=ap.parse_args()
    assert args.count>0
    os.umask(0o077)
    with tempfile.TemporaryDirectory(prefix="flon-qs-storage-",dir="/tmp") as tmp:
        run(args.binary.resolve(),Path(tmp),args.count)
