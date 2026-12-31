/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	armsim - runs a test program that was compiled for Starlet on the build machine

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

// A big-endian ARMv5TE interpreter: the ARM and thumb instructions gcc uses for C code, without an MMU, coprocessors or other
// processor modes. Unknown instructions, unaligned and out of range accesses stop the program with an error, because Starlet
// would not do what the C code meant either.
//
// The program talks to the simulator with "svc 0xAB", the same syscall IOS uses to print. r0 is the command, see tests/runtime/test.h

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEMORY_SIZE      0x01000000u
// the registers of the hardware are just memory here, a test can look at what was written
#define REGISTERS_START  0x0D000000u
#define REGISTERS_SIZE   0x00900000u
// the memory of the kernel for the usb modules
#define USB_MEMORY_START 0x13870000u
#define USB_MEMORY_SIZE  0x00030000u
// The usb controllers (/dev/usb/oh0 at 0x0D050000 and /dev/usb/oh1 at 0x0D060000): most of their registers set or clear bits.
// A test that plays the controller uses the +0x8000 shadow address, where they are plain memory.
#define OHCI0_REGISTERS  0x0D050000u
#define OHCI1_REGISTERS  0x0D060000u
#define OHCI_SIZE        0x00000200u
#define OHCI_SHADOW_OFF  0x00008000u
// The sha engine works as soon as its command is written
#define SHA_REGISTERS    0x0D030000u
#define SHA_EXECUTE      0x80000000u
#define MAX_INSTRUCTIONS 20000000000ull

enum
{
	SP = 13,
	LR = 14,
	PC = 15
};

enum
{
	CommandPrint = 0x04,
	CommandExit = 0x18,
	CommandResetStackUse = 0x100,
	CommandGetStackUse = 0x101,
	CommandGetInstructionCount = 0x102,
	CommandIsPart = 0x103,
};

static uint8_t memory[MEMORY_SIZE];
static uint8_t registers[REGISTERS_SIZE];
static uint8_t usbMemory[USB_MEMORY_SIZE];
static uint32_t regs[16];
static bool flagN, flagZ, flagC, flagV, thumb;
static uint32_t instructionAddress;
static uint64_t instructionCount;
static uint32_t stackStart, lowestStack;
// the part of the test to run, NULL for all of them
static const char* part;

static void Fail(const char* format, ...)
{
	va_list args;
	va_start(args, format);
	fflush(stdout);
	fprintf(stderr, "armsim: ");
	vfprintf(stderr, format, args);
	fprintf(stderr, " at 0x%08x (%s), lr 0x%08x\n", instructionAddress, thumb ? "thumb" : "arm", regs[LR]);
	va_end(args);
	exit(3);
}

static uint32_t OhciBaseForAddress(uint32_t address)
{
	if (address >= OHCI0_REGISTERS && address < OHCI0_REGISTERS + OHCI_SIZE)
		return OHCI0_REGISTERS;
	if (address >= OHCI1_REGISTERS && address < OHCI1_REGISTERS + OHCI_SIZE)
		return OHCI1_REGISTERS;
	return 0;
}

static uint8_t* Access(uint32_t address, uint32_t size)
{
	if ((address & (size - 1)) != 0)
		Fail("unaligned %u byte access to 0x%08x", size, address);
	if (OhciBaseForAddress(address) != 0)
	{
		if (size != 4)
			Fail("%u byte access to the usb register 0x%08x", size, address);
		address += OHCI_SHADOW_OFF;
	}
	if (address >= REGISTERS_START && address < REGISTERS_START + REGISTERS_SIZE)
		return &registers[address - REGISTERS_START];
	if (address >= USB_MEMORY_START && address < USB_MEMORY_START + USB_MEMORY_SIZE)
		return &usbMemory[address - USB_MEMORY_START];
	// the first page is left out to catch NULL pointers
	if (address < 0x1000 || address >= MEMORY_SIZE)
		Fail("access to 0x%08x", address);
	return &memory[address];
}

