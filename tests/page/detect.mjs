// Runs the dashboard's own detectSource/parseAddress (cut out of main/www/index.html) on the same cases as
// tests/host/test_detect.c, so the page and the device agree on what pasted text is.
// Usage: node tests/page/detect.mjs [main/www/index.html]
import { readFileSync } from 'node:fs';
const html = readFileSync(process.argv[2] || new URL('../../main/www/index.html', import.meta.url), 'utf8');
const js = html.split('<script>')[1].split('</script>')[0];
const a = js.indexOf('function esc('), b = js.indexOf('\n', a);
const c = js.indexOf('/* ================= descriptor checking'), d = js.indexOf('/* ================= form <-> config');
const code = js.slice(a, b) + '\n' + js.slice(c, d) + '\nreturn { detectSource, parseAddress };';
const { detectSource, parseAddress } = new Function('saved', 'st', code)(null, null);
const BIP84 = "wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyh";
const ELIP = "ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH))#545pl285";
const LK = "slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04)", LX = "xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH";
const LIQ = `ct(${LK},elwpkh(${LX}/<0;1>/*))#lpjmtgvt`;
let pass = 0, fail = 0;
function k(name, text, kind, ok, nm, errHas) {
  const r = detectSource(text, 'wpkh');
  const good = r.kind === kind && r.ok === ok && (!nm || r.name === nm) && (!errHas || r.errors.join(' ').includes(errHas));
  good ? pass++ : fail++;
  console.log((good ? 'PASS ' : 'FAIL ') + 'page detect: ' + name + (good ? '' : '  -> ' + JSON.stringify({ kind: r.kind, ok: r.ok, name: r.name, errors: r.errors })));
}
function ad(name, text, ok, type, testnet) {
  const r = parseAddress(text);
  const good = r.ok === ok && (!ok || (r.type === type && r.testnet === testnet));
  good ? pass++ : fail++;
  console.log((good ? 'PASS ' : 'FAIL ') + 'page address: ' + name + (good ? '' : '  -> ' + JSON.stringify(r)));
}
k('BIP84 descriptor', BIP84, 'btc-desc', true, 'Bitcoin wallet, native SegWit');
k('BIP86 taproot', 'tr(xpub6BgBgsespWvERF3LHQu6CnqdvfEvtMcQjYrcRzx53QJjSxarj2afYWcLteoGVky7D3UKDP9QyrLprQ3VCECoY49yfdDEHGCtMMj92pReUsQ/<0;1>/*)', 'btc-desc', true, 'Bitcoin wallet, Taproot');
k('bare xpub', 'xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V', 'btc-desc', true, 'Bitcoin wallet, native SegWit');
k('wrong checksum', BIP84.replace('qf45pmyh', 'qf45pmyx'), 'btc-desc', false, null, 'checksum');
k('single P2WPKH', 'bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu', 'btc-addr', true, 'Single Bitcoin address');
k('single P2PKH', '1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA', 'btc-addr', true);
k('payment link', 'bitcoin:bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu?amount=0.01', 'btc-addr', true);
k('addr()', 'addr(1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA)', 'btc-addr', true);
k('typo', 'bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyv', 'btc-addr', false, null, 'built-in check');
k('Liquid wallet (ranged)', LIQ, 'liquid', true, 'Liquid wallet');
k('Liquid nested SegWit with origin', `ct(${LK},elsh(wpkh([00000000/49h/1776h/0h]${LX}/<0;1>/*)))`, 'liquid', true, 'Liquid wallet');
k('ELIP-150 vector 6 is a single key', ELIP, 'liquid', false, null, 'covers one address');
k('Liquid wrong checksum', LIQ.replace('lpjmtgvt', 'lpjmtgvx'), 'liquid', false, null, 'checksum');
k('Liquid cut off', ELIP.slice(0, 120), 'liquid', false, null, 'brackets');
k('Liquid without ct()', `elwpkh(${LX}/<0;1>/*)`, 'liquid', false, null, 'not a confidential Liquid descriptor');
k('Liquid taproot', `ct(${LK},eltr(${LX}/<0;1>/*))`, 'liquid', false, null, 'Taproot (eltr)');
k('Liquid multisig', `ct(${LK},elwsh(multi(1,${LX}/<0;1>/*)))`, 'liquid', false, null, 'multisig');
k('Liquid legacy', `ct(${LK},elpkh(${LX}/<0;1>/*))`, 'liquid', false, null, 'Legacy elpkh');
k('Liquid elip151 key', `ct(elip151,elwpkh(${LX}/<0;1>/*))`, 'liquid', false, null, 'elip151');
k('Liquid plain blinding key', `ct(02dce16018bbbb8e36de7b394df5b5166e9adb7498be7d881a85a09aeecf76b623,elwpkh(${LX}/<0;1>/*))`, 'liquid', false, null, 'plain key');
k('Liquid short slip77 key', `ct(slip77(b2396b),elwpkh(${LX}/<0;1>/*))`, 'liquid', false, null, '64 hex characters');
k('empty', '  ', '', false, null, 'Paste');
k('junk', 'hello piggy', '', false, null, 'not a wallet descriptor');
k('xprv', 'wpkh(xprv9s21ZrQH143K3QTDL4LXw2F7HEK3wJUD2nW2nRk4stbPy6cq3jPPqjiChkVvvNKmPGJxWUtg6LnF5kejMRNNU3TGtRBeJgk33yuGBxrMPHi/<0;1>/*)', '', false, null, 'private key');
k('WIF', 'KwDiBf89QgGbjEhKnhXJuH7LrciVrZi3qYjgd9M7rFU73sVHnoWn', '', false, null, 'private key');
k('Lightning', 'lnbc2500u1pvjluezpp5qqqsyqcyq5rqwzqfqqqsyqcyq5rqwzqfqqqsyqcyq5rqwzqfqypqdq5xysxxatsyp3k7enxv4jsxqzpu', '', false, null, 'Lightning');
k('Liquid address', 'ex1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5r30d03', '', false, null, 'Liquid address');
k('regtest', 'bcrt1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5phstwt', 'btc-addr', false, null, 'regtest');
const T = [
 ['bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu', true, 'p2wpkh', false], ['bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr', true, 'p2tr', false],
 ['1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA', true, 'p2pkh', false], ['37VucYSaXLCAsxYyAPfbSi9eh4iEcbShgf', true, 'p2sh', false],
 ['tb1qw508d6qejxtdg4y5r3zarvary0c5xw7kxpjzsx', true, 'p2wpkh', true], ['BC1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7KV8F3T4', true, 'p2wpkh', false],
 ['bc1qv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzq33t4c8', true, 'p2wsh', false], ['tb1pv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzqvwan65', true, 'p2tr', true],
 ['16L5yRNPTuciSgXGHqYwn9N6NeoKqopAu', true, 'p2pkh', false], ['31nM1WuowNDzocNxPPW9NQWJEtwWpjfcLj', true, 'p2sh', false],
 ['mfcHP2WMCVLsVZA8yrovmhMgxNFW9r98xw', true, 'p2pkh', true], ['2MsLZ5FqqYpjM1Q1W4X81zMVZTF9gdbhVwd', true, 'p2sh', true],
 ['bc1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5fcj4z4', false], ['1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabB', false], ['bc1qCR8te4kr609gcawutmrza0j4xv80jy8z306fyu', false],
 ['bc1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5uyze8n', false], ['bc1pv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzqw6ms9e', false],
 ['bc1pqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5h64j2c', false], ['bc1zv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzqnmjnws', false],
 ['LKKHMBjCU89fyFNgSRprDoD8Jb25N8uWvd', false], ['11LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA', false],
];
for (const [t, ok, type, tn] of T) ad(t.slice(0, 18) + '…', t, ok, type, tn);
console.log(`page detection: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
