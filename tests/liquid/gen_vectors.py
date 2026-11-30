"""Writes main/liquid_vectors.h: the published vectors that liquid_selftest() checks on the device.

Unblinding vector: libwally-core release_1.6.1, src/test/test_elements.py (test_asset_unblind):
blinding private key, sender ephemeral pubkey (the output's nonce), range proof, scriptPubKey, asset and
value commitments, and the expected value 80000000 and asset id. libwally passes these fields to
wally_asset_unblind() directly; here they are wrapped in a minimal Elements transaction (one input,
the confidential output, and an explicit 250-sat L-BTC fee output) so the device self-test also
exercises the transaction parser. The txid is computed here, independently of liquid.c.

Descriptors: ELIP-150 "Valid Descriptor 6" and "Valid Descriptor 7".
Run: python3 -I tests/liquid/gen_vectors.py > main/liquid_vectors.h
"""
import hashlib

SK = 'e8ba74f899e6b06da05fb255511c7adcea41f186326ef4fc45290fa8043f7af5'
SENDER_PK = '0378d8b53305ed6482db0c8f5eb8b0ca3d5c314d7773c584faa8cf587ee8137244'
RANGEPROOF = (
    '602300000000000000010d28013bd6c293ff8791d172520c5ecdceb4d4c4bbeac9d1f016cd9069624d606d5fe0641e36'
    'cce10328f2c9c481a7342c27ef81b0b8533a72b289dfc18942651c4c31b0497bcc21444fbf73214755791c32dba25508'
    'f20f33d2a171fb46f360cfc63677df9f696a4566ce9d305ff47d51a73c3e8ee56cd6b6a1b62bf606068da2145a3805de'
    '1dfbe8de65b997d261e27f7ce5a4233b410bb2a17fe903a3a6f5a907d0e2cc1b0c16dde9a4ed99c59b2e3f3db331c4d9'
    '10ffb87fa7696136c1a7562fa32f84ef4b6e7a298053dc84a851798503200a006cbf403a741a13507c9f2c57ae2139b0'
    '8974777f0245e5cb5c890626c6041d65bd15c0220f20f3823a88364d9f50dddeae1de77f5015c8749622a1e15d242b02'
    '9a4810374dfb3297ce87f8e16bd84e4147bc03a7279c9a7cfb85669ea51a2f04e1126b150bd995191284d1ffa5fb9045'
    '01d0076d179cbef13912bdc9ecd3db4c40ec2ecb1b6987d6d526443d02a35c260d721b321535ff4749bba2cb44a928e9'
    '6af0955d68159ca501758abb3c97e5781e20d2e74bfdb8f1e342fe7023181006ba3ea3624d9ce831f998c2d995347525'
    '0726f940e5543204e447c0afc2e00b7ff08564db6e6933b1a82ce30c7bed97f3b58a154a932fb229533317edcc9bb4b3'
    '38e43b2ac5a5c27380d7523230f7f99729a4000285b4427c9d79dd6508a81052106107a99b224e2e65fe5b5f94b71323'
    'f8cb55f8eda2283e464f35cc00dad0e5d6cfd104eef5c180683eb28040502937d1377d1c07f31d30ba7c3a11a8856007'
    '8646c0b431fca020dde44b2f6258183aca426f67c3bc235d59a1680d1bc124dac0cbf4a7147d28dc7093e72dcd7259ec'
    'c75118d6b6fdcda5c66b761afdc749b8f27bc0d676e719df2850827389809215b96fc19458390892f98cc175e36cab79'
    '8215f93d473561aaed05536272e97ac25a2e5915b543f058a03c9827d42525ecf6b8bb7f83440a9f2e7f6a672a918e29'
    '1ec662eb044a76281c35369e1ce1a8fa78751691c3e17e409ea7c4272199aecac2ba51e7493941d5be901ff3daf66714'
    'bb066d8c00c25fbef8be50b7edfad99e96a27302f0850db4083a3c2bd7ffa367b3cb36ae3d64ed138a6b9b9da26e4b0d'
    '2beb9e6570beca85bdb5fe562122baa2791e34d0f102d15d3dfa293232fd0656012977f71c4e9f7f7579bf1d00cc414d'
    'c263a3189d9f508a8b16019f575150a632610a3dc1b50ec880cc8453a55af786ed86c0163501f0709a79565d273851a8'
    '6ae49273adad202cc0f782f67953da4c442faefd903edbb30efe9489ace0802dd8063fdac5d9a9c9885536f8bfb86de8'
    'd65296cab722958366ae74c0e38e0b197eba10a930335d2f0945841cb66eea0958fc1eef40eeff80b6f87f3e46c3990b'
    '2ad27b3c7c89ac99f66e84458fc07ff09ed5ee96753b2fcbad4da7d0718fdc455c0fe9ebc614f072fb1da072564ba881'
    '044496f8757099663f36a269da6778a3d03904d0fa7619192cf28639cd359e1a7fd5a9a8e207d505c0764602a824d1b1'
    '540f17ab75d81e7435501018193fc6cbbee3921c8806b4f81246367fe523d9e32f8e5be8da29041940db0bcf0b2ae604'
    'ec665fea1e10b861e2c078aa09dcebb6cc283ab171598a799787a622fc5ea7ed63b558d020ee8c853f5ba888fd35bc85'
    '1c1a2873531be58f82ef9d443edb5358698f0e6c4a7b133a22e1dbb4a8bd07bca9d08e0735b702acc9d3dfec77080028'
    '92676f738197ebf6790e9531727d98bd199883affc879c3579c05400a4db2e214f824e3ae37cdbc825ef2ec58bd86122'
    '6bdf9be4bd81a1858d63050f58796d739d901ac4a8c0a29fe90db30ad58d075c5944e88ff2d46edac7e678faf889b4b6'
    '81c6bf0890708f5e60ca80e5195b94cdae5bc3c89963f7634398d595219a6bfa1f512387b2006e85fdade17adce51d42'
    '061107b74a69a8961be3c3de86bd6caa77bb88a1f29b572c1c05b423bdde397cf238746b63f12b7a867baba644c3718a'
    'cfc963ea2b9c0c96c493ed2fc1e2103c57fdb60dba24f94df7d008f96aaa6bd9f598eaab71c8d597224dd6259ce24b53'
    '1def3b0c964c9a29f183311f5e30b76f667bba242ae11ab40f2e325a63cfcd4fe90f495d9533ef5307938ce2800fe9df'
    'd6ce27590abf0c7e37639befb5751a950552cf19dc968c24dc727ca16cdaabf73ab7fcb14f5d5bd0a8735dd2b6957cd2'
    '1b3a22c24641d215f5b60e79a5adc1aa06697a1adbc4d375798b586bf954af251c0f3aed359371fc7699a02824801edf'
    'f2fe5fa63d7d94bae1b8ab02f49917ffadebb6fc8064484178313ce34d0a59ea07026ca5abcf6424e181954383ea820e'
    '77f01dc1807aebfde103aab79d49de697b640a2a41dcb3a69f340eb7f98b543694abfc93d35b4153d779811a313b335d'
    'ac71b3512c4414082b15626a37f0fb82efd62cd23692e88d75501f1ab68a712bae7061a201e6b0caac0de300ea93ff6d'
    '52161ea13724d946ae0d3fc0aae0d1987d03a549ea481007546d5c3b89245d8eea2d8fce5b5ac8bde15b327fbc62bef5'
    'cd20b09bc5c6de1316a99a9d55c3f462dbe21860f43bca336f7e03c7e1a39af397ebd83571e2a0003be52b7d88404f1e'
    '1300dcd8fdd20e740ea0e5b58613dd0b19e219c05ff7d31c3f0c86a1f83b02c2d5e382e27d476f44b484e0dd9e82dfc1'
    '567e44e045482938100354722e57a36769d8b91b1d4064cb08c233519d636adf31fa49c75b067437b0ac52152079575b'
    '3d2b672433a1b865b5e8d82ad18980adad6cd26224859082e487e0573a8e24cb9f3e08dd02da28d70f6dd8cb1a029c17'
    '5776d0db4f40102812fe9d1a32778317b61f27a96a6689ad1787a8b7a3672f9568a3b9f456039243202a1ef55f3a5c64'
    'dae11d58dbf931eceab8a21de2e7aaef7f47938d34240999ac3f66fcae1afbbdccffb56e4fbea05b14a6f64da770b3ff'
    '95471ce73d26f96b1549a9641d085af574fd9a2dc037382417dbd15c3b4c5c67c91b73fda65be7828e1045b1631a3308'
    '82180068ad9fced2c8cb154281e584f63966c7ac5127397a10e4de98c6daec5676689db46c2950ebb84fc84d42a30c60'
    '3df31f7bd1f44f6354217845b25219bf3a4e01674a7404add024bb2d5184582d8ea0a1005aa8e3abd24b0e4069de87c1'
    'ccb1654613a4e734eea3b6045025e5902c3e74796ba0911e40c4d814076422ffdb2eb9faf5079638a59d188304ffdd8b'
    '1635b585c881c37434e256c6df5193c3720c7973b14541ae7681214bd9387bbcdea3ecafd1103050371224ba5b999205'
    '8e7114502886b3dddd2901612a699713f2e0b659c1ffbe04b29971dd277971848c769dfaaa3b96a93b47e7f46e002c3f'
    '0ffa3937c36bb4bd034a5dd252ad9d39c70e9862390f5eb2d8aba7a15d6b77b5b027531af282e2cccac117548a8b5ca4'
    '15595d2e8a2ae400366cfa5400c5bf51a729fd22ed50752b2b03d959bc3f0bef52c17e61ae16536d1d019454d9f6b9a3'
    '8ffbc70706ab7fe4908c0bea9427547c8c9d9c4fdb4f25f1f26ea7f0a4a2a487c7639138de55bb2bc6e7d47a0241fbf3'
    '47dd714767198fe85a0d294b938699f139e6a6f66e6916b566584811115591fa1f5e8561369b07c9155d28619df2537e'
    '651fcb4667f07ea5fd884779c7bb81af74b0987125aa915644a17b852b465661d0fcdb108ca76b51350635660f61e3b4'
    '6df74b6b9877dbfab79fda8191e12a0f51fca7081cc5b91c576a99cba868c034ea04e0b4c2ccabada556187970fe0100'
    'f647301958c9771517a558ad6183a3f912b94030561948de2d2c44a3117e489de7b0568eee8bc15820a734a3b745eff6'
    '96732fb660958b7f15b4298ed683b99dadcf4fbc002ead43fb792922c6a1ad69aa626fc4893daaa3c2ad0f90784f5872'
    'a115222472c6b2d1308f0b88486701566c86ee2ad03b3ce06206bfc6b205084469a84dfa7a7861889a5d5990a5f7a517'
    '7497e11f95c8af5fd192349b02b66af842f2eb6964b7ce201ecce6e3373e320e316a2844bcf121d409a4f8e3f7e73b02'
    'f93ff3601f7c1957aa8c3a34b7'
)
SCRIPT = '76a9145976d83033bde4f12713ae3706b25e92fb608b9188ac'
ASSET_COMMITMENT = '0b9d043d60286407330e12001e539559f6227c9999abf251b7497bba53ac20cd70'
VALUE_COMMITMENT = '09b67565b370abf41d81fe0ed6378e7228e9ae01d1b72b69582f83db1fca522148'
VALUE = 80000000
ASSET_INTERNAL = '25b251070e29ca19043cf33ccd7324e2ddab03ecc4ae0b5e77c4fc0e5cf6c95a'   # as in the range-proof message
LBTC_DISPLAY = '6f0279e9ed041c3d710a9f57d0c02928416460c4b722ae3457a11eec381c526d'