static uint32_t Load32(uint32_t address)
{
	const uint8_t* bytes = Access(address, 4);
	return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3];
}

static uint32_t Load16(uint32_t address)
{
	const uint8_t* bytes = Access(address, 2);
	return (uint32_t)bytes[0] << 8 | bytes[1];
}

static uint32_t Load8(uint32_t address)
{
	return *Access(address, 1);
}

static uint32_t ChangeOhciRegister(uint32_t address, uint32_t value);
static void RunShaEngine(uint32_t command);

static void Store32(uint32_t address, uint32_t value)
{
	if (OhciBaseForAddress(address) != 0)
		value = ChangeOhciRegister(address, value);

	uint8_t* bytes = Access(address, 4);
	bytes[0] = (uint8_t)(value >> 24);
	bytes[1] = (uint8_t)(value >> 16);
	bytes[2] = (uint8_t)(value >> 8);
	bytes[3] = (uint8_t)value;

	if (address == SHA_REGISTERS && (value & SHA_EXECUTE) != 0)
		RunShaEngine(value);
}

static uint32_t RotateLeft(uint32_t value, uint32_t count)
{
	return value << count | value >> (32 - count);
}

// Adds blocks of 64 bytes to the hash in the registers
static void RunShaEngine(uint32_t command)
{
	const uint32_t source = SHA_REGISTERS + 4, hash = SHA_REGISTERS + 8;
	const uint32_t constants[4] = { 0x5A827999, 0x6ED9EBA1, 0x8F1BBCDC, 0xCA62C1D6 };
	uint32_t address = Load32(source);
	uint32_t words[80];

	for (uint32_t blocks = (command & 0x3FF) + 1; blocks > 0; blocks--, address += 64)
	{
		uint32_t states[5];
		for (uint32_t index = 0; index < 5; index++) states[index] = Load32(hash + index * 4);
		for (uint32_t index = 0; index < 80; index++)
			words[index] =
			    index < 16 ?
			        Load32(address + index * 4) :
			        RotateLeft(words[index - 3] ^ words[index - 8] ^ words[index - 14] ^ words[index - 16], 1);

		for (uint32_t index = 0; index < 80; index++)
		{
			const uint32_t b = states[1], c = states[2], d = states[3];
			const uint32_t mixed = index / 20 == 0 ? (b & c) | (~b & d) :
			                       index / 20 == 2 ? (b & c) | (b & d) | (c & d) :
			                                         b ^ c ^ d;
			const uint32_t next = RotateLeft(states[0], 5) + mixed + states[4] + constants[index / 20] + words[index];
			states[4] = d;
			states[3] = c;
			states[2] = RotateLeft(b, 30);
			states[1] = states[0];
			states[0] = next;
		}
		for (uint32_t index = 0; index < 5; index++)
			Store32(hash + index * 4, Load32(hash + index * 4) + states[index]);
	}
	Store32(source, address);
	Store32(SHA_REGISTERS, command & ~SHA_EXECUTE);
}

// The new content of a register of the usb controller after writing the value, see chapter 7 of the OHCI specification
static uint32_t ChangeOhciRegister(uint32_t address, uint32_t value)
{
	enum
	{
		CommandStatus = 0x08,
		InterruptStatus = 0x0C,
		InterruptEnable = 0x10,
		InterruptDisable = 0x14,
		PortStatus = 0x54,

		PortConnected = 0x01,
		PortEnabled = 0x02,
		PortSuspended = 0x04,
		PortResume = 0x08,
		PortReset = 0x10,
		PortPower = 0x100,
		PortConnectChange = 0x10000,
		PortChanges = 0x1F0000,
	};

	const uint32_t base = OhciBaseForAddress(address);
	const uint32_t controller = base + OHCI_SHADOW_OFF;
	const uint32_t resume = controller + OHCI_SIZE;
	const uint32_t offset = address - base;
	uint32_t content = Load32(address);

	switch (offset)
	{
		case CommandStatus:
			return content | value;
		case InterruptStatus:
			return content & ~value;
		case InterruptEnable:
		case InterruptDisable:
			// both show the same mask
			content = offset == InterruptEnable ? content | value : content & ~value;
			Store32(controller + (offset ^ InterruptEnable ^ InterruptDisable), content);
			return content;
		default:
			if (offset < PortStatus)
				return value;
	}

	content &= ~(value & PortChanges);
	if (value & PortConnected)
		content &= ~(uint32_t)PortEnabled;
	if ((value & PortResume) && (content & PortSuspended))
		Store32(resume + offset - PortStatus, 1);
	if (value & (PortEnabled | PortSuspended | PortReset))
		content |= content & PortConnected ? value & (PortEnabled | PortSuspended | PortReset) : PortConnectChange;
	return content | (value & PortPower);
}

