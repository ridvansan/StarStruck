/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	software_engines - what the aes and sha engines of the Wii do, in software

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>

#include "runtime/software_engines.h"

#define AES_ROUNDS 10

typedef u8 RoundKeys[AES_ROUNDS + 1][sizeof(AESBlock)];

static u8 SBox[0x100];
static u8 InverseSBox[0x100];

static u8 Double(u8 value)
{
	return (u8)(value << 1 ^ ((value & 0x80) != 0 ? 0x1B : 0));
}

static u8 Multiply(u8 a, u8 b)
{
	u8 result = 0;
	for (; b != 0; b >>= 1, a = Double(a))
		if (b & 1)
			result ^= a;

	return result;
}

// the inverse of every number, then the affine transformation. 3 generates all numbers of the field, 0xF6 is its inverse
static void InitTables(void)
{
	u8 value = 1;
	u8 inverse = 1;
	do
	{
		value = Multiply(value, 3);
		inverse = Multiply(inverse, 0xF6);
		const u32 doubled = (u32)inverse | (u32)inverse << 8;
		SBox[value] = (u8)(0x63 ^ inverse ^ doubled >> 7 ^ doubled >> 6 ^ doubled >> 5 ^ doubled >> 4);
	}
	while (value != 1);

	SBox[0] = 0x63;
	for (u32 index = 0; index < sizeof(SBox); index++) InverseSBox[SBox[index]] = (u8)index;
}

static void ExpandKey(const AESBlock key, RoundKeys keys)
{
	u8 constant = 1;
	if (SBox[0] == 0)
		InitTables();

	memcpy(keys[0], key, sizeof(AESBlock));
	for (u32 round = 1; round <= AES_ROUNDS; round++)
	{
		const u8* previous = keys[round - 1];
		for (u32 index = 0; index < 4; index++)
			keys[round][index] = previous[index] ^ SBox[previous[12 + (index + 1) % 4]];

		keys[round][0] ^= constant;
		constant = Double(constant);
		for (u32 index = 4; index < sizeof(AESBlock); index++)
			keys[round][index] = previous[index] ^ keys[round][index - 4];
	}
}

static void AddKey(AESBlock block, const AESBlock key)
{
	for (u32 index = 0; index < sizeof(AESBlock); index++) block[index] ^= key[index];
}

// shiftDirection is 1 to encrypt and 3 to decrypt
static void ReplaceAndShift(AESBlock block, const u8* box, u32 shiftDirection)
{
	AESBlock result;
	for (u32 column = 0; column < 4; column++)
		for (u32 row = 0; row < 4; row++)
			result[column * 4 + row] = box[block[(column + row * shiftDirection) % 4 * 4 + row]];

	memcpy(block, result, sizeof(result));
}

static void MixColumns(AESBlock block, const u8 factors[4])
{
	AESBlock result;
	for (u32 index = 0; index < sizeof(AESBlock); index++)
	{
		result[index] = 0;
		for (u32 row = 0; row < 4; row++)
			result[index] ^= Multiply(block[(index & ~3u) + row], factors[(row - index) & 3]);
	}

	memcpy(block, result, sizeof(result));
}

static void EncryptBlock(const RoundKeys keys, AESBlock block)
{
	const u8 factors[4] = { 2, 3, 1, 1 };

	AddKey(block, keys[0]);
	for (u32 round = 1; round <= AES_ROUNDS; round++)
	{
		ReplaceAndShift(block, SBox, 1);
		if (round != AES_ROUNDS)
			MixColumns(block, factors);
		AddKey(block, keys[round]);
	}
}

static void DecryptBlock(const RoundKeys keys, AESBlock block)
{
	const u8 factors[4] = { 14, 11, 13, 9 };

	for (u32 round = AES_ROUNDS; round > 0; round--)
	{
		AddKey(block, keys[round]);
		if (round != AES_ROUNDS)
			MixColumns(block, factors);
		ReplaceAndShift(block, InverseSBox, 3);
	}
	AddKey(block, keys[0]);
}

