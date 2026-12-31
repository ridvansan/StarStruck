/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	di_test - unit tests for the DI module (/dev/di) with a mock optical drive

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/ahb.h>
#include <ios/di.h>
#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/ipc.h>
#include <ios/syscalls.h>
#include <string.h>

#include "runtime/test.h"

u32 DiMockRegs[0x10] ALIGNED(32);

#include "di.h"

// ---- Mock DI hardware & IOS syscalls ----

// Layout of the partition on the disc:
//   +0x000..+0x2A3     : Ticket (0x2A4)
//   +0x2A0..+0x2BF     : Partition header metadata
//   +0x300..+0x507     : TMD (0x208 bytes)
//   +0x600..+0x9FF     : Cert chain (0x400 bytes)
//   +0x1000..+0x18FFF  : H3 hash table
//   +0x1A000..+0x29FFF : Encrypted data (2 clusters: 2 * 0x8000 = 0x10000)
#define PARTITION_BASE 0x2000U
#define TMD_SIZE       0x208U
#define TMD_OFFSET     0x300U
#define CERTS_SIZE     0x400U
#define CERTS_OFFSET   0x600U
#define H3_OFFSET      0x1000U
#define DATA_OFFSET    0x1A000U

// The first clusters of the second part of the hash table have the same data as the first ones of the partition
#define FAR_ENTRY      (DI_H3_WINDOW_SIZE / sizeof(FinalShaHash))
#define FAR_CLUSTER    (FAR_ENTRY * 64U)
#define FAR_DISTANCE   (FAR_CLUSTER * DI_CLUSTER_RAW_SIZE)

static u8 MockDisc[PARTITION_BASE + DATA_OFFSET + 2 * DI_CLUSTER_RAW_SIZE] ALIGNED(64);
static u8 MockInquiry[0x20] ALIGNED(32);
static bool MockResetAsserted;
static u32 MockTime;
static u32 MockResetStart;
static u32 MockResetTicks;
static u32 MockResetCount;
static bool MockSpinupEnabled;
static bool MockDvdReadDisabled;
static bool MockForceDriveError;
static u32 MockDriveErrorCode;
static u32 MockLastImmCmd;
static u32 MockDmaReadCount;

// Mock ES / IOSC state
static s32 MockEsOpenResult;
static s32 MockEsVerifyResult;
static u32 MockEsReturnedKeyHandle;
static u32 MockEsVerifyCalls;
static u32 MockDeletedKeyHandle;
static u32 MockDeleteKeyCount;
static u32 MockDecryptCalls;
static u32 MockHashCheckCalls;
static bool MockForceHashFailure;
static FinalShaHash MockEsH3Hash;
static u32 MockLastH1Index;
static u32 MockLastH2Index;
static FinalShaHash MockLastH3;
static FinalShaHash MockExpectedH3;

static s32 LastReplyResult;
static IpcMessage* LastReplyMessage;
static u32 ReplyCount;
static s32 NextQueueId;
static s32 RegisteredDiIrqQueue;

static u32 ReadReg(u32 off)
{
	return DiMockRegs[off / sizeof(u32)];
}

static void WriteReg(u32 off, u32 val)
{
	DiMockRegs[off / sizeof(u32)] = val;
}

static void SimulateDriveHardware(void);

// Emulate real Hollywood DI register write semantics (W1C interrupt flags on DISR/DICVR)
void DiMockWrite32(u32 reg, u32 val)
{
	u32 off = reg - DI_HW_BASE;
	if (off == 0x00)
	{
		// DISR: BRKINT/TCINT/DEINT are write-1-to-clear; mask bits & BRK are writable
		u32 cur = ReadReg(0x00);
		u32 w1c = val & (DISR_BRKINT | DISR_TCINT | DISR_DEINT);
		u32 masks = val & (DISR_BRKINTMASK | DISR_TCINTMASK | DISR_DEINTMASK | DISR_BRK);
		WriteReg(0x00, (cur & ~w1c & (DISR_BRKINT | DISR_TCINT | DISR_DEINT)) | masks);
		return;
	}
	if (off == 0x04)
	{
		// DICVR: CVRINT is W1C, CVRINTMASK is writable, CVR is hardware read-only
		u32 cur = ReadReg(0x04);
		u32 next = (cur & DICVR_CVR) | (val & DICVR_CVRINTMASK);
		if ((cur & DICVR_CVRINT) && !(val & DICVR_CVRINT))
			next |= DICVR_CVRINT;
		WriteReg(0x04, next);
		return;
	}

	WriteReg(off, val);
}