static void Store16(uint32_t address, uint32_t value)
{
	uint8_t* bytes = Access(address, 2);
	bytes[0] = (uint8_t)(value >> 8);
	bytes[1] = (uint8_t)value;
}

static void Store8(uint32_t address, uint32_t value)
{
	*Access(address, 1) = (uint8_t)value;
}

static void Exchange(uint32_t address)
{
	thumb = (address & 1) != 0;
	regs[PC] = address & (thumb ? ~1u : ~3u);
}

static void SetNZ(uint32_t value)
{
	flagN = value >> 31;
	flagZ = value == 0;
}

static uint32_t Add(uint32_t a, uint32_t b, uint32_t carry, bool setFlags)
{
	const uint64_t sum = (uint64_t)a + b + carry;
	const uint32_t result = (uint32_t)sum;
	if (setFlags)
	{
		SetNZ(result);
		flagC = (sum >> 32) != 0;
		flagV = ((a ^ result) & (b ^ result)) >> 31;
	}
	return result;
}

static uint32_t Subtract(uint32_t a, uint32_t b, bool setFlags)
{
	return Add(a, ~b, 1, setFlags);
}

enum
{
	LSL,
	LSR,
	ASR,
	ROR
};

// amount is the real number of bits, the special meanings of 0 in immediate shifts are handled by the callers
static uint32_t Shift(uint32_t type, uint32_t value, uint32_t amount, bool* carry)
{
	if (amount == 0)
		return value;

	switch (type)
	{
		case LSL:
			*carry = amount <= 32 && (value >> (32 - amount) & 1);
			return amount < 32 ? value << amount : 0;
		case LSR:
			*carry = amount <= 32 && (value >> (amount - 1) & 1);
			return amount < 32 ? value >> amount : 0;
		case ASR:
			if (amount > 31)
			{
				*carry = value >> 31;
				return *carry ? 0xFFFFFFFF : 0;
			}
			*carry = value >> (amount - 1) & 1;
			return (uint32_t)((int32_t)value >> amount);
		default:
			amount &= 31;
			if (amount != 0)
				value = value >> amount | value << (32 - amount);
			*carry = value >> 31;
			return value;
	}
}

static bool CheckCondition(uint32_t condition)
{
	bool result;
	switch (condition >> 1)
	{
		case 0:
			result = flagZ;
			break;
		case 1:
			result = flagC;
			break;
		case 2:
			result = flagN;
			break;
		case 3:
			result = flagV;
			break;
		case 4:
			result = flagC && !flagZ;
			break;
		case 5:
			result = flagN == flagV;
			break;
		case 6:
			result = !flagZ && flagN == flagV;
			break;
		default:
			return true;
	}
	return result != (condition & 1);
}

static bool IsPart(uint32_t name)
{
	if (part == NULL)
		return true;

	uint32_t length = 0;
	while (part[length] != 0 && Load8(name + length) == (uint8_t)part[length]) length++;
	return part[length] == 0 && Load8(name + length) == 0;
}

