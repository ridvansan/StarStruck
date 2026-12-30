#	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
#	generate_vectors - writes the test vectors of the crypto tests as a C header
#
#	Copyright (C) 2026	DacoTaco
#
# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt

# usage: generate_vectors.py bigint|ecdsa|rsa|iosc output.h
# The numbers are random but always the same, so a failure can be reproduced

import random
import sys

import reference as ref
from vector_tools import (certificate_body, data, digest_words, ecc_key, ecdsa_sign, rsa_sign, table, words,
                          write_header)

rng = random.Random(0x5354415253545255)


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


def iosc_vectors():
    top = (1 << 233) - 1
    lines = []

    def add(label, value):
        lines.append('static const u8 %s[] = %s;' % (label, data(value)))

    root, root_private = ref.make_rsa_key(4096, rng)
    ca, ca_private = ref.make_rsa_key(2048, rng)
    cp, _ = ref.make_rsa_key(2048, rng)
    ms_private = rng.randrange(1, ref.N)
    # the fuses hold 240 bits
    ng_private = rng.getrandbits(240) | 0xFF << 232
    ng_public = ref.point_multiply(ng_private & top, ref.G)
    ms_issuer = 'Root-CA00000001-MS00000002'
    ng_body = certificate_body(ms_issuer, 'NG12ab34cd', 0x6AAB8C59, ng_public)

    add('RootModulus', root.to_bytes(0x200, 'big'))
    add('CaCertificate', rsa_sign(certificate_body('Root', 'CA00000001', 0x5BFA7D5C, ca), root, root_private))
    add('CpCertificate', rsa_sign(certificate_body('Root-CA00000001', 'CP00000004', 0xF1B8A064, cp), ca, ca_private))
    add('MsCertificate', rsa_sign(certificate_body('Root-CA00000001', 'MS00000002', 0x71E2F5B4,
                                                          ref.point_multiply(ms_private, ref.G)), ca, ca_private))
    add('NgCertificate', ecdsa_sign(ng_body, ms_private, rng.getrandbits(233)))
    add('NgPrivateKey', ng_private.to_bytes(30, 'big'))
    add('CpModulus', cp.to_bytes(0x100, 'big'))

    # from here on everything has to happen in the same order as in iosc_test.c, the random numbers depend on it
    console_seed, boot_count = rng.randbytes(16), rng.getrandbits(31)
    generator = ref.RandomGenerator(console_seed, boot_count)
    add('RngSeed', console_seed)
    lines.append('static const u32 BootCount = 0x%08X;' % boot_count)
    lines.append('static const u32 RandomSizes[] = { 16, 1, 30, 32, 100 };')
    add('RandomBytes', b''.join(generator.randbytes(size) for size in (16, 1, 30, 32, 100)))
    add('GeneratedAesKey', generator.randbytes(16))
    add('GeneratedHmacKey', generator.randbytes(20))
    add('GeneratedEccPrivateKey', generator.randbytes(30))
    title_private = int.from_bytes(generator.randbytes(30), 'big') & top
    title_public = ref.point_multiply(title_private, ref.G)
    add('GeneratedEccKeyPair', title_private.to_bytes(30, 'big') + ecc_key(title_public))
    digest = rng.randbytes(20)
    lines.append('static const FinalShaHash SignedHash = %s;' % digest_words(digest))
    nonce = int.from_bytes(generator.randbytes(30), 'big') & top
    add('HashSignature', ecc_key(ref.ecdsa_sign(digest, title_private, nonce)))
    title_body = certificate_body(ms_issuer + '-NG12ab34cd', 'AP0001000157494E44', 0, title_public)
    nonce = int.from_bytes(generator.randbytes(30), 'big') & top
    add('ApCertificate', ecdsa_sign(title_body, ng_private & top, nonce))
    return lines


generators = {'bigint': bigint_vectors, 'ecdsa': ecdsa_vectors, 'rsa': rsa_vectors, 'iosc': iosc_vectors}
write_header(sys.argv[2], generators[sys.argv[1]]())