// Simulate the optical drive executing the command programmed into DI_REG_CMDBUF0..2 / DIMAR / DILENGTH / DICR
static void SimulateDriveHardware(void)
{
	u32 cr = ReadReg(0x1C);
	if ((cr & DICR_TSTART) == 0)
		return;

	// Clear TSTART as hardware finishes transfer
	WriteReg(0x1C, cr & ~DICR_TSTART);

	if (MockForceDriveError)
	{
		WriteReg(0x00, ReadReg(0x00) | DISR_DEINT);
		return;
	}

	u32 cmd0 = ReadReg(0x08);
	u32 cmd1 = ReadReg(0x0C);
	u32 cmd2 = ReadReg(0x10);
	u32 mar = ReadReg(0x14);
	u32 len = ReadReg(0x18);

	if (cr & DICR_DMA)
	{
		MockDmaReadCount++;
		u8* dst = (u8*)mar;
		if (cmd0 == DI_CMD_INQUIRY)
		{
			memcpy(dst, MockInquiry, len < sizeof(MockInquiry) ? len : sizeof(MockInquiry));
		}
		else if (cmd0 == DI_CMD_READ_DISKID)
		{
			memcpy(dst, MockDisc, len < sizeof(MockDisc) ? len : sizeof(MockDisc));
		}
		else if (cmd0 == DI_CMD_READ)
		{
			u32 byteOff = cmd1 << 2;
			if (byteOff >= FAR_DISTANCE)
				byteOff -= FAR_DISTANCE;
			if (byteOff + len <= sizeof(MockDisc))
				memcpy(dst, MockDisc + byteOff, len);
			else
				memset(dst, 0xEE, len);
		}
		WriteReg(0x18, 0);
	}
	else
	{
		MockLastImmCmd = cmd0;
		if (cmd0 == DI_CMD_REQ_ERROR)
			WriteReg(0x20, MockDriveErrorCode);
		else
			WriteReg(0x20, 0);
	}

	(void)cmd2;
	WriteReg(0x00, ReadReg(0x00) | DISR_TCINT);
}

// Reversible 16-byte CBC block transform (cipher: C_i = (P_i ^ C_{i-1}) ^ keyByte; decrypt: P_i = (C_i ^ keyByte) ^ C_{i-1})
static void MockCbcEncrypt(u32 keyHandle, const u8 iv[16], const u8* in, u32 len, u8* out)
{
	u8 prev[16];
	memcpy(prev, iv, 16);
	u8 keyByte = (u8)(keyHandle ^ 0x5A);
	for (u32 off = 0; off < len; off += 16)
	{
		for (u32 b = 0; b < 16; b++)
			out[off + b] = (u8)(in[off + b] ^ prev[b] ^ keyByte ^ (u8)b);
		memcpy(prev, out + off, 16);
	}
}

s32 OSIOSCDecrypt(u32 keyHandle, void* ivData, const void* inputData, u32 dataSize, void* outputData)
{
	MockDecryptCalls++;
	if (keyHandle != MockEsReturnedKeyHandle || (dataSize & 0xFU) != 0)
		return IPC_EINVAL;

	u8 prev[16];
	memcpy(prev, ivData, 16);
	const u8* in = (const u8*)inputData;
	u8* out = (u8*)outputData;
	u8 keyByte = (u8)(keyHandle ^ 0x5A);
	for (u32 off = 0; off < dataSize; off += 16)
	{
		u8 nextPrev[16];
		memcpy(nextPrev, in + off, 16);
		for (u32 b = 0; b < 16; b++)
			out[off + b] = (u8)(in[off + b] ^ keyByte ^ (u8)b ^ prev[b]);
		memcpy(prev, nextPrev, 16);
	}
	memcpy(ivData, prev, 16);
	return IPC_SUCCESS;
}

// Not SHA-1, but every byte and its position count
s32 OSIOSCGenerateHash(IOSCHashContext* context, const void* inputData, u32 inputSize, u32 chain_flag, void* digest)
{
	u32* states = (u32*)context;
	const u8* data = (const u8*)inputData;

	if (chain_flag == InitShaState)
	{
		CHECK_EQUAL(inputSize, 0);
		for (u32 i = 0; i < SHA_NUM_WORDS; i++)
			states[i] = 0x811C9DC5U + i;
		return IPC_SUCCESS;
	}

	CHECK((u32)data % 64 == 0);
	CHECK(chain_flag == FinalizeShaState || inputSize % 64 == 0);
	for (u32 i = 0; i < inputSize; i++)
		states[i % SHA_NUM_WORDS] = (states[i % SHA_NUM_WORDS] ^ data[i]) * 0x01000193U + i;
	if (chain_flag == FinalizeShaState)
		memcpy(digest, states, sizeof(FinalShaHash));
	return IPC_SUCCESS;
}

s32 OSIOSCCheckDiHashes(void* data, const DiscClusterHashes* hashes, u32 h1Index, u32 h2Index, const FinalShaHash h3)
{
	MockHashCheckCalls++;
	MockLastH1Index = h1Index;
	MockLastH2Index = h2Index;
	memcpy(MockLastH3, h3, sizeof(FinalShaHash));

	if (MockForceHashFailure)
		return IPC_CHECKVALUE;

	// Verify decrypted H0 tag matches decrypted data marker & H3 matches expected entry
	const u8* bytes = (const u8*)data;
	if (hashes->H0[0][0] != bytes[0] || hashes->H0[0][1] != bytes[1])
		return IPC_CHECKVALUE;
	if (memcmp(h3, MockExpectedH3, sizeof(FinalShaHash)) != 0)
		return IPC_CHECKVALUE;

	return IPC_SUCCESS;
}