static void HandleSvc(uint32_t number)
{
	if (number != 0xAB)
		Fail("unknown svc 0x%x", number);

	switch (regs[0])
	{
		case CommandPrint:
			for (uint32_t address = regs[1]; Load8(address) != 0; address++) putchar((int)Load8(address));
			break;
		case CommandExit:
			fflush(stdout);
			exit((int)regs[1]);
		case CommandResetStackUse:
			stackStart = lowestStack = regs[SP];
			break;
		case CommandGetStackUse:
			regs[0] = stackStart - lowestStack;
			break;
		case CommandGetInstructionCount:
			regs[0] = (uint32_t)(instructionCount / 1000);
			break;
		case CommandIsPart:
			regs[0] = IsPart(regs[1]);
			break;
		default:
			Fail("unknown command 0x%x", regs[0]);
	}
}

static uint32_t LoadHalfwordOrSigned(uint32_t address, uint32_t type)
{
	switch (type)
	{
		case 1:
			return Load16(address);
		case 2:
			return (uint32_t)(int32_t)(int8_t)Load8(address);
		default:
			return (uint32_t)(int32_t)(int16_t)Load16(address);
	}
}

static void DataProcessing(uint32_t op, uint32_t a, uint32_t b, uint32_t destination, bool setFlags, bool shiftCarry)
{
	uint32_t result;
	const bool logical = op < 2 || op == 8 || op == 9 || op >= 12;

	switch (op)
	{
		case 0:
		case 8:
			result = a & b;
			break;
		case 1:
		case 9:
			result = a ^ b;
			break;
		case 2:
		case 10:
			result = Subtract(a, b, setFlags);
			break;
		case 3:
			result = Subtract(b, a, setFlags);
			break;
		case 4:
		case 11:
			result = Add(a, b, 0, setFlags);
			break;
		case 5:
			result = Add(a, b, flagC, setFlags);
			break;
		case 6:
			result = Add(a, ~b, flagC, setFlags);
			break;
		case 7:
			result = Add(b, ~a, flagC, setFlags);
			break;
		case 12:
			result = a | b;
			break;
		case 13:
			result = b;
			break;
		case 14:
			result = a & ~b;
			break;
		default:
			result = ~b;
			break;
	}

	if (logical && setFlags)
	{
		SetNZ(result);
		flagC = shiftCarry;
	}

	if (op >= 8 && op <= 11)
		return;

	if (destination == PC && setFlags)
		Fail("return from exception");
	regs[destination] = result;
	if (destination == PC)
		regs[PC] &= ~3u;
}

