#	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
#	generate_vectors - writes the test vectors of the public key tests as a C header
#
#	Copyright (C) 2026	DacoTaco
#
# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt

# usage: generate_vectors.py bigint|ecdsa|rsa output.h
# The numbers are random but always the same, so a failure can be reproduced

import random
import sys

import reference as ref

rng = random.Random(0x5354415253545255)


def words(value, count):
    return '{ ' + ', '.join('0x%08X' % (value >> 32 * i & 0xFFFFFFFF) for i in range(count)) + ' }'


def data(value, size=None):
    if isinstance(value, int):
        value = value.to_bytes(size, 'big')
    return '{ ' + ', '.join('0x%02X' % byte for byte in value) + ' }'


def digest_words(digest):
    return '{ ' + ', '.join('0x%08X' % int.from_bytes(digest[i:i + 4], 'big') for i in range(0, 20, 4)) + ' }'


def table(struct, name, rows):
    return ['static const %s %s[] = {' % (struct, name)] + ['\t{ ' + ', '.join(row) + ' },' for row in rows] + ['};', '']


def bigint_vectors():
    rows = []
    for count, amount in ((1, 24), (2, 12), (8, 24), (64, 3), (128, 2)):
        top = (1 << 32 * count) - 1
        for index in range(amount):
            modulus = rng.getrandbits(32 * count - rng.choice((0, 0, 1, 17))) | 1
            if index == 0:
                modulus = top
            elif index == 1:
                modulus = 1 << 32 * count - 1 | 1
            elif index == 2 and count == 8:
                modulus = ref.N
            a, b = rng.getrandbits(32 * count), rng.getrandbits(32 * count)
            if index in (0, 3):
                a = top
            if index in (0, 4):
                b = top
            if index == 5:
                a, b = 0, modulus
            exponent = rng.choice((0, 1, 2, 3, 65537, rng.getrandbits(32)))
            rows.append((str(count), words(modulus, count), words(a, count), words(b, count), '0x%08X' % exponent,
                         words(a % modulus, count), words((a + b) % modulus, count), words(a * b % modulus, count),
                         words(pow(a, exponent, modulus), count)))
    lines = table('BigIntVector', 'BigIntVectors', rows)

    rows = []
    for modulus in (3, 65537, 0xFFFFFFFB, ref.N, (1 << 255) - 19):
        count = (modulus.bit_length() + 31) // 32
        for value in (0, 1, modulus - 1, rng.randrange(modulus), rng.randrange(modulus)):
            rows.append((str(count), words(modulus, count), words(value, count),
                         words(pow(value, -1, modulus) if value else 0, count)))
    return lines + table('InvertVector', 'InvertVectors', rows)


def ecdsa_vectors():
    top = (1 << 233) - 1
    rows = []
    for key in (0, 1, 2, 3, ref.N - 1, ref.N, ref.N + 5, top, rng.getrandbits(233), rng.getrandbits(240), (1 << 240) - 1):
        point = ref.point_multiply(key & top, ref.G)
        rows.append((data(key, 30), data(point[0], 30), data(point[1], 30)))
    lines = table('KeyVector', 'KeyVectors', rows)

    rows = []
    for index in range(6):
        key, nonce, digest = rng.randrange(1, ref.N), rng.getrandbits(240), rng.randbytes(20)
        if index == 1:
            key, nonce, digest = top, top, b'\xff' * 20
        elif index == 2:
            digest = b'\0' * 20
        r, s = ref.ecdsa_sign(digest, key, nonce & top)
        public_key = ref.point_multiply(key, ref.G)
        assert ref.ecdsa_verify(digest, public_key, r, s)
        rows.append((digest_words(digest), data(key, 30), data(nonce, 30), data(public_key[0], 30), data(public_key[1], 30),
                     data(r, 30), data(s, 30)))
    return lines + table('SignatureVector', 'SignatureVectors', rows)


def rsa_vectors():
    lines = []
    for bits in (2048, 4096):
        size = bits // 8
        modulus, private_exponent = ref.make_rsa_key(bits, rng)
        digest = rng.randbytes(20)
        good = ref.pkcs1_block(digest, size)
        blocks = [
            (True, good),
            (False, b'\0\2' + good[2:]),
            (False, b'\1\1' + good[2:]),
            # the hash directly after a short padding, with anything behind it
            (False, b'\0\1' + b'\xff' * 8 + b'\0' + ref.DIGEST_INFO + digest + rng.randbytes(size - 46)),
            # one padding byte is wrong, first and last
            (False, good[:2] + b'\xfe' + good[3:]),
            (False, good[:-37] + b'\0' + good[-36:]),
            (False, good[:-36] + b'\1' + good[-35:]),
            # another hash algorithm (sha256), then another hash
            (False, good[:-28] + b'\x1b' + good[-27:]),
            (False, good[:-20] + bytes([digest[0] ^ 1]) + good[-19:]),
            (False, good[:-1] + bytes([digest[19] ^ 0x80])),
            (False, b'\0' * size),
        ]
        rows = []
        for valid, block in blocks:
            assert len(block) == size
            rows.append((str(valid).lower(), data(ref.rsa_sign_block(block, modulus, private_exponent))))
        lines += ['static const u8 Rsa%dModulus[] = %s;' % (bits, data(modulus, size)),
                  'static const FinalShaHash Rsa%dHash = %s;' % (bits, digest_words(digest))]
        lines += table('Rsa%dVector' % bits, 'Rsa%dVectors' % bits, rows)
    return lines


generators = {'bigint': bigint_vectors, 'ecdsa': ecdsa_vectors, 'rsa': rsa_vectors}
with open(sys.argv[2], 'w', newline='\n') as output:
    output.write('// generated by generate_vectors.py\n\n' + '\n'.join(generators[sys.argv[1]]()))