s32 OSOpenFD(const char* path, int mode UNUSED)
{
	if (strcmp(path, ES_DEVICE_PATH) == 0)
		return MockEsOpenResult;
	return IPC_ENOENT;
}

s32 OSCloseFD(s32 fd UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSIoctlvFD(s32 fd, u32 requestId, u32 vectorInputCount, u32 vectorIOCount, IoctlvMessageData* vectors)
{
	if (fd != MockEsOpenResult || requestId != ES_IOCTLV_DIVERIFY)
		return IPC_EINVAL;

	CHECK_EQUAL(vectorInputCount, 4U);
	CHECK_EQUAL(vectorIOCount, 2U);
	CHECK(vectors[0].Data != NULL && vectors[0].Length > 0);
	CHECK(vectors[2].Data != NULL && vectors[2].Length == DI_TICKET_SIZE);
	CHECK(vectors[3].Data != NULL && vectors[3].Length > 0);
	CHECK(vectors[4].Data != NULL && vectors[4].Length == sizeof(u32));
	CHECK(vectors[5].Data != NULL && vectors[5].Length == sizeof(FinalShaHash));

	MockEsVerifyCalls++;
	if (MockEsVerifyResult != IPC_SUCCESS)
		return MockEsVerifyResult;

	*(u32*)vectors[4].Data = MockEsReturnedKeyHandle;
	memcpy(vectors[5].Data, MockEsH3Hash, sizeof(FinalShaHash));
	return IPC_SUCCESS;
}

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSReceiveMessage(s32 queueid UNUSED, void* message, MessageQueueFlags flags UNUSED)
{
	SimulateDriveHardware();
	if (message != NULL)
		*(void**)message = DI_MSG_IRQ;
	return IPC_SUCCESS;
}

s32 OSRegisterResourceManager(const char* devicePath UNUSED, const s32 queueid UNUSED)
{
	return IPC_SUCCESS;
}

s32 OSRegisterEventHandler(u8 device, s32 queueid, void* message UNUSED)
{
	if (device == IRQ_DI)
		RegisteredDiIrqQueue = queueid;
	return IPC_SUCCESS;
}

s32 OSClearAndEnableDIInterrupt(void)
{
	SimulateDriveHardware();
	return IPC_SUCCESS;
}

s32 OSResourceReply(IpcMessage* message, s32 requestReturnValue)
{
	LastReplyMessage = message;
	LastReplyResult = requestReturnValue;
	ReplyCount++;
	return IPC_SUCCESS;
}

void OSDCFlushRange(const void* start UNUSED, u32 size UNUSED)
{
}

void OSDCInvalidateRange(const void* start UNUSED, u32 size UNUSED)
{
}

void OSAhbFlushFrom(AHBDEV type UNUSED)
{
}

void OSAhbFlushTo(AHBDEV type UNUSED)
{
}

u32 OSVirtualToPhysical(u32 virtualAddress)
{
	return virtualAddress;
}

s32 OSAssertDiReset(void)
{
	MockResetAsserted = true;
	MockResetStart = MockTime;
	MockResetCount++;
	return IPC_SUCCESS;
}

s32 OSDeassertDiReset(void)
{
	MockResetAsserted = false;
	MockResetTicks = MockTime - MockResetStart;
	return IPC_SUCCESS;
}

u32 OSGetTimerValue(void)
{
	return MockTime += 5;
}

bool OSIsDiResetAsserted(void)
{
	return MockResetAsserted;
}

s32 OSSetDiSpinup(bool isEnabled)
{
	MockSpinupEnabled = isEnabled;
	return IPC_SUCCESS;
}

s32 OSSetDvdReadDisable(bool isDisabled)
{
	MockDvdReadDisabled = isDisabled;
	return IPC_SUCCESS;
}

bool OSGetDvdReadDisable(void)
{
	return MockDvdReadDisabled;
}

s32 OSIOSCDeleteObject(u32 keyHandle)
{
	MockDeletedKeyHandle = keyHandle;
	MockDeleteKeyCount++;
	return IPC_SUCCESS;
}

// ---- Test helpers ----

static DiState State;
static void* QueueBuf[16];
static void* IrqQueueBuf[8];

static void ResetEnv(void)
{
	memset(DiMockRegs, 0, sizeof(DiMockRegs));
	memset(MockDisc, 0, sizeof(MockDisc));
	memset(MockInquiry, 0, sizeof(MockInquiry));

	// Populate recognizable inquiry & disc data
	MockInquiry[4] = 0x20;
	MockInquiry[5] = 0x08;
	MockInquiry[6] = 0x07;
	MockInquiry[7] = 0x14;
	memcpy(MockDisc, "RMGE01", 6);
	MockDisc[0x18] = 0x5D;
	MockDisc[0x19] = 0x1C;
	MockDisc[0x1A] = 0x9E;
	MockDisc[0x1B] = 0xA3;

	for (u32 i = 0; i < 0x100; i++)
		MockDisc[0x1400 + i] = (u8)(i ^ 0xA5);

	MockResetAsserted = true;
	MockResetCount = 0;
	MockTime = 0xFFFFFFF0U; // The timer starts again during the tests
	MockSpinupEnabled = false;
	MockDvdReadDisabled = true;
	MockForceDriveError = false;
	MockDriveErrorCode = 0x052400;
	MockLastImmCmd = 0;
	MockDmaReadCount = 0;

	MockEsOpenResult = 7;
	MockEsVerifyResult = IPC_SUCCESS;
	MockEsReturnedKeyHandle = 42;
	MockEsVerifyCalls = 0;
	MockDeletedKeyHandle = 0;
	MockDeleteKeyCount = 0;
	MockDecryptCalls = 0;
	MockHashCheckCalls = 0;
	MockForceHashFailure = false;
	MockLastH1Index = 99;
	MockLastH2Index = 99;
	memset(MockLastH3, 0, sizeof(MockLastH3));
	memset(MockExpectedH3, 0x77, sizeof(MockExpectedH3));

	LastReplyResult = 0;
	LastReplyMessage = NULL;
	ReplyCount = 0;
	NextQueueId = 0;
	RegisteredDiIrqQueue = -1;

	CHECK_EQUAL(DiInit(&State, QueueBuf, 16, IrqQueueBuf, 8), IPC_SUCCESS);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	u32 before = ReplyCount;
	DiProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static s32 SendDiIoctl(u32 ioctl, u32 a1, u32 a2, void* outBuf, u32 outLen)
{
	u32 inBuf[8] ALIGNED(32);
	memset(inBuf, 0, sizeof(inBuf));
	inBuf[0] = ioctl << 24;
	inBuf[1] = a1;
	inBuf[2] = a2;

	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = DI_FD_HANDLE;
	msg.Request.Message.Ioctl.Ioctl = ioctl;
	msg.Request.Message.Ioctl.InputBuffer = inBuf;
	msg.Request.Message.Ioctl.InputLength = sizeof(inBuf);
	msg.Request.Message.Ioctl.IoBuffer = outBuf;
	msg.Request.Message.Ioctl.IoLength = outLen;

	u32 before = ReplyCount;
	DiProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

static s32 SendOpenPartition(u32 partByteOffset, void* tmdOut, u32 tmdOutLen, u32* esErrOut)
{
	u32 cmd[8] ALIGNED(32);
	memset(cmd, 0, sizeof(cmd));
	cmd[0] = IOCTL_DI_OPENPARTITION << 24;
	cmd[1] = partByteOffset >> 2;

	IoctlvMessageData vecs[5];
	memset(vecs, 0, sizeof(vecs));
	vecs[0].Data = cmd;
	vecs[0].Length = sizeof(cmd);
	vecs[3].Data = tmdOut;
	vecs[3].Length = tmdOutLen;
	vecs[4].Data = esErrOut;
	vecs[4].Length = esErrOut ? sizeof(u32) : 0;

	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = DI_FD_HANDLE;
	msg.Request.Message.Ioctlv.Ioctl = IOCTL_DI_OPENPARTITION;
	msg.Request.Message.Ioctlv.InputArgc = 3;
	msg.Request.Message.Ioctlv.IoArgc = 2;
	msg.Request.Message.Ioctlv.MessageData = vecs;

	u32 before = ReplyCount;
	DiProcessMessage(&State, &msg);
	CHECK_EQUAL(ReplyCount, before + 1);
	return LastReplyResult;
}

// Two clusters with a plain content that is easy to compare, and everything that is needed to open their partition
static u8 Plain0[DISC_CLUSTER_DATA_SIZE] ALIGNED(64);
static u8 Plain1[DISC_CLUSTER_DATA_SIZE] ALIGNED(64);

static void HashH3Table(void)
{
	static u8 table[DI_H3_TABLE_SIZE] ALIGNED(64);
	IOSCHashContext context;

	memcpy(table, MockDisc + PARTITION_BASE + H3_OFFSET, sizeof(table));
	OSIOSCGenerateHash(&context, NULL, 0, InitShaState, NULL);
	for (u32 i = 0; i < DI_H3_WINDOWS; i++)
	{
		const u32 left = sizeof(table) - i * DI_H3_WINDOW_SIZE;
		OSIOSCGenerateHash(&context, table + i * DI_H3_WINDOW_SIZE, left < DI_H3_WINDOW_SIZE ? left : DI_H3_WINDOW_SIZE,
		                   i == DI_H3_WINDOWS - 1 ? FinalizeShaState : ContributeShaState, MockEsH3Hash);
	}
}

static void BuildPartition(void)
{
	DiscClusterHashes h0, h1;
	u8 zeroIv[16];

	memset(MockDisc + PARTITION_BASE, 0x11, DI_TICKET_SIZE);
	u32* hdr = (u32*)(MockDisc + PARTITION_BASE + 0x2A0);
	hdr[1] = TMD_SIZE;
	hdr[2] = TMD_OFFSET >> 2;
	hdr[3] = CERTS_SIZE;
	hdr[4] = CERTS_OFFSET >> 2;
	hdr[5] = H3_OFFSET >> 2;
	hdr[6] = DATA_OFFSET >> 2;
	hdr[7] = (2 * DI_CLUSTER_RAW_SIZE) >> 2;

	for (u32 i = 0; i < TMD_SIZE; i++)
		MockDisc[PARTITION_BASE + TMD_OFFSET + i] = (u8)(0xC0 + (i & 0x3F));
	memset(MockDisc + PARTITION_BASE + CERTS_OFFSET, 0x55, CERTS_SIZE);
	for (u32 i = 0; i < DI_H3_TABLE_SIZE; i++)
		MockDisc[PARTITION_BASE + H3_OFFSET + i] = (u8)(i ^ (i >> 8));
	memcpy(MockDisc + PARTITION_BASE + H3_OFFSET, MockExpectedH3, sizeof(FinalShaHash));
	HashH3Table();

	memset(&h0, 0, sizeof(h0));
	memset(&h1, 0, sizeof(h1));
	for (u32 i = 0; i < DISC_CLUSTER_DATA_SIZE; i++)
	{
		Plain0[i] = (u8)((i * 3 + 0x10) & 0xFF);
		Plain1[i] = (u8)((i * 5 + 0x80) & 0xFF);
	}
	h0.H0[0][0] = Plain0[0];
	h0.H0[0][1] = Plain0[1];
	h1.H0[0][0] = Plain1[0];
	h1.H0[0][1] = Plain1[1];
	memset(zeroIv, 0, sizeof(zeroIv));

	// Encrypt cluster 0: hash block with zero IV, then data with ENCRYPTED bytes [0x3D0..0x3DF] as IV
	u8* c0 = MockDisc + PARTITION_BASE + DATA_OFFSET;
	MockCbcEncrypt(MockEsReturnedKeyHandle, zeroIv, (const u8*)&h0, sizeof(DiscClusterHashes), c0);
	MockCbcEncrypt(MockEsReturnedKeyHandle, c0 + 0x3D0, Plain0, DISC_CLUSTER_DATA_SIZE, c0 + 0x400);

	// Encrypt cluster 1
	u8* c1 = c0 + DI_CLUSTER_RAW_SIZE;
	MockCbcEncrypt(MockEsReturnedKeyHandle, zeroIv, (const u8*)&h1, sizeof(DiscClusterHashes), c1);
	MockCbcEncrypt(MockEsReturnedKeyHandle, c1 + 0x3D0, Plain1, DISC_CLUSTER_DATA_SIZE, c1 + 0x400);
}

// ---- Test cases ----

static void TestInitOpenAndInquiry(void)
{
	ResetEnv();
	CHECK(!MockResetAsserted);
	CHECK(MockSpinupEnabled);
	CHECK_EQUAL(RegisteredDiIrqQueue, State.IrqQueueId);

	CHECK_EQUAL(SendOpen(DI_DEVICE_PATH), DI_FD_HANDLE);
	CHECK_EQUAL(SendOpen("/dev/di/bad"), IPC_ENOENT);

	u8 inquiryOut[0x20] ALIGNED(32);
	memset(inquiryOut, 0, sizeof(inquiryOut));
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_INQUIRY, 0, 0, inquiryOut, sizeof(inquiryOut)), DI_RESULT_OK);
	CHECK_BYTES(inquiryOut, MockInquiry, sizeof(MockInquiry));

	u8 idOut[0x20] ALIGNED(32);
	memset(idOut, 0, sizeof(idOut));
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READDISKID, 0, 0, idOut, sizeof(idOut)), DI_RESULT_OK);
	CHECK_BYTES(idOut, MockDisc, 0x20);
}

