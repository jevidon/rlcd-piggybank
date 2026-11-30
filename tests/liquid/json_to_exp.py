"""Turns each data/<txid>.json (Esplora transaction JSON) into out/<txid>.exp, a line format the C test
reads without a JSON parser:

  tx <txid> <size> <weight> <n_inputs> <n_outputs> <kinds>
  out <index> <scriptpubkey hex or -> conf <assetcommitment> <valuecommitment>
  out <index> <scriptpubkey hex or -> expl <asset id> <value>

Usage: python3 -I json_to_exp.py <data dir> <out dir>
"""
import json
import os
import sys

data, outdir = sys.argv[1], sys.argv[2]
os.makedirs(outdir, exist_ok=True)
for name in sorted(os.listdir(data)):
    if not name.endswith('.json'):
        continue
    tx = json.load(open(os.path.join(data, name)))
    kinds = []
    if tx['vin'][0].get('is_coinbase'): kinds.append('coinbase')
    if any(i.get('issuance') for i in tx['vin']): kinds.append('issuance')
    if any(i.get('is_pegin') for i in tx['vin']): kinds.append('pegin')
    if any(o.get('pegout') for o in tx['vout']): kinds.append('pegout')
    lines = ['tx %s %d %d %d %d %s' % (tx['txid'], tx['size'], tx['weight'], len(tx['vin']), len(tx['vout']),
                                       ','.join(kinds) or 'plain')]
    for i, o in enumerate(tx['vout']):
        spk = o.get('scriptpubkey') or '-'
        if 'valuecommitment' in o:
            lines.append('out %d %s conf %s %s' % (i, spk, o.get('assetcommitment', '-'), o['valuecommitment']))
        else:
            lines.append('out %d %s expl %s %d' % (i, spk, o.get('asset', '-'), o.get('value', -1)))
    with open(os.path.join(outdir, name[:-5] + '.exp'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
