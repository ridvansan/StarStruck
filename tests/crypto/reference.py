#	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
#	reference - a second, slow and simple implementation of the cryptography of iosc
#
#	Copyright (C) 2026	DacoTaco
#
# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt

import hashlib

# sect233r1: y^2 + xy = x^3 + x^2 + B over GF(2^233)
FIELD = 1 << 233 | 1 << 74 | 1
B = 0x0066647EDE6C332C7F8C0923BB58213B333B20E9CE4281FE115F7D8F90AD
G = (0x00FAC9DFCBAC8313BB2139F1BB755FEF65BC391F8B36F8F8EB7371FD558B,
     0x01006A08A41903350678E58528BEBF8A0BEFF867A7CA36716F7E01F81052)
N = 0x01000000000000000000000000000013E974E72F8A6922031D2603CFE0D7
INFINITY = (0, 0)


def field_multiply(a, b):
    result = 0
    while b:
        if b & 1:
            result ^= a
        a <<= 1
        if a >> 233:
            a ^= FIELD
        b >>= 1
    return result


def field_invert(a):
    u, v, g1, g2 = a, FIELD, 1, 0
    while u != 1:
        shift = u.bit_length() - v.bit_length()
        if shift < 0:
            u, v, g1, g2, shift = v, u, g2, g1, -shift
        u ^= v << shift
        g1 ^= g2 << shift
    return g1


def is_on_curve(p):
    x, y = p
    square = field_multiply(x, x)
    return field_multiply(y, y) ^ field_multiply(x, y) == field_multiply(square, x) ^ square ^ B


def point_add(p, q):
    if p == INFINITY:
        return q
    if q == INFINITY:
        return p
    if p == q:
        if p[0] == 0:
            return INFINITY
        slope = p[0] ^ field_multiply(p[1], field_invert(p[0]))
    elif p[0] == q[0]:
        return INFINITY
    else:
        slope = field_multiply(p[1] ^ q[1], field_invert(p[0] ^ q[0]))
    x = field_multiply(slope, slope) ^ slope ^ p[0] ^ q[0] ^ 1
    return x, field_multiply(slope, p[0] ^ x) ^ x ^ p[1]


def point_multiply(scalar, p):
    result = INFINITY
    while scalar:
        if scalar & 1:
            result = point_add(result, p)
        p = point_add(p, p)
        scalar >>= 1
    return result


def ecdsa_sign(digest, private_key, nonce):
    r = point_multiply(nonce % N, G)[0] % N
    s = pow(nonce, -1, N) * (int.from_bytes(digest, 'big') + private_key * r) % N
    return r, s


def ecdsa_verify(digest, public_key, r, s):
    if not 0 < r < N or not 0 < s < N:
        return False
    w = pow(s, -1, N)
    p = point_add(point_multiply(int.from_bytes(digest, 'big') * w % N, G), point_multiply(r * w % N, public_key))
    return p[0] % N == r


def is_prime(value, random):
    if any(value % small == 0 for small in (3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37)):
        return False
    odd = value - 1
    shift = (odd & -odd).bit_length() - 1
    odd >>= shift
    for _ in range(24):
        power = pow(random.randrange(2, value - 1), odd, value)
        if power in (1, value - 1):
            continue
        for _ in range(shift - 1):
            power = power * power % value
            if power == value - 1:
                break
        else:
            return False
    return True


# A key with many small primes is much faster to make and just as good for testing. Returns the modulus and the private exponent
def make_rsa_key(bits, random, exponent=65537):
    count = bits // 256
    while True:
        modulus = totient = 1
        for _ in range(count):
            while True:
                prime = random.getrandbits(256) | 0xF << 252 | 1
                if (prime - 1) % exponent and is_prime(prime, random):
                    break
            modulus *= prime
            totient *= prime - 1
        if modulus.bit_length() == bits:
            return modulus, pow(exponent, -1, totient)


DIGEST_INFO = bytes.fromhex('3021300906052b0e03021a05000414')


def pkcs1_block(digest, size):
    payload = b'\0' + DIGEST_INFO + digest
    return b'\0\1' + b'\xff' * (size - 2 - len(payload)) + payload


def rsa_sign_block(block, modulus, private_exponent):
    return pow(int.from_bytes(block, 'big'), private_exponent, modulus).to_bytes(len(block), 'big')


def aes_tables():
    box = [0] * 256
    for value in range(256):
        inverse = next((i for i in range(256) if aes_multiply(value, i) == 1), 0)
        box[value] = 0x63
        for shift in range(5):
            box[value] ^= (inverse << shift | inverse >> 8 - shift) & 0xFF
    return box


def aes_multiply(a, b):
    result = 0
    for bit in range(8):
        if b >> bit & 1:
            result ^= a << bit
    for bit in range(14, 7, -1):
        if result >> bit & 1:
            result ^= 0x11B << bit - 8
    return result


AES_BOX = aes_tables()


def aes_encrypt_block(key, block):
    words = [key[i:i + 4] for i in range(0, 16, 4)]
    constant = 1
    for index in range(4, 44):
        word = words[-1]
        if index % 4 == 0:
            word = bytes(AES_BOX[b] for b in word[1:] + word[:1])
            word = bytes([word[0] ^ constant]) + word[1:]
            constant = aes_multiply(constant, 2)
        words.append(bytes(a ^ b for a, b in zip(word, words[-4])))
    keys = [b''.join(words[i:i + 4]) for i in range(0, 44, 4)]
    state = bytes(a ^ b for a, b in zip(block, keys[0]))
    for index, key in enumerate(keys[1:]):
        state = [AES_BOX[state[(i + 4 * (i % 4)) % 16]] for i in range(16)]
        if index != 9:
            state = [aes_multiply(state[i], 2) ^ aes_multiply(state[i & ~3 | i + 1 & 3], 3)
                     ^ state[i & ~3 | i + 2 & 3] ^ state[i & ~3 | i + 3 & 3] for i in range(16)]
        state = bytes(a ^ b for a, b in zip(state, key))
    return state


def aes_cbc_encrypt(key, iv, data):
    result = b''
    for offset in range(0, len(data), 16):
        iv = aes_encrypt_block(key, bytes(a ^ b for a, b in zip(iv, data[offset:offset + 16])))
        result += iv
    return result


# The random numbers of iosc: a counter that is encrypted with a key that is different on every boot
class RandomGenerator:
    IV = b'\1' + bytes(15)

    def __init__(self, console_seed, boot_count):
        self.key = aes_cbc_encrypt(console_seed, self.IV, boot_count.to_bytes(16, 'big'))
        self.counter = 0

    def randbytes(self, size):
        blocks = (size + 15) // 16
        data = b''.join((self.counter + i + 1).to_bytes(16, 'big') for i in range(blocks))
        self.counter += blocks
        return aes_cbc_encrypt(self.key, self.IV, data)[:size]


def self_test():
    assert is_on_curve(G) and point_multiply(N, G) == INFINITY
    digest = hashlib.sha1(b'StarStruck').digest()
    r, s = ecdsa_sign(digest, 0x1234567, 0x89ABCDEF)
    public_key = point_multiply(0x1234567, G)
    assert is_on_curve(public_key) and ecdsa_verify(digest, public_key, r, s)
    assert not ecdsa_verify(digest, public_key, r, s ^ 1)
    # the example of FIPS 197
    key = bytes(range(16))
    assert aes_encrypt_block(key, bytes(i * 0x11 for i in range(16))).hex() == '69c4e0d86a7b0430d8cdb78070b4c55a'


self_test()