static void TestUnencryptedReadAndSecurity(void)
{
	ResetEnv();
	u8 buf[0x40] ALIGNED(32);
	memset(buf, 0, sizeof(buf));

	// Allowed header read (< 0x50000)
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0, buf, sizeof(buf)), DI_RESULT_OK);
	CHECK_BYTES(buf, MockDisc, 0x20);

	// Out-of-bounds unencrypted read rejected when DVD read is disabled
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0x50000 >> 2, buf, sizeof(buf)), DI_RESULT_SECURITY);

	// Only whole reads inside of a range
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, (0x50000 - 0x20) >> 2, buf, sizeof(buf)), DI_RESULT_OK);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x40, (0x50000 - 0x20) >> 2, buf, sizeof(buf)),
	            DI_RESULT_SECURITY);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x40, 0x460A0000, buf, sizeof(buf)), DI_RESULT_SECURITY);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0x460A0008, buf, sizeof(buf)), DI_RESULT_SECURITY);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0xFFFFFFF8U, buf, sizeof(buf)), DI_RESULT_SECURITY);

	// Games read outside of the disc. The error has to come from the drive, or they do not start
	MockForceDriveError = true;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0x460A0000, buf, sizeof(buf)), DI_RESULT_DRIVE_ERROR);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0x7ED40000, buf, sizeof(buf)), DI_RESULT_DRIVE_ERROR);
	MockForceDriveError = false;

	// Enabling DVD video clears DIFLAGS_NO_DVD and allows raw reads
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_ENABLEDVDVIDEO, 1, 0, NULL, 0), IPC_SUCCESS);
	CHECK(!MockDvdReadDisabled);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_UNENCRYPTEDREAD, 0x20, 0x1400 >> 2, buf, sizeof(buf)), DI_RESULT_OK);
	CHECK_BYTES(buf, MockDisc + 0x1400, 0x20);

	// Disabling DVD video re-enables DIFLAGS_NO_DVD
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_ENABLEDVDVIDEO, 0, 0, NULL, 0), IPC_SUCCESS);
	CHECK(MockDvdReadDisabled);
}

