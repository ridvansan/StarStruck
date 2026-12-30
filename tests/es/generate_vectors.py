#	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
#	generate_vectors - writes certificates, tickets, tmds and contents for the tests of ES as a C header
#
#	Copyright (C) 2026	DacoTaco
#
# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt

# usage: PYTHONPATH=crypto generate_vectors.py output.h
# Everything is signed with keys that only exist in this test. The numbers are random but always the same

import hashlib
import random
import struct
import sys

import reference as ref
from vector_tools import certificate_body, data, ecc_key, ecdsa_sign, name, rsa_sign, write_header

OPTIONAL, SHARED = 0x4000, 0x8000
# what mock_console.c has in its fuses
COMMON_KEYS = (b'\x11' * 16, b'\x44' * 16)
CONSOLE_ID = 0x12AB34CD
BOOT2_VERSION = 4
LIMIT_COUNT = 8

rng = random.Random(0x4553)
lines = []


def add_array(label, value):
    lines.append('static const u8 %s[] ALIGNED(0x40) = %s;' % (label, data(value)))


def add(label, value):
    add_array(label + 'Data', value)
    lines.append('const TestData %s = { %sData, sizeof(%sData) };' % (label, label, label))


class Signer:
    def __init__(self, bits=2048):
        self.modulus, self.private_exponent = ref.make_rsa_key(bits, rng)

    def sign(self, body):
        return rsa_sign(body, self.modulus, self.private_exponent)


root, ca, cp, xs = Signer(4096), Signer(), Signer(), Signer()
ms_private, ng_private = rng.randrange(1, ref.N), rng.randrange(1, ref.N)
ng_public = ref.point_multiply(ng_private, ref.G)
ca_certificate = root.sign(certificate_body('Root', 'CA00000001', 0x5BFA7D5C, ca.modulus))
cp_certificate = ca.sign(certificate_body('Root-CA00000001', 'CP00000004', 0xF1B8A064, cp.modulus))
xs_certificate = ca.sign(certificate_body('Root-CA00000001', 'XS00000003', 0xF1B89FD1, xs.modulus))
ms_certificate = ca.sign(certificate_body('Root-CA00000001', 'MS00000002', 0x71E2F5B4, ref.point_multiply(ms_private, ref.G)))
ng_certificate = ecdsa_sign(certificate_body('Root-CA00000001-MS00000002', 'NG12ab34cd', 0x6AAB8C59, ng_public), ms_private,
                            rng.getrandbits(233))


class Content:
    def __init__(self, content_id, index, plain, kind=0):
        self.id, self.index, self.plain, self.kind = content_id, index, plain, kind | 1


def make_tmd(title, version, contents, ios=(1, 58), flags=0, group=0x3031, rights=0, minor=0, ipc_mask=bytes(12)):
    body = (name('Root-CA00000001-CP00000004') + bytes(4) + struct.pack('>4IIH', *ios, *title, flags, group)
            + bytes(2 + 2 + 16 + 12) + ipc_mask + bytes(18) + struct.pack('>I4H', rights, version, len(contents), 0, minor))
    for content in contents:
        body += struct.pack('>IHHQ', content.id, content.index, content.kind, len(content.plain))
        body += hashlib.sha1(content.plain).digest()
    return cp.sign(body)


def make_ticket(title, ticket_id, title_key, limits=(), permitted=(0, 0), can_export=0, key_index=0, console=False,
                version=0, extra=b'', signer=None, issuer='XS00000003'):
    signer = signer or xs

    def make_body(server_key, stored_key):
        return (name('Root-CA00000001-' + issuer) + server_key + bytes((version, 0, 0)) + stored_key + b'\0'
                + struct.pack('>QI2IHHIIBB', ticket_id, CONSOLE_ID if console else 0, *title, 0xFFFF, 0, *permitted,
                              can_export, key_index)
                + bytes(0x30) + b'\xff' * 0x40 + bytes(2)
                + b''.join(struct.pack('>2I', *limit) for limit in limits).ljust(LIMIT_COUNT * 8, b'\0') + extra)

    stored_key = ref.aes_cbc_encrypt(COMMON_KEYS[key_index], struct.pack('>2I', *title) + bytes(8), title_key)
    if not console:
        return signer.sign(make_body(bytes(60), stored_key))

    # the shop signs the ticket first, after that it encrypts the title key for one console
    server_private = rng.randrange(1, ref.N)
    server_key = ecc_key(ref.point_multiply(server_private, ref.G))
    shared_key = hashlib.sha1(ref.point_multiply(server_private, ng_public)[0].to_bytes(30, 'big')).digest()[:16]
    ticket = bytearray(signer.sign(make_body(server_key, stored_key)))
    ticket[0x1BF:0x1CF] = ref.aes_cbc_encrypt(shared_key, struct.pack('>Q', ticket_id) + bytes(8), stored_key)
    return bytes(ticket)


def add_title(label, title, tmd, contents, title_key, ticket=None):
    rows = []
    for content in contents:
        padded = content.plain.ljust(len(content.plain) + 15 & ~15, b'\0')
        encrypted = ref.aes_cbc_encrypt(title_key, content.index.to_bytes(2, 'big') + bytes(14), padded)
        names = ['%sContent%d%s' % (label, content.index, kind) for kind in ('', 'Encrypted')]
        add_array(names[0], content.plain)
        add_array(names[1], encrypted)
        rows.append('\t{ 0x%08X, { %s, sizeof(%s) }, { %s, sizeof(%s) } },' % (content.id, *(n for n in names for _ in (0, 1))))
    lines.extend(['static const TestContent %sContents[] = {' % label] + rows + ['};'])
    add_array(label + 'Tmd', tmd)
    add_array(label + 'Ticket', ticket or b'\0')
    lines.append('const TestTitle %s = { { 0x%08X, 0x%08X }, { %sTmd, sizeof(%sTmd) }, { %sTicket, %d }, %sContents, %d };\n' % (
        label, *title, label, label, label, len(ticket or b''), label, len(contents)))


