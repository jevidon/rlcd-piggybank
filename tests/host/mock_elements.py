"""Stand-in Elements Core (Liquid) JSON-RPC server for the host tests, answering in the shapes described in
docs/liquid-elements-rpc.md (section 2): getblockchaininfo, scantxoutset start/status, getblockhash and
getrawtransaction with a block hash. The coins come from the fixture make_liquid_fixture writes (real
transactions blinded to a public test wallet). Nothing here is a real node; the shapes are read from Elements
source, not observed.

POST /           JSON-RPC 1.0 with HTTP basic auth (user "piggy", password "liquid-secret")
Test controls (GET):
  /mock/reset                     defaults, all coins back, counters cleared
  /mock/set?k=v&...               ibd=1 (with verificationprogress 0.0682 unless vp= is given; vp=-1 leaves it out),
                                  chain=liquidtestnet, pruned=1, busy=N (the next N "start" calls say a scan is in progress,
                                  "status" says one runs for busy_polls polls), delay=ms (scantxoutset takes this
                                  long), naming=alt (valuecommitment/value instead of amountcommitment/amount),
                                  include=tag,tag (corrupt, big, pruned, later: coins left out by default)
  /mock/spend?name=receive5       that coin is spent: no longer in the UTXO set
  /mock/calls                     {method: count}, plus the scan objects received and any rule they broke
  /mock/clearcalls                zero those counts
Usage: mock_elements.py FIXTURE.json [port]"""
import base64
import hashlib
import json
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

fixture = json.load(open(sys.argv[1]))
port = int(sys.argv[2]) if len(sys.argv) > 2 else 18767
USER, PASSWORD = "piggy", "liquid-secret"
MASTER = "b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04"
TIP = 3001000
lock = threading.Lock()
state = {}


def reset():
    state.clear()
    state.update({"chain": "liquidv1", "vp": -2, "ibd": False, "pruned": False, "busy": 0, "busy_polls": 3, "running": 0, "delay": 0, "naming": "doc",
                  "include": set(), "spent": set(), "calls": {}, "scans": [], "violations": []})


reset()


def blockhash(h):
    return hashlib.sha256(b"liquid block %d" % h).hexdigest()


