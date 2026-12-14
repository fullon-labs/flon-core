"""Run with python3 tests/qsa_wallet_e2e.py BUILD_DIR. Never connects to an existing chain."""
import base64
import contextlib
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
import argparse
import hashlib
import http.client


def port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def wait(check, process):
    for _ in range(240):
        if process.poll() is not None:
            raise RuntimeError("local daemon exited")
        try:
            if check():
                return
        except OSError:
            pass
        time.sleep(0.25)
    raise TimeoutError("local daemon did not reach expected state")


@contextlib.contextmanager
def daemon(args, log):
    with open(log, "ab") as out:
        proc = subprocess.Popen(args, stdout=out, stderr=out)
        try:
            yield proc
        finally:
            if proc.poll() is None:
                proc.terminate()
            try:
                proc.wait(timeout=15)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def run(build, root, fast=False, msig=None, old_msig=None, cdt=None, rwid=None):
    cli, node, wallet = [build / "programs" / d / n for d, n in
                         [("client", "fucli"), ("node", "funod"), ("wallet", "fuwal")]]
    bios = Path(__file__).resolve().parents[1] / "libraries/testing/contracts/sys.bios"
    boot = bios.parent/"sys.boot"
    dao = rwid/"rwid.dao" if rwid else root
    if not rwid:
        subprocess.run([cdt or "cdt-cpp","-abigen","-contract","rwid.dao","-o",root/"rwid.dao.wasm",
                        Path(__file__).resolve().parent/"contracts/qsa_rwid_registry.cpp"],check=True,cwd=root)
    pin=hashlib.sha256((dao/"rwid.dao.wasm").read_bytes()).hexdigest()
    if not fast:
        # The checked-in bootstrap fixture predates setpriv. Compile the source
        # into the private test directory instead of changing the shipped WASM.
        subprocess.run([cdt or "cdt-cpp","-abigen","-contract","sys.boot","-o",root/"sys.boot.wasm",
                        boot/"sys.boot.cpp"],check=True,stdout=subprocess.DEVNULL,cwd=root)
        boot = root
    address = f"127.0.0.1:{port()}"
    url = "http://" + address
    sock = root / "w.sock"
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def rpc(method, args=None):
        req = urllib.request.Request(url + "/v1/" + method, json.dumps(args or {}).encode(),
                                     {"Content-Type": "application/json"})
        try:
            return json.load(opener.open(req, timeout=4))
        except urllib.error.HTTPError as error:
            raise RuntimeError(method + ": " + error.read().decode()[:1600]) from error

    def command(*args, fail=False, stdin=None):
        result = subprocess.run([cli, "--no-auto-wallet", "-u", url, "--wallet-url", "unix://" + str(sock),
                                 *args], input=stdin, text=True, capture_output=True, timeout=30)
        if fail:
            assert result.returncode, "unexpectedly accepted: " + args[0]
        elif result.returncode:
            raise RuntimeError(args[0] + ": " + result.stderr[-1600:])
        return result.stdout

    private, public = [s.split(": ")[1] for s in command("create", "key", "--to-console").splitlines()]
    genesis = root / "genesis.json"
    genesis.write_text(json.dumps({"initial_key": public}))
    cfg = root / "cfg"
    cfg.mkdir()
    # Keep even the disposable producer key off argv.
    (cfg / "config.ini").write_text(f"signature-provider = {public}=KEY:{private}\n")
    node_args = [node, "--config-dir", cfg, "--data-dir", root / "node", "--http-server-address", address,
                 "--p2p-listen-endpoint", f"127.0.0.1:{port()}", "--producer-name", "flon",
                 "--enable-stale-production", "--plugin", "eosio::producer_api_plugin",
                 "--plugin", "eosio::chain_api_plugin", "--chain-state-db-size-mb", "128",
                 "--chain-state-db-guard-size-mb", "4", "--resource-monitor-not-shutdown-on-threshold-exceeded"]
    node_args += ["--qsa-rwid-dao","rwid.dao","--qsa-rwid-code-hash",pin]
    wallet_args = [wallet, "--config-dir", root/"wallet", "--data-dir", root/"wallet", "--unix-socket-path", sock,
                   "--qsa-rwid-node",url]
    feature = "QUANTUM_SAFE_AUTHORIZATION_V1"
    level = "flon@active"
    with daemon(wallet_args, root/"wallet.log") as w:
        wait(sock.exists, w)
        password = json.loads(command("wallet", "create", "--to-console").splitlines()[-1])
        command("wallet", "import", "--private-key", stdin=private+"\n")

        def key():
            return json.loads(command("wallet", "create_key", "ML-DSA-65").split(": ")[-1])

        k1, k2, k3 = key(), key(), key()
        assert all(len(base64.b64decode(k, validate=True)) == 1952 for k in [k1,k2,k3])
        with daemon(node_args + ["--genesis-json", genesis], root/"node.log") as n:
            wait(lambda: rpc("chain/get_info")["head_block_num"] > 1, n)
            command("quantum", "bind", level, k1, fail=True)
    # Restart fuwal to prove on-disk recovery; never unlock the user's wallet.
    path = cfg/"protocol_features"/f"BUILTIN-{feature}.json"
    feature_def = json.loads(path.read_text())
    feature_def["subjective_restrictions"]["enabled"] = True
    assert feature_def["subjective_restrictions"]["preactivation_required"]
    if fast:
        feature_def["subjective_restrictions"]["preactivation_required"] = False
    path.write_text(json.dumps(feature_def))
    with daemon(wallet_args, root/"wallet.log") as w, daemon(node_args, root/"node.log") as n:
        wait(sock.exists, w)
        command("wallet", "open")
        command("wallet", "unlock", "--password", stdin=password+"\n")
        wait(lambda: rpc("chain/get_info"), n)
        features = rpc("producer/get_supported_protocol_features")
        by_name = {f["specification"][0]["value"]: f["feature_digest"] for f in features}
        for codename in ["PREACTIVATE_FEATURE", feature]:
            digest = by_name[codename]
            if codename == feature and not fast:
                try:
                    rpc("producer/schedule_protocol_feature_activations", {"protocol_features_to_activate":[digest]})
                except RuntimeError as err:
                    assert "preactivat" in str(err).lower()
                else:
                    raise AssertionError("producer accepted feature without required preactivation")
                command("set","contract","flon",str(boot),"sys.boot.wasm","sys.boot.abi")
                command("push","action","flon","activate",json.dumps([digest]),"-p","flon@active","-t","false")
            else:
                rpc("producer/schedule_protocol_feature_activations", {"protocol_features_to_activate":[digest]})
            wait(lambda: any(f["feature_digest"] == digest for f in
                             rpc("chain/get_activated_protocol_features")["activated_protocol_features"]), n)
            height = rpc("chain/get_info")["head_block_num"]
            wait(lambda: rpc("chain/get_info")["head_block_num"] > height, n)

        def state(perm):
            entries = rpc("chain/get_account", {"account_name":"flon"})["permissions"]
            return next(p for p in entries if p["perm_name"] == perm)["quantum_authorization"]

        def submit(*args):
            result = json.loads(command("quantum", *args))
            block = result["processed"]["block_num"]
            wait(lambda: rpc("chain/get_info")["head_block_num"] >= block, n)
            committed = rpc("chain/get_block", {"block_num_or_id":str(block)})
            assert any(r["status"] == "executed" and r["trx"]["id"] == result["transaction_id"]
                       for r in committed["transactions"])

        # Native setabi installs the ABI for the ordinary test action.
        command("set", "abi", "flon", str(bios/"sys.bios.abi"))
        command("create", "account", "flon", "strictacct", public)
        def preflight(account, perm="active"):
            return rpc("chain/qsa_rwid_preflight",{"actor":account,"permission":perm})["decision"]
        def push(code, act, args, auth, fail=False):
            return command("push","action",code,act,json.dumps(args),"-p",auth,"-t","false",fail=fail)
        assert preflight("strictacct")=="registry_unverified"
        command("quantum","bind","strictacct@active",k1,fail=True)
        for a in ("rwid.dao","rwid.owner"):
            command("create","account","flon",a,public)
        command("set","contract","rwid.dao",str(dao),"rwid.dao.wasm","rwid.dao.abi")
        assert preflight("strictacct")=="registry_uninitialized"
        push("rwid.dao","init",[70,"rwid.owner"],"rwid.dao")
        assert preflight("strictacct")=="clear"
        if rwid:
            target="recoveracct"
            command("create","account","flon",target,public)
            direct={"threshold":1,"keys":[{"key":public,"weight":1}],"accounts":[],"waits":[]}
            command("set","account","permission",target,"orders",json.dumps(direct),"active","-p",target+"@active")
            command("create","account","flon","rwid.admin",public)
            command("set","contract","rwid.owner",str(rwid/"rwid.owner"),"rwid.owner.wasm","rwid.owner.abi")
            push("rwid.owner","init",["rwid.dao","0.0000 FLON"],"rwid.owner")
            for a in ("rwid.dao","rwid.owner"):
                command("set","account","permission",a,"active","--add-code","-p",a+"@owner")
            # Existing in-flight migration: enroll recovery after the initially clear bind.
            unsigned=json.loads(command("quantum","bind",target+"@active",k1,"--policy","reuse","-d"))
            unsigned["signatures"]=[]
            submit("bind",target+"@active",k1,"--policy","reuse")
            push("rwid.dao","addauditconf",["strictacct","mail",
                 ["0.0000 FLON","test","","",1,True,True,"running"]],"rwid.dao")
            push("rwid.dao","addregauth",[target,"strictacct"],target)
            push("rwid.dao","checkauth",["strictacct",target],"strictacct")
            assert preflight(target)=="recovery_dependency"
            push("rwid.dao","refreshactive",["rwid.admin",[[target,public]]],"rwid.admin")
            # RWID may now issue updateauth via the delegated owner.
            owner={"threshold":1,"keys":[],"accounts":[{"permission":{"actor":"rwid.owner","permission":"active"},"weight":1}],"waits":[]}
            command("set","account","permission",target,"owner",json.dumps(owner),"-p",target+"@owner")
            priv2,pub2=[s.split(": ")[1] for s in command("create","key","--to-console").splitlines()]
            push("rwid.dao","createorder",[1,"strictacct",target,False,0,["public_key",pub2]],"strictacct")
            assert preflight(target)=="pending_recovery"
            assert preflight(target,"orders")=="clear"
            push("rwid.dao","setscore",["strictacct",target,1,1],"strictacct",fail=True)
            assert preflight(target)=="pending_recovery"
            submit("cancel",target+"@active")
            command("quantum","bind",target+"@active",k1,fail=True)
            # A caller bypassing fucli still cannot obtain a transaction signature.
            class WalletHTTP(http.client.HTTPConnection):
                def connect(self):
                    self.sock=socket.socket(socket.AF_UNIX)
                    self.sock.settimeout(4)
                    self.sock.connect(str(sock))
            c=WalletHTTP("localhost")
            try:
                c.request("POST","/v1/wallet/sign_transaction",
                          json.dumps([unsigned,[public],rpc("chain/get_info")["chain_id"]]))
                response=c.getresponse()
                assert response.status>=400 and b"pending_recovery" in response.read()
            finally:
                c.close()
            push("rwid.dao","setscore",["strictacct",target,1,1],"strictacct")
            rows=rpc("chain/get_table_rows",{"code":"rwid.dao","scope":"rwid.dao","table":"recorders","json":True})["rows"]
            assert rows[0]["status"]=="finished"
            perms=rpc("chain/get_account",{"account_name":target})["permissions"]
            assert pub2 in [k["key"] for p in perms if p["perm_name"]=="active" for k in p["required_auth"]["keys"]]
            command("wallet","import","--private-key",stdin=priv2+"\n")
            recovered=json.loads(command("push","action","flon","linkauth",json.dumps([target,"flon","reqauth","orders"]),
                                         "-p",target+"@active","-d","-j","--skip-sign"))
            signed=json.loads(command("sign",json.dumps(recovered),"--public-key",pub2))
            command("push","transaction",json.dumps(signed),"--skip-sign","-t","false")
            assert preflight(target)=="recovery_dependency"
        unknown=base64.b64encode(os.urandom(1952)).decode()
        command("quantum","bind",level,unknown,fail=True)
        voter={"actor":"flon","permission":"active"}
        proposer={"actor":"strictacct","permission":"active"}
        approval=json.dumps(["strictacct","cutover",voter])
        def msig_push(action, args, auth):
            return command("push","action","flon.msig",action,json.dumps(args),"-p",auth,"-t","false")
        if msig:
            command("create","account","flon","flon.msig",public)
            command("set","contract","flon.msig",str(old_msig or msig),"flon.msig.wasm","flon.msig.abi")
            # Keep boot code while using bios ABI. Only this test chain grants privilege.
            command("push","action","flon","setpriv",'["flon.msig",1]',"-p",level,"-t","false")
            inner = json.loads(command("push","action","flon","reqauth",'["flon"]',
                                       "-p",level,"-p","strictacct@active","-x","600","-d","-j","--skip-sign"))
            command("multisig","propose_trx","cutover",json.dumps([voter,proposer]),json.dumps(inner),"strictacct","-t","false")
            msig_push("approve",["strictacct","cutover",voter],level)
            msig_push("approve",["strictacct","cutover",proposer],"strictacct@active")
            inner["delay_sec"]=6
            command("multisig","propose_trx","delayed",json.dumps([voter,proposer]),json.dumps(inner),"strictacct","-t","false")
            msig_push("approve",["strictacct","delayed",voter],level)
            msig_push("approve",["strictacct","delayed",proposer],"strictacct@active")
        submit("bind", level, k1, "--policy", "reuse")
        assert state("active")["mode"] == "transition"
        pending_cancel=json.loads(command("quantum","cancel",level,"-d"))
        dual = json.loads(command("quantum", "finalize", level, "-d"))
        assert [s.split("_")[1] for s in dual["signatures"]] == ["K1","MLDSA65"]
        def rejected(tx):
            command("push", "transaction", json.dumps(tx), "--skip-sign", "--return-failure-trace", "false", fail=True)
        for signature in dual["signatures"]:
            rejected(dict(dual, signatures=[signature]))
        assert state("active")["mode"] == "transition"
        submit("finalize", level)
        command("quantum","cancel",level,fail=True)
        rejected(pending_cancel)
        assert state("active")["mode"] == "quantum_only"
        assert int(state("active")["approval_generation"]) == 1
        if msig:
            command("push","action","flon.msig","exec",'["strictacct","cutover","strictacct"]',
                    "-p","strictacct@active","-t","false",fail=True)
            if old_msig:
                command("set","contract","flon.msig",str(msig),"flon.msig.wasm","flon.msig.abi","-t","false")
                command("push","action","flon.msig","exec",'["strictacct","cutover","strictacct"]',
                        "-p","strictacct@active","-t","false",fail=True)
            submit("action",level,"flon.msig","approve",approval)
            old_start=rpc("chain/get_info")["head_block_num"]
            wait(lambda: rpc("chain/get_info")["head_block_num"] >= old_start+14,n)
            submit("action",level,"flon.msig","approve",json.dumps(["strictacct","delayed",voter]))
            command("push","action","flon.msig","exec",'["strictacct","delayed","strictacct"]',
                    "-p","strictacct@active","-t","false",fail=True)
        action = ["action", level, "flon", "reqauth", '{"from":"flon"}']
        ordinary = json.loads(command("quantum", *action, "-d"))
        assert [s.split("_")[1] for s in ordinary["signatures"]] == ["MLDSA65"]
        ext = bytes.fromhex(ordinary["transaction_extensions"][0][1])
        assert len(ext) < 64 and base64.b64decode(k1) not in ext
        submit(*action)
        command("quantum",*action,"--next-key",unknown,fail=True)
        stale = json.loads(command("quantum", *action, "-d"))
        submit(*action, "--next-key", k2)
        assert state("active")["current_public_key"] == k2 and int(state("active")["epoch"]) == 1
        if msig:
            msig_push("exec",["strictacct","cutover","strictacct"],"strictacct@active")
            new_start=rpc("chain/get_info")["head_block_num"]
            wait(lambda: rpc("chain/get_info")["head_block_num"] >= new_start+14,n)
            msig_push("exec",["strictacct","delayed","strictacct"],"strictacct@active")
            assert not rpc("chain/get_table_rows",{"code":"flon.msig","scope":"strictacct","table":"proposal","json":True})["rows"]
        rejected(stale)
        submit(*action)
        # Independent permission with mandatory rotation, including during cutover.
        owner = "strictacct@active"
        submit("bind", owner, k1)
        command("quantum", "finalize", owner, fail=True)
        submit("finalize", owner, "--next-key", k2)
        strict = ["action", owner, "flon", "reqauth", '{"from":"strictacct"}']
        command("quantum", *strict, fail=True)
        submit(*strict, "--next-key", k3)
        strict_perms = rpc("chain/get_account", {"account_name":"strictacct"})["permissions"]
        assert next(p for p in strict_perms if p["perm_name"] == "active")["quantum_authorization"]["current_public_key"] == k3
        assert state("active")["current_public_key"] == k2