void SoftwareAesEncrypt(const AESBlock key, AESBlock iv, const void* data, u32 size, void* output)
{
	RoundKeys keys;
	ExpandKey(key, keys);
	for (u32 offset = 0; offset < size; offset += sizeof(AESBlock))
	{
		AddKey(iv, (const u8*)data + offset);
		EncryptBlock(keys, iv);
		memcpy((u8*)output + offset, iv, sizeof(AESBlock));
	}
}

void SoftwareAesDecrypt(const AESBlock key, AESBlock iv, const void* data, u32 size, void* output)
{
	RoundKeys keys;
	AESBlock encrypted;
	AESBlock block;
	ExpandKey(key, keys);
	for (u32 offset = 0; offset < size; offset += sizeof(AESBlock))
	{
		memcpy(encrypted, (const u8*)data + offset, sizeof(encrypted));
		memcpy(block, encrypted, sizeof(block));
		DecryptBlock(keys, block);
		AddKey(block, iv);
		memcpy((u8*)output + offset, block, sizeof(block));
		memcpy(iv, encrypted, sizeof(encrypted));
	}
}

static u32 RotateLeft(u32 value, u32 count)
{
	return value << count | value >> (32 - count);
}

static void HashBlock(u32 states[SHA_NUM_WORDS], const u8* block)
{
	u32 words[80];
	u32 a = states[0], b = states[1], c = states[2], d = states[3], e = states[4];

	memcpy(words, block, SHA_BLOCK_SIZE);
	for (u32 index = 16; index < 80; index++)
		words[index] = RotateLeft(words[index - 3] ^ words[index - 8] ^ words[index - 14] ^ words[index - 16], 1);

	for (u32 index = 0; index < 80; index++)
	{
		u32 mixed;
		if (index < 20)
			mixed = ((b & c) | (~b & d)) + 0x5A827999;
		else if (index < 40)
			mixed = (b ^ c ^ d) + 0x6ED9EBA1;
		else if (index < 60)
			mixed = ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDC;
		else
			mixed = (b ^ c ^ d) + 0xCA62C1D6;

		mixed += RotateLeft(a, 5) + e + words[index];
		e = d;
		d = c;
		c = RotateLeft(b, 30);
		b = a;
		a = mixed;
	}

	states[0] += a;
	states[1] += b;
	states[2] += c;
	states[3] += d;
	states[4] += e;
}

void SoftwareSha1(ShaContext* context, ShaCommandType command, const void* data, u32 size, FinalShaHash hash)
{
	const u32 initialStates[SHA_NUM_WORDS] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
	// the context is packed
	u32 states[SHA_NUM_WORDS];
	u8 lastBlocks[SHA_BLOCK_SIZE * 2] = { 0 };

	if (command == InitShaState)
	{
		memcpy(context->ShaStates, initialStates, sizeof(initialStates));
		context->Length = 0;
	}

	memcpy(states, context->ShaStates, sizeof(states));
	context->Length += size * 8;
	for (; size >= SHA_BLOCK_SIZE; size -= SHA_BLOCK_SIZE, data = (const u8*)data + SHA_BLOCK_SIZE)
		HashBlock(states, data);

	if (command == FinalizeShaState)
	{
		const u32 lastSize = size + 9 > SHA_BLOCK_SIZE ? SHA_BLOCK_SIZE * 2 : SHA_BLOCK_SIZE;
		const u64 length = context->Length;
		memcpy(lastBlocks, data, size);
		lastBlocks[size] = 0x80;
		memcpy(lastBlocks + lastSize - sizeof(length), &length, sizeof(length));
		HashBlock(states, lastBlocks);
		if (lastSize > SHA_BLOCK_SIZE)
			HashBlock(states, lastBlocks + SHA_BLOCK_SIZE);
		memcpy(hash, states, sizeof(states));
	}

	memcpy(context->ShaStates, states, sizeof(states));
}