static void StepArm(void)
{
	const uint32_t code = Load32(regs[PC]);
	const uint32_t rn = code >> 16 & 15, rd = code >> 12 & 15, rs = code >> 8 & 15, rm = code & 15;
	const bool setFlags = code >> 20 & 1;
	uint32_t readPc[16];

	regs[PC] += 4;
	if (code >> 28 == 15)
	{
		if ((code & 0xFE000000) != 0xFA000000)
			Fail("unknown instruction 0x%08x", code);
		regs[LR] = regs[PC];
		Exchange((regs[PC] + 4 + (uint32_t)((int32_t)(code << 8) >> 6) + (code >> 23 & 2)) | 1);
		return;
	}
	if (!CheckCondition(code >> 28))
		return;

	// the program counter reads as the address of the instruction + 8
	memcpy(readPc, regs, sizeof(regs));
	readPc[PC] += 4;

	if ((code & 0x0FFFFFD0) == 0x012FFF10)
	{
		if (code & 0x20)
			regs[LR] = regs[PC];
		Exchange(readPc[rm]);
	}
	else if ((code & 0x0FFF0FF0) == 0x016F0F10)
		regs[rd] = readPc[rm] == 0 ? 32 : (uint32_t)__builtin_clz(readPc[rm]);
	else if ((code & 0x0FC000F0) == 0x00000090)
	{
		regs[rn] = regs[rm] * regs[rs] + (code >> 21 & 1 ? regs[rd] : 0);
		if (setFlags)
			SetNZ(regs[rn]);
	}
	else if ((code & 0x0F8000F0) == 0x00800090)
	{
		uint64_t result = code >> 22 & 1 ? (uint64_t)((int64_t)(int32_t)regs[rm] * (int32_t)regs[rs]) :
		                                   (uint64_t)regs[rm] * regs[rs];
		if (code >> 21 & 1)
			result += (uint64_t)regs[rn] << 32 | regs[rd];
		regs[rd] = (uint32_t)result;
		regs[rn] = (uint32_t)(result >> 32);
		if (setFlags)
		{
			flagN = result >> 63;
			flagZ = result == 0;
		}
	}
	else if ((code & 0x0E000090) == 0x00000090 && (code & 0x60) != 0)
	{
		const uint32_t offset = code >> 22 & 1 ? (rs << 4 | rm) : regs[rm];
		const uint32_t moved = code >> 23 & 1 ? readPc[rn] + offset : readPc[rn] - offset;
		const uint32_t address = code >> 24 & 1 ? moved : readPc[rn];
		const uint32_t type = code >> 5 & 3;
		const uint32_t stored[2] = { readPc[rd], regs[(rd + 1) & 15] };

		if (!(code >> 24 & 1) || (code >> 21 & 1))
			regs[rn] = moved;
		if (code >> 20 & 1)
			regs[rd] = LoadHalfwordOrSigned(address, type);
		else if (type == 1)
			Store16(address, stored[0]);
		else if (type == 2)
		{
			regs[rd] = Load32(address);
			regs[rd + 1] = Load32(address + 4);
		}
		else
		{
			Store32(address, stored[0]);
			Store32(address + 4, stored[1]);
		}
	}
	else if ((code & 0x0C000000) == 0)
	{
		const uint32_t op = code >> 21 & 15;
		bool carry = flagC;
		uint32_t operand;

		if (op >= 8 && op <= 11 && !setFlags)
			Fail("unknown instruction 0x%08x", code);
		if (code >> 25 & 1)
		{
			operand = code & 0xFF;
			if (rs != 0)
				operand = Shift(ROR, operand, rs * 2, &carry);
		}
		else if (code >> 4 & 1)
			operand = Shift(code >> 5 & 3, readPc[rm], regs[rs] & 0xFF, &carry);
		else
		{
			uint32_t amount = code >> 7 & 31;
			const uint32_t type = code >> 5 & 3;
			if (amount == 0 && type == ROR)
			{
				operand = (uint32_t)flagC << 31 | readPc[rm] >> 1;
				carry = readPc[rm] & 1;
			}
			else
				operand = Shift(type, readPc[rm], amount == 0 && type != LSL ? 32 : amount, &carry);
		}
		DataProcessing(op, readPc[rn], operand, rd, setFlags, carry);
	}
	else if ((code & 0x0C000000) == 0x04000000)
	{
		uint32_t offset = code & 0xFFF;
		bool carry = flagC;
		if (code >> 25 & 1)
		{
			const uint32_t amount = code >> 7 & 31, type = code >> 5 & 3;
			if ((code & 0x10) || (amount == 0 && type == ROR))
				Fail("unknown instruction 0x%08x", code);
			offset = Shift(type, regs[rm], amount == 0 && type != LSL ? 32 : amount, &carry);
		}

		const uint32_t moved = code >> 23 & 1 ? readPc[rn] + offset : readPc[rn] - offset;
		const uint32_t address = code >> 24 & 1 ? moved : readPc[rn];
		const uint32_t stored = readPc[rd];
		if (!(code >> 24 & 1) || (code >> 21 & 1))
			regs[rn] = moved;
		if (!(code >> 20 & 1))
			code >> 22 & 1 ? Store8(address, stored) : Store32(address, stored);
		else
		{
			const uint32_t value = code >> 22 & 1 ? Load8(address) : Load32(address);
			if (rd == PC)
				Exchange(value);
			else
				regs[rd] = value;
		}
	}
	else if ((code & 0x0E000000) == 0x08000000)
	{
		const uint32_t count = (uint32_t)__builtin_popcount(code & 0xFFFF);
		const bool up = code >> 23 & 1, before = code >> 24 & 1;
		uint32_t address = up ? regs[rn] : regs[rn] - count * 4;
		const uint32_t moved = up ? regs[rn] + count * 4 : regs[rn] - count * 4;

		if (code >> 22 & 1)
			Fail("unknown instruction 0x%08x", code);
		if (before == up)
			address += 4;
		if (code >> 21 & 1)
			regs[rn] = moved;
		for (uint32_t index = 0; index < 16; index++)
		{
			if (!(code >> index & 1))
				continue;
			if (!(code >> 20 & 1))
				Store32(address, readPc[index]);
			else if (index == PC)
				Exchange(Load32(address));
			else
				regs[index] = Load32(address);
			address += 4;
		}
	}
	else if ((code & 0x0E000000) == 0x0A000000)
	{
		if (code >> 24 & 1)
			regs[LR] = regs[PC];
		regs[PC] += 4 + (uint32_t)((int32_t)(code << 8) >> 6);
	}
	else if ((code & 0x0F000000) == 0x0F000000)
		HandleSvc(code & 0xFFFFFF);
	else
		Fail("unknown instruction 0x%08x", code);
}

