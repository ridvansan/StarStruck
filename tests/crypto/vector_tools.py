#	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
#	vector_tools - what the generators of test vectors share: writing C and signing things
#
#	Copyright (C) 2026	DacoTaco
#
# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt

import hashlib

import reference as ref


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


def name(text):
    return text.encode().ljust(64, b'\0')


# what gets signed: the issuer, what the certificate is for and its public key
def certificate_body(issuer, subject, key_id, public_key):
    ecc = isinstance(public_key, tuple)
    key = ecc_key(public_key) if ecc else public_key.to_bytes(0x100, 'big') + bytes.fromhex('00010001')
    return (name(issuer) + (2 if ecc else 1).to_bytes(4, 'big') + name(subject) + key_id.to_bytes(4, 'big')
            + key.ljust(0x78 if ecc else 0x138, b'\0'))


def ecc_key(point):
    return point[0].to_bytes(30, 'big') + point[1].to_bytes(30, 'big')


# everything that is signed has its signature before it
def rsa_sign(body, modulus, private_exponent):
    size = modulus.bit_length() // 8
    block = ref.pkcs1_block(hashlib.sha1(body).digest(), size)
    signature = ref.rsa_sign_block(block, modulus, private_exponent)
    return (0x10000 if size == 0x200 else 0x10001).to_bytes(4, 'big') + signature + bytes(60) + body


def ecdsa_sign(body, private_key, nonce):
    signature = ref.ecdsa_sign(hashlib.sha1(body).digest(), private_key, nonce)
    return (0x10002).to_bytes(4, 'big') + ecc_key(signature) + bytes(64) + body


def write_header(path, lines):
    with open(path, 'w', newline='\n') as output:
        output.write('// generated, see tests/Makefile\n\n' + '\n'.join(lines) + '\n')