// Nothing on a partition without a signed TMD can be verified
static void TestUnsignedPartition(void)
{
	static const u32 words[] = { 1, 2, 3, 4, 5 };
	u8 buf[0x40] ALIGNED(32);

	ResetEnv();
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_SECURITY);
	for (u32 i = 0; i < sizeof(words) / sizeof(words[0]); i++)
	{
		BuildPartition();
		((u32*)(MockDisc + PARTITION_BASE + 0x2A0))[words[i]] = 0;
		CHECK_EQUAL(SendOpenPartition(PARTITION_BASE, NULL, 0, NULL), DI_RESULT_SECURITY);
		CHECK(!State.PartitionOpen);
		CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_SECURITY);
	}
	CHECK_EQUAL(MockEsVerifyCalls, 0);
}

// The hash of the table is signed, so every byte of it counts
static void TestHashTable(void)
{
	u8 buf[0x40] ALIGNED(32);
	u8* table = MockDisc + PARTITION_BASE + H3_OFFSET;
	static const u32 positions[] = { 0, DI_H3_WINDOW_SIZE - 1, DI_H3_WINDOW_SIZE, DI_H3_TABLE_SIZE - 1 };

	ResetEnv();
	BuildPartition();
	for (u32 i = 0; i < sizeof(positions) / sizeof(positions[0]); i++)
	{
		table[positions[i]] ^= 1;
		CHECK_EQUAL(SendOpenPartition(PARTITION_BASE, NULL, 0, NULL), DI_RESULT_SECURITY);
		CHECK(!State.PartitionOpen);
		CHECK_EQUAL(State.TitleKeyHandle, 0);
		CHECK_EQUAL(MockDeleteKeyCount, i + 1);
		CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_SECURITY);
		table[positions[i]] ^= 1;
	}

	// A cluster far away uses another part of the table, it is loaded once
	((u32*)(MockDisc + PARTITION_BASE + 0x2A0))[7] = (FAR_DISTANCE + 2 * DI_CLUSTER_RAW_SIZE) >> 2;
	memset(table + DI_H3_WINDOW_SIZE, 0x66, sizeof(FinalShaHash));
	HashH3Table();
	CHECK_EQUAL(SendOpenPartition(PARTITION_BASE, NULL, 0, NULL), DI_RESULT_OK);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_OK);

	const u32 farOffset = (FAR_CLUSTER * (DISC_CLUSTER_DATA_SIZE >> 2));
	memset(MockExpectedH3, 0x66, sizeof(MockExpectedH3));
	u32 before = MockDmaReadCount;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, farOffset, buf, sizeof(buf)), DI_RESULT_OK);
	CHECK_BYTES(buf, Plain0, 0x40);
	CHECK_EQUAL(MockDmaReadCount, before + 2);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, farOffset + (DISC_CLUSTER_DATA_SIZE >> 2), buf, sizeof(buf)),
	            DI_RESULT_OK);
	CHECK_BYTES(buf, Plain1, 0x40);
	CHECK_EQUAL(MockDmaReadCount, before + 3);

	// The size of the data is not signed. A cluster without an entry in the table is not looked up
	State.DataSize = 0x400000000ULL;
	before = MockDmaReadCount;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 4916U * 64U * (DISC_CLUSTER_DATA_SIZE >> 2), buf, sizeof(buf)),
	            DI_RESULT_INVALID);
	CHECK_EQUAL(MockDmaReadCount, before + 1);

	// Another table after the partition was opened, for example of another disc
	memset(MockExpectedH3, 0x99, sizeof(MockExpectedH3));
	memset(table, 0x99, sizeof(FinalShaHash));
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_SECURITY);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, buf, sizeof(buf)), DI_RESULT_SECURITY);

	// An error of the drive is not a security error
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_CLOSEPARTITION, 0, 0, NULL, 0), DI_RESULT_OK);
	MockForceDriveError = true;
	CHECK_EQUAL(SendOpenPartition(PARTITION_BASE, NULL, 0, NULL), DI_RESULT_DRIVE_ERROR);
}