ELIP6 = ('ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),'
         'elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH))')
ELIP7 = ('ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),'
         'elsh(wpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH)))')


def varint(n):
    if n < 0xfd: return bytes([n])
    if n <= 0xffff: return b'\xfd' + n.to_bytes(2, 'little')
    return b'\xfe' + n.to_bytes(4, 'little')


def vbytes(b): return varint(len(b)) + b


h = bytes.fromhex
fee_out = h('01') + h(LBTC_DISPLAY)[::-1] + h('01') + (250).to_bytes(8, 'big') + h('00') + vbytes(b'')
conf_out = h(ASSET_COMMITMENT) + h(VALUE_COMMITMENT) + h(SENDER_PK) + vbytes(h(SCRIPT))
txin = bytes(range(1, 33)) + (0).to_bytes(4, 'little') + vbytes(b'') + h('ffffffff')
body = varint(1) + txin + varint(2) + conf_out + fee_out + (0).to_bytes(4, 'little')
version = (2).to_bytes(4, 'little')
witness = (h('00') + h('00') + varint(0) + varint(0)            # input: no issuance proofs, empty stacks
           + vbytes(b'') + vbytes(h(RANGEPROOF))               # output 0: no surjection proof, range proof
           + vbytes(b'') + vbytes(b''))                        # output 1 (explicit): nothing