static void ThumbAlu(uint32_t op, uint32_t rd, uint32_t rs)
{
	const uint32_t a = regs[rd], b = regs[rs];
	bool carry = flagC;
	uint32_t result;

	switch (op)
	{
		case 0:
			result = a & b;
			break;
		case 1:
			result = a ^ b;
			break;
		case 2:
			result = Shift(LSL, a, b & 0xFF, &carry);
			break;
		case 3:
			result = Shift(LSR, a, b & 0xFF, &carry);
			break;
		case 4:
			result = Shift(ASR, a, b & 0xFF, &carry);
			break;
		case 5:
			regs[rd] = Add(a, b, flagC, true);
			return;
		case 6:
			regs[rd] = Add(a, ~b, flagC, true);
			return;
		case 7:
			result = Shift(ROR, a, b & 0xFF, &carry);
			break;
		case 8:
			SetNZ(a & b);
			return;
		case 9:
			regs[rd] = Subtract(0, b, true);
			return;
		case 10:
			Subtract(a, b, true);
			return;
		case 11:
			Add(a, b, 0, true);
			return;
		case 12:
			result = a | b;
			break;
		case 13:
			result = a * b;
			break;
		case 14:
			result = a & ~b;
			break;
		default:
			result = ~b;
			break;
	}

	regs[rd] = result;
	SetNZ(result);
	flagC = carry;
}

