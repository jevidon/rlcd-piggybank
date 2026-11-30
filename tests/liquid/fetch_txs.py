"""Fetches a few real Liquid mainnet transactions (raw hex and Esplora JSON) from a public explorer into
tests/liquid/data/, for the parser tests. Public chain data only. Only needed to refresh the data; the
tests themselves run offline.

It walks back from a starting block and keeps the first transactions it sees of each kind:
coinbase, ordinary confidential spend, asset issuance or reissuance, peg-in, peg-out, a transaction
with many outputs, and one with many inputs.

Usage: python3 -I tests/liquid/fetch_txs.py [start_height] [max_blocks]
"""
import json
import os
import subprocess
import sys
import time

API = "https://liquid.network/api"
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data")


def get(path):
    for attempt in range(3):
        r = subprocess.run(["curl", "-sf", "-m", "30", API + path], capture_output=True, text=True)
        if r.returncode == 0:
            return r.stdout
        time.sleep(2)
    raise RuntimeError("fetch failed: " + path)


def kinds(tx):
    k = []
    if tx["vin"][0].get("is_coinbase"):
        k.append("coinbase")
    if any(i.get("issuance") for i in tx["vin"]):
        k.append("issuance")
    if any(i.get("is_pegin") for i in tx["vin"]):
        k.append("pegin")
    if any(o.get("pegout") or o.get("scriptpubkey_type") == "op_return" and o.get("value", 0) > 0 for o in tx["vout"]):
        k.append("pegout")
    if not k and any("valuecommitment" in o for o in tx["vout"]):
        k.append("confidential")
    if len(tx["vout"]) >= 8:
        k.append("many-outputs")
    if len(tx["vin"]) >= 8:
        k.append("many-inputs")
    return k


def main():
    os.makedirs(OUT, exist_ok=True)
    height = int(sys.argv[1]) if len(sys.argv) > 1 else int(get("/blocks/tip/height")) - 10
    max_blocks = int(sys.argv[2]) if len(sys.argv) > 2 else 150
    want = {"coinbase": 1, "confidential": 3, "issuance": 1, "pegin": 1, "pegout": 1, "many-outputs": 1, "many-inputs": 1}
    have = {}
    for _ in range(max_blocks):
        if all(have.get(k, 0) >= n for k, n in want.items()):
            break
        bh = get("/block-height/%d" % height).strip()
        txs = json.loads(get("/block/%s/txs/0" % bh))
        for tx in txs:
            ks = [k for k in kinds(tx) if have.get(k, 0) < want[k]]
            if not ks or tx["size"] > 400000:
                continue
            txid = tx["txid"]
            raw = get("/tx/%s/hex" % txid).strip()
            with open(os.path.join(OUT, txid + ".hex"), "w") as f:
                f.write(raw + "\n")
            with open(os.path.join(OUT, txid + ".json"), "w") as f:
                json.dump(tx, f, indent=1, sort_keys=True)
            for k in ks:
                have[k] = have.get(k, 0) + 1
            print("height %d %s %s (%d bytes)" % (height, txid, ",".join(ks), tx["size"]))
        height -= 1
    print("kinds found:", have)


if __name__ == "__main__":
    main()