tx = version + h('01') + body + witness
txid = hashlib.sha256(hashlib.sha256(version + h('00') + body).digest()).digest()[::-1]


def carr(b, indent='    '):
    lines = []
    for i in range(0, len(b), 16):
        lines.append(indent + ', '.join('0x%02x' % x for x in b[i:i + 16]) + ',')
    return '\n'.join(lines)


def descsum(s):
    IN = "0123456789()[],'/*abcdefgh@:$%{}IJKLMNOPQRSTUVWXYZ&+-.;<=>?!^_|~ijklmnopqrstuvwxyzABCDEFGH`#\"\\ "
    GEN = [0xf5dee51989, 0xa9fdca3312, 0x1bab10e32d, 0x3706b1677a, 0x644d626ffd]
    c, cls, n = 1, 0, 0
    def feed(v):
        nonlocal c
        top = c >> 35
        c = ((c & 0x7ffffffff) << 5) ^ v
        for i in range(5):
            if (top >> i) & 1: c ^= GEN[i]
    for ch in s:
        pos = IN.index(ch); feed(pos & 31); cls = cls * 3 + (pos >> 5); n += 1
        if n == 3: feed(cls); cls = 0; n = 0
    if n: feed(cls)
    for _ in range(8): feed(0)
    c ^= 1
    return ''.join("qpzry9x8gf2tvdw0s3jn54khce6mua7l"[(c >> (5 * (7 - i))) & 31] for i in range(8))


assert descsum(ELIP6) == '545pl285' and descsum(ELIP7) == 'm30vswxr'
print('// Generated by tests/liquid/gen_vectors.py. Do not edit. Sources are listed in that script.')
print('#pragma once')
print('#include <stdint.h>')
print('#define LV_ELIP150_6 "%s#545pl285"' % ELIP6)
print('#define LV_ELIP150_6_NOSUM "%s"' % ELIP6)
print('#define LV_ELIP150_6_BADSUM "%s#545pl286"' % ELIP6)
print('#define LV_ELIP150_7 "%s#m30vswxr"' % ELIP7)
print('#define LV_VALUE %dULL' % VALUE)
print('static const uint8_t LV_BLINDING_KEY[32] = {\n%s\n};' % carr(h(SK)))
print('static const uint8_t LV_ASSET[32] = {   // display order\n%s\n};' % carr(h(ASSET_INTERNAL)[::-1]))
print('static const uint8_t LV_TX_TXID[32] = {   // %s\n%s\n};' % (txid.hex(), carr(txid)))
print('static const uint8_t LV_TX[%d] = {\n%s\n};' % (len(tx), carr(tx)))

