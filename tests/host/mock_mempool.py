"""Stand-in mempool REST API for the host tests. Mainnet under /api, testnet4 under /testnet4/api.
Wallets are public test vectors and made-up addresses; nothing here belongs to anyone.

Test controls:
  GET /mock/reset              clear failures, delays and hit counts
  GET /mock/fail?addr=A&code=N answer HTTP N for address A (code=0 clears)
  GET /mock/delay?ms=N         wait N ms before each address answer
  GET /mock/hits               {address: lookups} since the last reset
  GET /mock/clearhits          zero the counts, keep failures and delays
  GET /mock/pricehits          {"n": price lookups} since the last reset or clearhits
Usage: mock_mempool.py [port]"""
import json
import sys
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

port = int(sys.argv[1]) if len(sys.argv) > 1 else 18766

# address -> (confirmed utxos [(value, height)], unconfirmed utxos [value], spent confirmed sum)
MAINNET = {
    # BIP84 test vector wallet: receive 0, receive 1, change 0
    "bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu": ([(1000000, 968112), (250000, 972001)], [], 400000),
    "bc1qnjg0jd8228aq7egyzacy8cys3knf9xvrerkf9g": ([(500000, 970340)], [50000], 0),
    "bc1q8c6fshw2dlwun7ekn9qwf37cu2rn755upcp6el": ([(87113, 971208)], [], 0),
    # single addresses
    "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr": ([(300000, 975000)], [], 0),
    "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA": ([(12345, 960000)], [], 0),
}
TESTNET = {
    "tb1qw508d6qejxtdg4y5r3zarvary0c5xw7kxpjzsx": ([(70000, 110000)], [5000], 0),
}
TIP = {"": 976412, "testnet4": 112233}
fail = {}
delay = [0]
hits = {}
price_hits = [0]


def stats(book, addr):
    conf, unconf, spent = book.get(addr, ([], [], 0))
    funded = sum(v for v, _ in conf) + spent
    return {
        "address": addr,
        "chain_stats": {"funded_txo_count": len(conf) + (1 if spent else 0), "funded_txo_sum": funded,
                        "spent_txo_count": 1 if spent else 0, "spent_txo_sum": spent, "tx_count": len(conf) + (2 if spent else 0)},
        "mempool_stats": {"funded_txo_count": len(unconf), "funded_txo_sum": sum(unconf), "spent_txo_count": 0, "spent_txo_sum": 0,
                          "tx_count": len(unconf)},
    }


def utxos(book, addr):
    conf, unconf, _ = book.get(addr, ([], [], 0))
    out = [{"txid": "ab" * 32, "vout": i, "status": {"confirmed": True, "block_height": h, "block_hash": "00" * 32, "block_time": 1}, "value": v}
           for i, (v, h) in enumerate(conf)]
    out += [{"txid": "cd" * 32, "vout": 0, "status": {"confirmed": False}, "value": v} for v in unconf]
    return out


def right_network(net, addr):
    test = addr.startswith(("tb1", "m", "n", "2"))
    return test == (net == "testnet4")


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send(self, body, ctype="application/json", code=200):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        q = dict(urllib.parse.parse_qsl(u.query))
        p = u.path
        if p.startswith("/mock/"):
            if p == "/mock/reset":
                fail.clear(); hits.clear(); delay[0] = 0; price_hits[0] = 0
            elif p == "/mock/clearhits":
                hits.clear(); price_hits[0] = 0
            elif p == "/mock/pricehits":
                return self.send({"n": price_hits[0]})
            elif p == "/mock/fail":
                if int(q.get("code", "0")):
                    fail[q["addr"]] = int(q["code"])
                else:
                    fail.pop(q.get("addr"), None)
            elif p == "/mock/delay":
                delay[0] = int(q.get("ms", "0"))
            elif p == "/mock/hits":
                return self.send(hits)
            return self.send({"ok": True})
        net = ""
        if p.startswith("/testnet4/"):
            net, p = "testnet4", p[len("/testnet4"):]
        book = TESTNET if net else MAINNET
        if p == "/api/blocks/tip/height":
            self.send(str(TIP[net]).encode(), "text/plain")
        elif p == "/api/v1/prices":
            price_hits[0] += 1
            self.send({"time": 1, "USD": 100000, "EUR": 92000, "GBP": 78000, "CAD": 140000, "CHF": 88000, "AUD": 153000, "JPY": 15400000})
        elif p == "/api/v1/fees/recommended":
            self.send({"fastestFee": 4, "halfHourFee": 3, "hourFee": 2, "economyFee": 1, "minimumFee": 1})
        elif p.startswith("/api/address/"):
            parts = p.split("/")
            addr = parts[3]
            key = addr + "/utxo" if p.endswith("/utxo") else addr
            hits[key] = hits.get(key, 0) + 1
            if delay[0]:
                time.sleep(delay[0] / 1000)
            if addr in fail:
                return self.send(b"Internal error", "text/plain", fail[addr])
            if not right_network(net, addr):
                return self.send(b"Invalid Bitcoin address", "text/plain", 400)
            self.send(utxos(book, addr) if p.endswith("/utxo") else stats(book, addr))
        else:
            self.send(b"not found", "text/plain", 404)


ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