static void StepThumb(void)
{
	const uint32_t code = Load16(regs[PC]);
	const uint32_t rd = code & 7, rs = code >> 3 & 7, ro = code >> 6 & 7, r8 = code >> 8 & 7;
	const uint32_t imm5 = code >> 6 & 31, imm8 = code & 0xFF;
	// the program counter reads as the address of the instruction + 4
	const uint32_t readPc = regs[PC] + 4;
	bool carry = flagC;

	regs[PC] += 2;
	switch (code >> 12)
	{
		case 0x0:
		case 0x1:
			if ((code >> 11 & 3) != 3)
			{
				const uint32_t type = code >> 11 & 3;
				regs[rd] = Shift(type, regs[rs], imm5 == 0 && type != LSL ? 32 : imm5, &carry);
				SetNZ(regs[rd]);
				flagC = carry;
			}
			else
			{
				const uint32_t operand = code >> 10 & 1 ? ro : regs[ro];
				regs[rd] = code >> 9 & 1 ? Subtract(regs[rs], operand, true) : Add(regs[rs], operand, 0, true);
			}
			break;
		case 0x2:
			if (code >> 11 & 1)
				Subtract(regs[r8], imm8, true);
			else
				SetNZ(regs[r8] = imm8);
			break;
		case 0x3:
			regs[r8] = code >> 11 & 1 ? Subtract(regs[r8], imm8, true) : Add(regs[r8], imm8, 0, true);
			break;
		case 0x4:
			if (code >> 11 & 1)
				regs[r8] = Load32((readPc & ~3u) + imm8 * 4);
			else if (code >> 10 & 1)
			{
				const uint32_t high = rd | (code >> 4 & 8), source = code >> 3 & 15;
				const uint32_t value = source == PC ? readPc : regs[source];
				const uint32_t target = high == PC ? readPc : regs[high];
				switch (code >> 8 & 3)
				{
					case 0:
						regs[high] = target + value;
						break;
					case 1:
						Subtract(target, value, true);
						return;
					case 2:
						regs[high] = value;
						break;
					default:
						if (code >> 7 & 1)
							regs[LR] = regs[PC] | 1;
						Exchange(value);
						return;
				}
				if (high == PC)
					regs[PC] &= ~1u;
			}
			else
				ThumbAlu(code >> 6 & 15, rd, rs);
			break;
		case 0x5: {
			const uint32_t address = regs[rs] + regs[ro];
			switch (code >> 9 & 7)
			{
				case 0:
					Store32(address, regs[rd]);
					break;
				case 1:
					Store16(address, regs[rd]);
					break;
				case 2:
					Store8(address, regs[rd]);
					break;
				case 3:
					regs[rd] = LoadHalfwordOrSigned(address, 2);
					break;
				case 4:
					regs[rd] = Load32(address);
					break;
				case 5:
					regs[rd] = Load16(address);
					break;
				case 6:
					regs[rd] = Load8(address);
					break;
				default:
					regs[rd] = LoadHalfwordOrSigned(address, 3);
					break;
			}
			break;
		}
		case 0x6:
			if (code >> 11 & 1)
				regs[rd] = Load32(regs[rs] + imm5 * 4);
			else
				Store32(regs[rs] + imm5 * 4, regs[rd]);
			break;
		case 0x7:
			if (code >> 11 & 1)
				regs[rd] = Load8(regs[rs] + imm5);
			else
				Store8(regs[rs] + imm5, regs[rd]);
			break;
		case 0x8:
			if (code >> 11 & 1)
				regs[rd] = Load16(regs[rs] + imm5 * 2);
			else
				Store16(regs[rs] + imm5 * 2, regs[rd]);
			break;
		case 0x9:
			if (code >> 11 & 1)
				regs[r8] = Load32(regs[SP] + imm8 * 4);
			else
				Store32(regs[SP] + imm8 * 4, regs[r8]);
			break;
		case 0xA:
			regs[r8] = (code >> 11 & 1 ? regs[SP] : readPc & ~3u) + imm8 * 4;
			break;
		case 0xB:
			if ((code & 0xF00) == 0)
				regs[SP] += (code & 0x80 ? 0u - (code & 0x7F) : (code & 0x7F)) * 4;
			else if ((code & 0x600) == 0x400)
			{
				const bool load = code >> 11 & 1, extra = code >> 8 & 1;
				const uint32_t count = (uint32_t)__builtin_popcount(imm8) + extra;
				uint32_t address = load ? regs[SP] : regs[SP] - count * 4;
				regs[SP] = load ? regs[SP] + count * 4 : address;
				for (uint32_t index = 0; index < 8; index++)
				{
					if (!(code >> index & 1))
						continue;
					if (load)
						regs[index] = Load32(address);
					else
						Store32(address, regs[index]);
					address += 4;
				}
				if (extra && load)
					Exchange(Load32(address));
				else if (extra)
					Store32(address, regs[LR]);
			}
			else
				Fail("unknown instruction 0x%04x", code);
			break;
		case 0xC: {
			uint32_t address = regs[r8];
			const bool load = code >> 11 & 1;
			for (uint32_t index = 0; index < 8; index++)
			{
				if (!(code >> index & 1))
					continue;
				if (load)
					regs[index] = Load32(address);
				else
					Store32(address, regs[index]);
				address += 4;
			}
			if (!load || !(code >> r8 & 1))
				regs[r8] = address;
			break;
		}
		case 0xD:
			if ((code >> 8 & 15) == 15)
				HandleSvc(imm8);
			else if ((code >> 8 & 15) == 14)
				Fail("unknown instruction 0x%04x", code);
			else if (CheckCondition(code >> 8 & 15))
				regs[PC] = readPc + (uint32_t)((int32_t)(int8_t)imm8 * 2);
			break;
		case 0xE:
		case 0xF: {
			const uint32_t offset = code & 0x7FF;
			switch (code >> 11 & 3)
			{
				case 0:
					regs[PC] = readPc + (uint32_t)((int32_t)(offset << 21) >> 20);
					break;
				case 2:
					regs[LR] = readPc + (uint32_t)((int32_t)(offset << 21) >> 9);
					break;
				default: {
					const uint32_t target = regs[LR] + offset * 2;
					regs[LR] = regs[PC] | 1;
					Exchange((code >> 11 & 3) == 1 ? target & ~3u : target | 1);
					break;
				}
			}
			break;
		}
	}
}