def add_simple_title(label, title, version, contents, ticket_options={}, **tmd_options):
    title_key = rng.randbytes(16)
    ticket = make_ticket(title, rng.getrandbits(63), title_key, **ticket_options)
    add_title(label, title, make_tmd(title, version, contents, **tmd_options), contents, title_key, ticket)
    return title_key


add('RootModulus', root.modulus.to_bytes(0x200, 'big'))
add('NgPrivateKey', ng_private.to_bytes(30, 'big'))
add('NgSignature', ng_certificate[4:64])
add('Certificates', xs_certificate + ca_certificate + cp_certificate)
add('CaCertificate', ca_certificate)
add('CpCertificate', cp_certificate)
add('XsCertificate', xs_certificate)
add('MsCertificate', ms_certificate)
add('NgCertificate', ng_certificate)

shared_font, shared_sound = rng.randbytes(0x123), rng.randbytes(0x4567)

# an IOS, and one that needs a newer boot2
ios = (1, 58)
ios_contents = [Content(0, 0, rng.randbytes(0x100)), Content(1, 1, rng.randbytes(0x40)), Content(2, 2, shared_font, SHARED),
                Content(3, 3, rng.randbytes(0x21))]
add_simple_title('Ios', ios, 0x1820, ios_contents, ios=(0, BOOT2_VERSION))
add_title('IosForNewBoot2', ios, make_tmd(ios, 0x1821, ios_contents[:1], ios=(0, BOOT2_VERSION + 1)), ios_contents[:1], bytes(16))

# minor version numbers count for the system menu
menu, menu_contents = (1, 2), [Content(0x10, 0, rng.randbytes(0x80)), Content(0x11, 1, shared_font, SHARED)]
menu_key = add_simple_title('SystemMenu', menu, 0x0201, menu_contents, group=1)
add_title('OlderSystemMenu', menu, make_tmd(menu, 0x0200, menu_contents[:1], group=1), menu_contents[:1], menu_key)

bc_contents = [Content(0, 0, rng.randbytes(0x40))]
add_simple_title('Bc', (1, 0x100), 6, bc_contents, ios=(0, 0))

# a channel with a size for every case: less than a block, no whole number of blocks and more than the buffer of ES
channel = (0x00010001, 0x54455354)
channel_contents = [Content(0, 0, rng.randbytes(100)), Content(1, 1, shared_sound, SHARED),
                    Content(2, 2, rng.randbytes(0x40), OPTIONAL), Content(3, 3, rng.randbytes(5))]
channel_key = add_simple_title('Channel', channel, 0x0105, channel_contents, rights=3, ipc_mask=bytes(range(1, 13)))
# a content that changes has to get another id. When the update is interrupted the old tmd comes back, but not a content that was replaced
new_contents = [Content(4, 0, rng.randbytes(0x4810)), Content(1, 1, shared_sound, SHARED), Content(5, 2, rng.randbytes(0x20))]
add_title('NewChannel', channel, make_tmd(channel, 0x0200, new_contents), new_contents, channel_key)
# only the major version counts for this one
add_title('OldChannel', channel, make_tmd(channel, 0x0100, channel_contents[:1]), channel_contents[:1], channel_key)
bad_content = Content(0, 0, rng.randbytes(0x60))
bad_tmd = make_tmd(channel, 0x0300, [bad_content])
bad_content.plain = bytes([bad_content.plain[0] ^ 1]) + bad_content.plain[1:]
add_title('BrokenChannel', channel, bad_tmd, [bad_content], channel_key)

add('SecondChannelTicket', make_ticket(channel, 0x1111, channel_key, limits=[(1, 60), (3, 5)]))
# the signature is good, but only the certificate for tickets can make tickets
add('TicketOfCp', make_ticket(channel, 0x4444, channel_key, signer=cp, issuer='CP00000004'))
add('ConsoleTicket', make_ticket(channel, 0x2222, channel_key, console=True))
# the size is only for what is behind the first version
add('Version1Ticket', make_ticket(channel, 0x3333, channel_key, version=1,
                                    extra=struct.pack('>HHIIHHI', 1, 0x14, 0x34, 0x14, 1, 0x14, 0) + rng.randbytes(0x20)))

# the ticket can be given to the channel, and the data can be streamed
data_contents = [Content(0, 0, rng.randbytes(0x30))]
add_simple_title('Data', (0x00010004, 0x44415441), 0x0100, data_contents, flags=4,
                 ticket_options=dict(permitted=(0x54455354, 0), can_export=5, key_index=1))
# exports of these use a key of zeroes
add_simple_title('Dlc', (0x00010005, 0x735A4101), 0x0100, [Content(0, 0, rng.randbytes(0x41))], flags=0x18)

# 90 seconds or 2 launches
add_simple_title('Demo', (0x00010001, 0x44454D4F), 0x0100, [Content(0, 0, rng.randbytes(0x20))],
                 ticket_options=dict(limits=[(4, 2), (1, 90)]))

disc_contents = [Content(0, 0, rng.randbytes(0x20)), Content(1, 1, rng.randbytes(0x20))]
add_simple_title('Disc', (0x00010000, 0x52414243), 0x0100, disc_contents, rights=1, ipc_mask=b'\xd1' * 12)

write_header(sys.argv[1], lines)