if __name__ == "__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("build",type=Path)
    parser.add_argument("--fast",action="store_true",help="skip contract-driven protocol preactivation")
    parser.add_argument("--msig",type=Path,help="directory with rebuilt flon.msig.wasm and ABI")
    parser.add_argument("--old-msig",type=Path,help="also exercise in-place upgrade of pre-cutover approvals")
    parser.add_argument("--cdt",help="path to cdt-cpp for the bootstrap contract fixture")
    parser.add_argument("--rwid",type=Path,help="artifact root containing real rwid.dao and rwid.owner directories")
    args=parser.parse_args()
    assert not (args.fast and args.msig)
    assert not args.old_msig or args.msig
    os.umask(0o077)
    with tempfile.TemporaryDirectory(prefix="flon-qs-", dir="/tmp") as tmp:
        try:
            run(args.build.resolve(), Path(tmp),args.fast,args.msig,args.old_msig,args.cdt,args.rwid.resolve() if args.rwid else None)
        except Exception:
            # Only diagnostics from the node, never wallet RPC payloads.
            path = Path(tmp)/"node.log"
            if path.exists():
                lines = path.read_text(errors="replace").splitlines()
                for line in lines[-30:]:
                    if not any(s in line for s in ["KEY:", "PVT_", "signature-provider"]):
                        print(line[:400], file=sys.stderr)
            raise
    print("PASS: persisted wallet, dual migration, signature-only reuse, rotation, independent strict permission")
    if args.rwid:
        print("PASS: pending RWID order denied, transition cancelled, same order completed and restored key signed; finalized cancellation rejected")