static void TestEncryptedWiiPartitionAndClusterCache(void)
{
	ResetEnv();
	BuildPartition();

	// Open encrypted partition -> ES DIVerify runs & TMD is returned in vec[3]
	u8 tmdOut[0x240] ALIGNED(32);
	memset(tmdOut, 0, sizeof(tmdOut));
	u32 esErr = 0xFFFFFFFFU;
	CHECK_EQUAL(SendOpenPartition(PARTITION_BASE, tmdOut, sizeof(tmdOut), &esErr), DI_RESULT_OK);
	CHECK_EQUAL(esErr, 0U);
	CHECK_EQUAL(MockEsVerifyCalls, 1U);
	CHECK(State.PartitionOpen);
	CHECK_EQUAL(State.TitleKeyHandle, MockEsReturnedKeyHandle);
	CHECK_BYTES(tmdOut, MockDisc + PARTITION_BASE + TMD_OFFSET, TMD_SIZE);

	// It has to be closed before another one can be opened
	CHECK_EQUAL(SendOpenPartition(PARTITION_BASE, tmdOut, sizeof(tmdOut), &esErr), DI_RESULT_BAD_ARGUMENT);
	CHECK(State.PartitionOpen);

	// Read 0x100 bytes from cluster 0 (offset 0x40)
	u8 readBuf[0x100] ALIGNED(32);
	memset(readBuf, 0, sizeof(readBuf));
	u32 dmaBefore = MockDmaReadCount;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x100, 0x40 >> 2, readBuf, sizeof(readBuf)), DI_RESULT_OK);
	CHECK_BYTES(readBuf, Plain0 + 0x40, 0x100);
	CHECK_EQUAL(MockLastH1Index, 0U);
	CHECK_EQUAL(MockLastH2Index, 0U);
	CHECK_BYTES(MockLastH3, MockExpectedH3, sizeof(FinalShaHash));
	CHECK(MockDmaReadCount > dmaBefore);

	// Second read within cluster 0 must hit the cluster cache (0 extra DMA reads or decrypts!)
	u32 dmaCached = MockDmaReadCount;
	u32 decryptCached = MockDecryptCalls;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x80, 0x200 >> 2, readBuf, sizeof(readBuf)), DI_RESULT_OK);
	CHECK_BYTES(readBuf, Plain0 + 0x200, 0x80);
	CHECK_EQUAL(MockDmaReadCount, dmaCached);
	CHECK_EQUAL(MockDecryptCalls, decryptCached);

	// Cross-cluster read spanning end of cluster 0 (0x7B80..0x7BFF) and start of cluster 1 (0x0000..0x007F)
	memset(readBuf, 0, sizeof(readBuf));
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x100, 0x7B80 >> 2, readBuf, sizeof(readBuf)), DI_RESULT_OK);
	CHECK_BYTES(readBuf, Plain0 + 0x7B80, 0x80);
	CHECK_BYTES(readBuf + 0x80, Plain1, 0x80);
	CHECK_EQUAL(MockLastH1Index, 1U);
	CHECK_EQUAL(MockLastH2Index, 0U);

	// Hash verification failure on uncached cluster must return DI_RESULT_SECURITY
	MockForceHashFailure = true;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, 0, readBuf, sizeof(readBuf)), DI_RESULT_SECURITY);
	MockForceHashFailure = false;

	// The rejected data must not be used for the cluster that was in the buffer before
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_READ, 0x40, DISC_CLUSTER_DATA_SIZE >> 2, readBuf, sizeof(readBuf)), DI_RESULT_OK);
	CHECK_BYTES(readBuf, Plain1, 0x40);

	// Close partition deletes TitleKeyHandle via OSIOSCDeleteObject
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_CLOSEPARTITION, 0, 0, NULL, 0), DI_RESULT_OK);
	CHECK_EQUAL(MockDeleteKeyCount, 1U);
	CHECK_EQUAL(MockDeletedKeyHandle, MockEsReturnedKeyHandle);
	CHECK(!State.PartitionOpen);

	// ES DIVerify failure propagates error to vec[4]
	MockEsVerifyResult = -1017;
	esErr = 0;
	CHECK_EQUAL(SendOpenPartition(PARTITION_BASE, tmdOut, sizeof(tmdOut), &esErr), DI_RESULT_VERIFY_ERROR);
	CHECK_EQUAL((s32)esErr, -1017);
	CHECK(!State.PartitionOpen);
}