static uint32_t ReadFileWord(const uint8_t* data, uint32_t offset, uint32_t size)
{
	uint32_t value = 0;
	for (uint32_t index = 0; index < size; index++) value = value << 8 | data[offset + index];
	return value;
}

static void LoadProgram(const char* path)
{
	static uint8_t data[MEMORY_SIZE];
	FILE* file = fopen(path, "rb");
	if (file == NULL)
	{
		fprintf(stderr, "armsim: can not open %s\n", path);
		exit(2);
	}
	const size_t size = fread(data, 1, sizeof(data), file);
	fclose(file);

	// a 32 bit big-endian ELF file for ARM
	if (size < 52 ||
	    memcmp(data,
	           "\x7F"
	           "ELF\x01\x02",
	           6) != 0 ||
	    ReadFileWord(data, 18, 2) != 40)
	{
		fprintf(stderr, "armsim: %s is not a big-endian ARM program\n", path);
		exit(2);
	}

	const uint32_t headers = ReadFileWord(data, 28, 4), count = ReadFileWord(data, 44, 2);
	for (uint32_t index = 0; index < count; index++)
	{
		const uint32_t header = headers + index * 32;
		if (header + 32 > size || ReadFileWord(data, header, 4) != 1)
			continue;

		const uint32_t offset = ReadFileWord(data, header + 4, 4), address = ReadFileWord(data, header + 12, 4);
		const uint32_t fileSize = ReadFileWord(data, header + 16, 4), memorySize = ReadFileWord(data, header + 20, 4);
		if (offset > size || fileSize > size - offset || address > MEMORY_SIZE || memorySize > MEMORY_SIZE - address)
		{
			fprintf(stderr, "armsim: a segment of %s does not fit in memory\n", path);
			exit(2);
		}
		memcpy(&memory[address], &data[offset], fileSize);
	}

	regs[SP] = stackStart = lowestStack = MEMORY_SIZE;
	Exchange(ReadFileWord(data, 24, 4));
}

int main(int argc, char** argv)
{
	if (argc != 2 && argc != 3)
	{
		fprintf(stderr, "usage: armsim program.elf [part]\n");
		return 2;
	}

	part = argc == 3 ? argv[2] : NULL;
	LoadProgram(argv[1]);
	while (instructionCount++ < MAX_INSTRUCTIONS)
	{
		instructionAddress = regs[PC];
		if (thumb)
			StepThumb();
		else
			StepArm();
		if (regs[SP] < lowestStack)
			lowestStack = regs[SP];
	}

	Fail("the program does not end");
	return 3;
}