def amount_text(sats):
    return "%d.%08d" % (sats // 100000000, sats % 100000000)


def scan(objs):
    """The unspents a node would return for these scan objects, checking the device only sends what Elements parses."""
    chains = {}
    for o in objs:
        d = o.get("desc", "")
        for bad in ("ct(", "slip77", "<", MASTER, "#"):
            if bad in d:
                state["violations"].append("scan object contains %r: %s" % (bad, d))
        if d.startswith("el"):
            state["violations"].append("el... descriptors do not exist in Elements Core: " + d)
        if not (d.startswith("wpkh(") or d.startswith("sh(wpkh(")):
            state["violations"].append("not a plain wpkh/sh(wpkh) descriptor: " + d)
        r = o.get("range")
        if not (isinstance(r, list) and len(r) == 2 and r[0] == 0):
            state["violations"].append("range is not [0,end]: %r" % (r,))
        ch = 0 if "/0/*" in d else 1 if "/1/*" in d else None
        if ch is None:
            state["violations"].append("no /0/* or /1/* in " + d)
            continue
        chains[ch] = r[1]
        state["scans"].append(d + " " + json.dumps(r))
    out = []
    for c in fixture["coins"]:
        if c["name"] in state["spent"]:
            continue
        if c["tag"] and c["tag"] not in state["include"]:
            continue
        if c["chain"] not in chains or c["index"] > chains[c["chain"]]:
            continue
        u = {"txid": c["txid"], "vout": c["vout"], "scriptPubKey": c["script"],
             "desc": "wpkh([00000000/84'/1776'/0'/%d/%d]%s)#abcdefgh" % (c["chain"], c["index"], c["pub"])}
        alt = state["naming"] == "alt"
        if c["explicit"]:
            u["value" if alt else "amount"] = "__AMT__" + amount_text(c["value"])
            u["asset"] = c["asset"]
        else:
            u["valuecommitment" if alt else "amountcommitment"] = c["valuecommitment"]
            u["assetcommitment"] = c["assetcommitment"]
        u["height"] = c["height"]
        out.append(u)
    out.sort(key=lambda u: (bytes.fromhex(u["txid"])[::-1], u["vout"]))
    return out


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send(self, code, body, ctype="application/json"):
        if not isinstance(body, bytes):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def reply(self, rid, result=None, error=None, code=200):
        text = json.dumps({"result": result, "error": error, "id": rid})
        # amounts as Elements prints them: a JSON number with 8 decimals
        while '"__AMT__' in text:
            a = text.index('"__AMT__')
            b = text.index('"', a + 1)
            text = text[:a] + text[a + 8:b] + text[b + 1:]
        self.send(code, text)

    def err(self, rid, code, msg):
        http = 404 if code == -32601 else 500
        self.reply(rid, None, {"code": code, "message": msg}, http)

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        q = dict(urllib.parse.parse_qsl(u.query))
        with lock:
            if u.path == "/mock/reset":
                reset()
            elif u.path == "/mock/set":
                for k, v in q.items():
                    if k == "include":
                        state["include"] = set(x for x in v.split(",") if x)
                    elif k in ("naming", "chain"):
                        state[k] = v
                    elif k == "vp":
                        state["vp"] = float(v)
                    else:
                        state[k] = int(v)
                state["running"] = 0
            elif u.path == "/mock/clearcalls":
                state["calls"] = {}
                state["scans"] = []
            elif u.path == "/mock/spend":
                state["spent"].add(q["name"])
            elif u.path == "/mock/calls":
                return self.send(200, json.dumps({"calls": state["calls"], "scans": state["scans"], "violations": state["violations"]}))
        self.send(200, '{"ok":true}')

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(n)
        auth = self.headers.get("Authorization", "")
        good = "Basic " + base64.b64encode(("%s:%s" % (USER, PASSWORD)).encode()).decode()
        if auth != good:
            return self.send(401, b"", "text/html")
        try:
            req = json.loads(body)
        except ValueError:
            return self.reply(None, None, {"code": -32700, "message": "Parse error"}, 500)
        m, p, rid = req.get("method"), req.get("params", []), req.get("id")
        with lock:
            state["calls"][m] = state["calls"].get(m, 0) + 1
        if m == "getblockchaininfo":
            # Like the owner's node in its first sync: headers still downloading, so headers is far below the
            # real chain height, and verificationprogress is the honest measure.
            ibd = bool(state["ibd"])
            r = {"chain": state["chain"], "blocks": 280781 if ibd else TIP, "headers": 321889 if ibd else TIP, "bestblockhash": blockhash(TIP),
                 "initialblockdownload": ibd, "pruned": bool(state["pruned"])}
            vp = state["vp"] if state["vp"] != -2 else (0.0682 if ibd else 0.9999998)
            if vp != -1:
                r["verificationprogress"] = vp
            if state["pruned"]:
                r["pruneheight"] = 3000750
            return self.reply(rid, r)
        if m == "scantxoutset":
            if p and p[0] == "status":
                with lock:
                    if state["running"] > 0:            # someone else's scan, still going
                        state["running"] -= 1
                        return self.reply(rid, {"progress": 90 - state["running"] % 50})
                return self.reply(rid, None)
            if p and p[0] == "start":
                with lock:
                    if state["busy"]:
                        state["busy"] -= 1
                        if state["running"] <= 0:
                            state["running"] = state["busy_polls"]
                        return self.err(rid, -8, 'Scan already in progress, use action "abort" or "status"')
                    unspents = scan(p[1])
                if state["delay"]:
                    time.sleep(state["delay"] / 1000)
                expl = sum(c["value"] for c in fixture["coins"] if c["explicit"] and any(u["txid"] == c["txid"] for u in unspents))
                return self.reply(rid, {"success": True, "txouts": 1234567, "height": TIP, "bestblock": blockhash(TIP),
                                        "unspents": unspents, "total_unblinded_bitcoin_amount": "__AMT__" + amount_text(expl)})
            return self.err(rid, -8, "Invalid command")
        if m == "getblockhash":
            h = p[0]
            if h < 0 or h > TIP:
                return self.err(rid, -8, "Block height out of range")
            return self.reply(rid, blockhash(h))
        if m == "getrawtransaction":
            txid, verbose, bh = p[0], p[1], p[2] if len(p) > 2 else None
            if bh is None:
                return self.err(rid, -5, "No such mempool transaction. Use -txindex or provide a block hash to enable blockchain transaction queries.")
            for c in fixture["coins"]:
                if c["txid"] == txid:
                    if blockhash(c["height"]) != bh:
                        return self.err(rid, -5, "No such transaction found in the provided block. Use gettransaction for wallet transactions.")
                    if c["tag"] == "pruned":
                        return self.err(rid, -1, "Block not available")
                    if c["tag"] == "big":
                        return self.reply(rid, c["tx"] + "00" * 600000)       # over the device's 500 KB limit
                    return self.reply(rid, c["tx"])
            return self.err(rid, -5, "No such transaction found in the provided block. Use gettransaction for wallet transactions.")
        return self.err(rid, -32601, "Method not found")


ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