static void TestCoverInterruptResetAndErrors(void)
{
	ResetEnv();
	u32 out[8] ALIGNED(32);
	memset(out, 0, sizeof(out));

	// Cover closed -> status = 2
	WriteReg(0x04, 0);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_GETCOVERSTATUS, 0, 0, out, sizeof(out)), DI_RESULT_OK);
	CHECK_EQUAL(out[0], DI_COVER_STATUS_CLOSED);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_WAITFORCOVERCLOSE, 0, 0, NULL, 0), DI_RESULT_COVER_CLOSED);

	// Cover open -> status = 1 and WaitForCoverClose blocks asynchronously
	WriteReg(0x04, DICVR_CVR);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_GETCOVERSTATUS, 0, 0, out, sizeof(out)), DI_RESULT_OK);
	CHECK_EQUAL(out[0], DI_COVER_STATUS_OPEN);

	u32 inBuf[8] ALIGNED(32);
	memset(inBuf, 0, sizeof(inBuf));
	inBuf[0] = IOCTL_DI_WAITFORCOVERCLOSE << 24;
	IpcMessage waitMsg;
	memset(&waitMsg, 0, sizeof(waitMsg));
	waitMsg.Request.Command = IOS_IOCTL;
	waitMsg.Request.FileDescriptor = DI_FD_HANDLE;
	waitMsg.Request.Message.Ioctl.Ioctl = IOCTL_DI_WAITFORCOVERCLOSE;
	waitMsg.Request.Message.Ioctl.InputBuffer = inBuf;
	waitMsg.Request.Message.Ioctl.InputLength = sizeof(inBuf);

	u32 repliesBefore = ReplyCount;
	DiProcessMessage(&State, &waitMsg);
	CHECK_EQUAL(ReplyCount, repliesBefore); // Pending
	CHECK_EQUAL(RegisteredDiIrqQueue, State.QueueId);

	// Close cover and deliver DI_MSG_IRQ -> wait completes with DI_RESULT_COVER_CLOSED (4)
	WriteReg(0x04, DICVR_CVRINT | DICVR_CVRINTMASK);
	DiProcessMessage(&State, DI_MSG_IRQ);
	CHECK_EQUAL(ReplyCount, repliesBefore + 1);
	CHECK(LastReplyMessage == &waitMsg);
	CHECK_EQUAL(LastReplyResult, DI_RESULT_COVER_CLOSED);
	CHECK_EQUAL(RegisteredDiIrqQueue, State.IrqQueueId);

	// Reset with spinup=0. The drive needs 12 microseconds to notice it, the cover interrupt stays enabled
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_RESET, 0, 0, NULL, 0), DI_RESULT_OK);
	CHECK(!MockSpinupEnabled);
	CHECK(!MockResetAsserted);
	CHECK_EQUAL(MockResetCount, 1);
	CHECK(MockResetTicks >= 23);
	CHECK((ReadReg(0x04) & DICVR_CVRINTMASK) != 0);

	// A reset that is active already is only ended
	MockResetAsserted = true;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_RESET, 1, 0, NULL, 0), DI_RESULT_OK);
	CHECK(MockSpinupEnabled);
	CHECK(!MockResetAsserted);
	CHECK_EQUAL(MockResetCount, 1);

	// Masking leaves an interrupt that is active
	WriteReg(0x04, DICVR_CVRINT | DICVR_CVRINTMASK);
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_MASKCOVERINT, 0, 0, NULL, 0), DI_RESULT_OK);
	CHECK_EQUAL(ReadReg(0x04), DICVR_CVRINT);

	// This is what the clients call after a reset. It does not touch the motor
	BuildPartition();
	CHECK_EQUAL(SendOpenPartition(PARTITION_BASE, NULL, 0, NULL), DI_RESULT_OK);
	WriteReg(0x04, DICVR_CVRINTMASK);
	WriteReg(0x00, DISR_TCINT | DISR_DEINT);
	CHECK_EQUAL(SendDiIoctl(0x7E, 0, 0, NULL, 0), DI_RESULT_OK);
	CHECK(MockSpinupEnabled);
	CHECK(!State.PartitionOpen);
	CHECK_EQUAL(ReadReg(0x04), 0);
	CHECK_EQUAL(ReadReg(0x00), DISR_TCINTMASK | DISR_DEINTMASK);

	// The client keeps the spinup flag itself
	CHECK_EQUAL(SendDiIoctl(0x7F, 0, 0, NULL, 0), DI_RESULT_BAD_ARGUMENT);
	CHECK(MockSpinupEnabled);

	// RequestError reads DIIMMBUF
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_REQUESTERROR, 0, 0, out, sizeof(out)), DI_RESULT_OK);
	CHECK_EQUAL(out[0], MockDriveErrorCode);

	// StopMotor & AudioBufferConfig
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_STOPMOTOR, 1, 0, NULL, 0), DI_RESULT_OK);
	CHECK_EQUAL(MockLastImmCmd, DI_CMD_STOP_MOTOR | (1U << 17));
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_AUDIOBUFFERCONFIG, 1, 10, NULL, 0), DI_RESULT_OK);
	CHECK_EQUAL(MockLastImmCmd, DI_CMD_AUDIO_CFG | (1U << 16) | 10U);

	// Drive error interrupt -> DI_RESULT_DRIVE_ERROR (2)
	MockForceDriveError = true;
	CHECK_EQUAL(SendDiIoctl(IOCTL_DI_INQUIRY, 0, 0, out, sizeof(out)), DI_RESULT_DRIVE_ERROR);
}

int main(void)
{
	TestInitOpenAndInquiry();
	TestUnencryptedReadAndSecurity();
	TestUnsignedPartition();
	TestHashTable();
	TestEncryptedWiiPartitionAndClusterCache();
	TestCoverInterruptResetAndErrors();
	return TestFinish("di");
}
