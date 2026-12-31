/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	di - Disc Interface (/dev/di) resource manager

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/ipc.h>
#include <ios/printk.h>
#include <ios/syscalls.h>
#include <string.h>

#include "di.h"

#ifndef DI_TEST_BUILD
static DiState _diState;
static void* _diQueueBuffer[16] ALIGNED(16);
static void* _diIrqQueueBuffer[8] ALIGNED(16);
#endif

// Aligned DMA / crypto working buffers (64-byte aligned for Starlet AES & SHA engines)
static u8 _diRawCluster[DI_CLUSTER_RAW_SIZE] ALIGNED(64);
static u8 _diDecData[DISC_CLUSTER_DATA_SIZE] ALIGNED(64);
static DiscClusterHashes _diDecHashes ALIGNED(64);
static u8 _diH3Cache[DI_H3_WINDOW_SIZE] ALIGNED(64);
static u8 _diTicketBuf[DI_TICKET_BUF_SIZE] ALIGNED(64);
static u8 _diTmdBuf[DI_MAX_TMD_SIZE] ALIGNED(64);
static u8 _diCertBuf[DI_MAX_CERT_SIZE] ALIGNED(64);

static u32 AlignUp32(u32 value)
{
	return (value + 0x1FU) & ~0x1FU;
}

static void CloseCurrentPartition(DiState* state)
{
	if (state->TitleKeyHandle != 0)
	{
		OSIOSCDeleteObject(state->TitleKeyHandle);
		state->TitleKeyHandle = 0;
	}
	state->PartitionOpen = false;
	state->ClusterCacheValid = false;
	state->CachedClusterIndex = 0;
	state->PartitionOffset = 0;
	state->H3Offset = 0;
	state->DataOffset = 0;
	state->DataSize = 0;
	state->H3CachedWindow = DI_H3_NO_WINDOW;
	memset(state->H3WindowHashes, 0, sizeof(state->H3WindowHashes));
}

// The parts of a Wii disc that are not encrypted, in words. Games read the last two to see the drive refuse it
static bool IsUnencryptedRangeAllowed(u32 offset, u32 length)
{
	static const struct
	{
		u32 Start;
		u32 Length;
	} ranges[] = { { 0, 0x14000U }, { 0x460A0000U, 8U }, { 0x7ED40000U, 8U } };

	for (u32 i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
	{
		const u32 position = offset - ranges[i].Start;
		if (offset >= ranges[i].Start && position <= ranges[i].Length && length <= ranges[i].Length - position)
			return true;
	}

	return !OSGetDvdReadDisable();
}

static s32 HashH3Cache(u32 size, FinalShaHash hash)
{
	IOSCHashContext context;

	s32 ret = OSIOSCGenerateHash(&context, NULL, 0, InitShaState, hash);
	if (ret == IPC_SUCCESS)
		ret = OSIOSCGenerateHash(&context, _diH3Cache, size, FinalizeShaState, hash);
	return ret == IPC_SUCCESS ? DI_RESULT_OK : DI_RESULT_SECURITY;
}

// Reads a part of the hash table of the partition, it is not verified yet
static s32 ReadH3Window(DiState* state, u32 window, u32* size, FinalShaHash hash)
{
	const u32 position = window * DI_H3_WINDOW_SIZE;
	const u32 left = DI_H3_TABLE_SIZE - position;

	*size = left < DI_H3_WINDOW_SIZE ? left : DI_H3_WINDOW_SIZE;
	state->H3CachedWindow = DI_H3_NO_WINDOW;

	const u32 offset = (u32)((state->H3Offset + position) >> 2);
	const s32 res = DiExecuteDmaRead(state, DI_CMD_READ, offset, *size, _diH3Cache, *size);
	return res == DI_RESULT_OK ? HashH3Cache(*size, hash) : res;
}

// The signed TMD has the hash of the whole table. The parts that are loaded later are compared with what was read here
static s32 VerifyH3Table(DiState* state, const FinalShaHash expectedHash)
{
	IOSCHashContext context;
	FinalShaHash hash;

	if (OSIOSCGenerateHash(&context, NULL, 0, InitShaState, hash) != IPC_SUCCESS)
		return DI_RESULT_SECURITY;

	for (u32 window = 0; window < DI_H3_WINDOWS; window++)
	{
		u32 size;
		const s32 res = ReadH3Window(state, window, &size, state->H3WindowHashes[window]);
		if (res != DI_RESULT_OK)
			return res;

		const u32 command = window == DI_H3_WINDOWS - 1 ? FinalizeShaState : ContributeShaState;
		if (OSIOSCGenerateHash(&context, _diH3Cache, size, command, hash) != IPC_SUCCESS)
			return DI_RESULT_SECURITY;
	}

	return memcmp(hash, expectedHash, sizeof(hash)) == 0 ? DI_RESULT_OK : DI_RESULT_SECURITY;
}

static s32 ReadH3Entry(DiState* state, u32 h3Index, FinalShaHash outHash)
{
	if (h3Index >= DI_H3_TABLE_SIZE / sizeof(FinalShaHash))
		return DI_RESULT_INVALID;

	const u32 window = h3Index * sizeof(FinalShaHash) / DI_H3_WINDOW_SIZE;
	if (state->H3CachedWindow != window)
	{
		u32 size;
		FinalShaHash hash;
		const s32 res = ReadH3Window(state, window, &size, hash);
		if (res != DI_RESULT_OK)
			return res;

		// The disc can be another one by now
		if (memcmp(hash, state->H3WindowHashes[window], sizeof(hash)) != 0)
			return DI_RESULT_SECURITY;
		state->H3CachedWindow = window;
	}

	memcpy(outHash, _diH3Cache + (h3Index * sizeof(FinalShaHash) - window * DI_H3_WINDOW_SIZE), sizeof(FinalShaHash));
	return DI_RESULT_OK;
}

static s32 LoadAndDecryptCluster(DiState* state, u32 clusterIndex)
{
	if (state->ClusterCacheValid && state->CachedClusterIndex == clusterIndex)
		return DI_RESULT_OK;

	u64 clusterByteOffset = (u64)clusterIndex * DI_CLUSTER_RAW_SIZE;
	if (state->DataSize != 0 && clusterByteOffset + DI_CLUSTER_RAW_SIZE > state->DataSize)
		return DI_RESULT_INVALID;

	// The buffer of the cached cluster is used for this one, also when it turns out to be invalid
	state->ClusterCacheValid = false;

	u64 rawDiscOffset = state->DataOffset + clusterByteOffset;
	s32 res = DiExecuteDmaRead(state, DI_CMD_READ, (u32)(rawDiscOffset >> 2), DI_CLUSTER_RAW_SIZE, _diRawCluster,
	                           DI_CLUSTER_RAW_SIZE);
	if (res != DI_RESULT_OK)
		return res;

	// Bytes 0x3D0..0x3DF of the ENCRYPTED hash block serve as the AES-128-CBC IV for the 0x7C00 data payload
	u8 dataIv[16] ALIGNED(16);
	u8 hashIv[16] ALIGNED(16);
	memcpy(dataIv, _diRawCluster + 0x3D0U, sizeof(dataIv));
	memset(hashIv, 0, sizeof(hashIv));

	if (OSIOSCDecrypt(state->TitleKeyHandle, hashIv, _diRawCluster, sizeof(DiscClusterHashes), &_diDecHashes) !=
	    IPC_SUCCESS)
		return DI_RESULT_SECURITY;

	if (OSIOSCDecrypt(state->TitleKeyHandle, dataIv, _diRawCluster + sizeof(DiscClusterHashes),
	                  DISC_CLUSTER_DATA_SIZE, _diDecData) != IPC_SUCCESS)
		return DI_RESULT_SECURITY;

	FinalShaHash h3Hash;
	u32 h3Index = clusterIndex / (DISC_HASHES_PER_LEVEL * DISC_HASHES_PER_LEVEL);
	res = ReadH3Entry(state, h3Index, h3Hash);
	if (res != DI_RESULT_OK)
		return res;

	u32 h1Index = clusterIndex % DISC_HASHES_PER_LEVEL;
	u32 h2Index = (clusterIndex / DISC_HASHES_PER_LEVEL) % DISC_HASHES_PER_LEVEL;
	if (OSIOSCCheckDiHashes(_diDecData, &_diDecHashes, h1Index, h2Index, h3Hash) != IPC_SUCCESS)
		return DI_RESULT_SECURITY;

	state->ClusterCacheValid = true;
	state->CachedClusterIndex = clusterIndex;
	return DI_RESULT_OK;
}

static s32 ReadEncryptedPartition(DiState* state, u64 logicalOffset, u32 length, void* out)
{
	u8* dst = (u8*)out;
	u32 remaining = length;
	u64 cursor = logicalOffset;

	while (remaining > 0)
	{
		u32 clusterIndex = (u32)(cursor / DISC_CLUSTER_DATA_SIZE);
		u32 offsetInCluster = (u32)(cursor % DISC_CLUSTER_DATA_SIZE);
		u32 chunk = DISC_CLUSTER_DATA_SIZE - offsetInCluster;
		if (chunk > remaining)
			chunk = remaining;

		s32 res = LoadAndDecryptCluster(state, clusterIndex);
		if (res != DI_RESULT_OK)
			return res;

		memcpy(dst, _diDecData + offsetInCluster, chunk);
		dst += chunk;
		cursor += chunk;
		remaining -= chunk;
	}

	OSDCFlushRange(out, length);
	return DI_RESULT_OK;
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, DI_DEVICE_PATH) == 0)
		return DI_FD_HANDLE;

	return IPC_ENOENT;
}

static s32 HandleClose(DiState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != DI_FD_HANDLE)
		return IPC_EINVAL;

	if (state->CoverCloseWaitMsg != NULL)
	{
		IpcMessage* waitMsg = state->CoverCloseWaitMsg;
		state->CoverCloseWaitMsg = NULL;
		OSRegisterEventHandler(IRQ_DI, state->IrqQueueId, DI_MSG_IRQ);
		OSResourceReply(waitMsg, DI_RESULT_BREAK);
	}

	return IPC_SUCCESS;
}

static s32 HandleIoctl(DiState* state, IpcMessage* message, bool* isAsync)
{
	const IoctlMessage* ioctl = &message->Request.Message.Ioctl;
	const u32* in = (const u32*)ioctl->InputBuffer;
	u32* out = (u32*)ioctl->IoBuffer;

	if (message->Request.FileDescriptor != DI_FD_HANDLE)
		return IPC_EINVAL;

	if (in == NULL || ioctl->InputLength < DI_COMMAND_BUFFER_SIZE)
		return DI_RESULT_INVALID;

	switch (ioctl->Ioctl)
	{
		case IOCTL_DI_INQUIRY:
		{
			if (out == NULL || ioctl->IoLength < DI_COMMAND_BUFFER_SIZE)
				return DI_RESULT_INVALID;
			return DiExecuteDmaRead(state, DI_CMD_INQUIRY, 0, 0, out, DI_COMMAND_BUFFER_SIZE);
		}

		case IOCTL_DI_READDISKID:
		{
			if (out == NULL || ioctl->IoLength < DI_COMMAND_BUFFER_SIZE)
				return DI_RESULT_INVALID;
			return DiExecuteDmaRead(state, DI_CMD_READ_DISKID, 0, DI_COMMAND_BUFFER_SIZE, out, DI_COMMAND_BUFFER_SIZE);
		}

		case IOCTL_DI_READ:
		{
			if (!state->PartitionOpen)
				return DI_RESULT_SECURITY;

			u32 length = in[1];
			u32 offsetWords = in[2];
			if (out == NULL || ioctl->IoLength < length || length == 0 || (length & 0x1FU) != 0)
				return DI_RESULT_INVALID;

			return ReadEncryptedPartition(state, ((u64)offsetWords) << 2, length, out);
		}

		case IOCTL_DI_UNENCRYPTEDREAD:
		{
			u32 length = in[1];
			u32 offsetWords = in[2];
			if (out == NULL || ioctl->IoLength < length || length == 0 || (length & 0x1FU) != 0)
				return DI_RESULT_INVALID;

			if (!IsUnencryptedRangeAllowed(offsetWords, length >> 2))
				return DI_RESULT_SECURITY;

			return DiExecuteDmaRead(state, DI_CMD_READ, offsetWords, length, out, length);
		}

		case IOCTL_DI_WAITFORCOVERCLOSE:
		{
			if ((DiReadCoverRegister() & DICVR_CVR) == 0)
				return DI_RESULT_COVER_CLOSED;

			if (state->CoverCloseWaitMsg != NULL)
				return IPC_EEXIST;

			state->CoverCloseWaitMsg = message;
			OSRegisterEventHandler(IRQ_DI, state->QueueId, DI_MSG_IRQ);
			DiUnmaskCoverInterrupt();
			OSClearAndEnableDIInterrupt();
			*isAsync = true;
			return IPC_SUCCESS;
		}

		case IOCTL_DI_GETCOVERREG:
		{
			if (out == NULL || ioctl->IoLength < sizeof(u32))
				return DI_RESULT_INVALID;
			out[0] = DiReadCoverRegister();
			OSDCFlushRange(out, sizeof(u32));
			return DI_RESULT_OK;
		}

		case IOCTL_DI_NOTIFYRESET:
		{
			state->LastError = 0;
			CloseCurrentPartition(state);
			DiResetStatus();
			// A client that waits for the cover still needs the interrupt
			if (state->CoverCloseWaitMsg == NULL)
				DiMaskCoverInterrupt();
			return DI_RESULT_OK;
		}

		case IOCTL_DI_MASKCOVERINT:
		{
			if (state->CoverCloseWaitMsg == NULL)
				DiMaskCoverInterrupt();
			return DI_RESULT_OK;
		}

		case IOCTL_DI_CLEARCOVERINT:
		{
			DiClearCoverInterrupt();
			return DI_RESULT_OK;
		}

		case IOCTL_DI_GETCOVERSTATUS:
		{
			if (out == NULL || ioctl->IoLength < sizeof(u32))
				return DI_RESULT_INVALID;
			out[0] = (DiReadCoverRegister() & DICVR_CVR) ? DI_COVER_STATUS_OPEN : DI_COVER_STATUS_CLOSED;
			OSDCFlushRange(out, sizeof(u32));
			return DI_RESULT_OK;
		}

		case IOCTL_DI_UNMASKCOVERINT:
		{
			DiUnmaskCoverInterrupt();
			return DI_RESULT_OK;
		}

		case IOCTL_DI_RESET:
		{
			bool spinup = (in[1] != 0);
			CloseCurrentPartition(state);
			DiResetDrive(state, spinup);
			return DI_RESULT_OK;
		}

		case IOCTL_DI_CLOSEPARTITION:
		{
			CloseCurrentPartition(state);
			return DI_RESULT_OK;
		}

		case IOCTL_DI_ENABLEDVDVIDEO:
		{
			// in[1] != 0 enables DVD video (clears DIFLAGS_NO_DVD), 0 disables it
			bool disableDvd = (in[1] == 0);
			OSSetDvdReadDisable(disableDvd);
			return IPC_SUCCESS;
		}

		case IOCTL_DI_GETSTATUSREG:
		{
			if (out == NULL || ioctl->IoLength < sizeof(u32))
				return DI_RESULT_INVALID;
			out[0] = DiReadStatusRegister();
			OSDCFlushRange(out, sizeof(u32));
			return DI_RESULT_OK;
		}

		case IOCTL_DI_REQUESTERROR:
		{
			if (out == NULL || ioctl->IoLength < sizeof(u32))
				return DI_RESULT_INVALID;
			u32 err = 0;
			s32 res = DiExecuteImmediate(state, DI_CMD_REQ_ERROR, 0, 0, &err);
			if (res == DI_RESULT_OK)
			{
				state->LastError = err;
				out[0] = err;
				OSDCFlushRange(out, sizeof(u32));
			}
			return res;
		}

		case IOCTL_DI_STOPMOTOR:
		{
			u32 flags = ((in[1] & 1U) << 17) | ((in[2] & 1U) << 20);
			return DiExecuteImmediate(state, DI_CMD_STOP_MOTOR | flags, 0, 0, NULL);
		}

		case IOCTL_DI_AUDIOBUFFERCONFIG:
		{
			u32 enable = (in[1] != 0) ? (1U << 16) : 0U;
			u32 size = in[2] & 0x0FU;
			return DiExecuteImmediate(state, DI_CMD_AUDIO_CFG | enable | size, 0, 0, NULL);
		}

		default:
			return DI_RESULT_BAD_ARGUMENT;
	}
}

static s32 HandleIoctlv(DiState* state, IpcMessage* message)
{
	const IoctlvMessage* ioctlv = &message->Request.Message.Ioctlv;

	if (message->Request.FileDescriptor != DI_FD_HANDLE)
		return IPC_EINVAL;

	if (ioctlv->Ioctl != IOCTL_DI_OPENPARTITION)
		return DI_RESULT_BAD_ARGUMENT;

	// DVDLowOpenPartition: 3 input vectors (cmd, ticket, certs), 2 output vectors (tmd, es_error)
	if (ioctlv->InputArgc != 3 || ioctlv->IoArgc != 2)
		return DI_RESULT_INVALID;

	const IoctlvMessageData* vec = ioctlv->MessageData;
	if (vec[0].Data == NULL || vec[0].Length < DI_COMMAND_BUFFER_SIZE)
		return DI_RESULT_INVALID;

	if (state->PartitionOpen)
		return DI_RESULT_BAD_ARGUMENT;

	const u32* cmd = (const u32*)vec[0].Data;
	u64 partOffset = ((u64)cmd[1]) << 2;

	// Read Wii partition header metadata at partOffset + 0x2A0 (32 bytes):
	// [0]=+0x2A0 (tail of ticket), [1]=TmdSize, [2]=TmdOffset>>2, [3]=CertSize,
	// [4]=CertOffset>>2, [5]=H3Offset>>2, [6]=DataOffset>>2, [7]=DataSize>>2
	u32 partHdr[8] ALIGNED(32);
	memset(partHdr, 0, sizeof(partHdr));
	s32 res = DiExecuteDmaRead(state, DI_CMD_READ, (u32)((partOffset + 0x2A0ULL) >> 2), sizeof(partHdr), partHdr,
	                           sizeof(partHdr));
	if (res != DI_RESULT_OK)
		return res;

	u32 tmdSize = partHdr[1];
	u64 tmdOff = ((u64)partHdr[2]) << 2;
	u32 certSize = partHdr[3];
	u64 certOff = ((u64)partHdr[4]) << 2;
	u64 h3Off = ((u64)partHdr[5]) << 2;
	u64 dataOff = ((u64)partHdr[6]) << 2;
	u64 dataSz = ((u64)partHdr[7]) << 2;

	// Without a signed TMD nothing on the partition can be verified
	if (tmdSize == 0 || tmdOff == 0 || certSize == 0 || certOff == 0 || h3Off == 0)
		return DI_RESULT_SECURITY;

	if (tmdSize > DI_MAX_TMD_SIZE || certSize > DI_MAX_CERT_SIZE)
		return DI_RESULT_INVALID;

	// Ticket: caller override in vec[1] or read 0x2A4 bytes from partition start
	const void* ticketPtr = _diTicketBuf;
	if (vec[1].Data != NULL && vec[1].Length == DI_TICKET_SIZE)
	{
		ticketPtr = vec[1].Data;
	}
	else
	{
		res = DiExecuteDmaRead(state, DI_CMD_READ, (u32)(partOffset >> 2), DI_TICKET_BUF_SIZE, _diTicketBuf,
		                       DI_TICKET_BUF_SIZE);
		if (res != DI_RESULT_OK)
			return res;
	}

	// TMD: read from disc and copy to caller vec[3] if supplied
	u32 tmdReadLen = AlignUp32(tmdSize);
	if (tmdReadLen > DI_MAX_TMD_SIZE)
		return DI_RESULT_INVALID;
	res = DiExecuteDmaRead(state, DI_CMD_READ, (u32)((partOffset + tmdOff) >> 2), tmdReadLen, _diTmdBuf,
	                       tmdReadLen);
	if (res != DI_RESULT_OK)
		return res;

	if (vec[3].Data != NULL && vec[3].Length >= tmdSize)
	{
		memcpy(vec[3].Data, _diTmdBuf, tmdSize);
		OSDCFlushRange(vec[3].Data, tmdSize);
	}

	// Certificate chain: caller override in vec[2] or read from disc
	const void* certPtr = _diCertBuf;
	u32 certLen = certSize;
	if (vec[2].Data != NULL && vec[2].Length > 0)
	{
		certPtr = vec[2].Data;
		certLen = vec[2].Length;
	}
	else
	{
		u32 certReadLen = AlignUp32(certSize);
		if (certReadLen > DI_MAX_CERT_SIZE)
			return DI_RESULT_INVALID;
		res = DiExecuteDmaRead(state, DI_CMD_READ, (u32)((partOffset + certOff) >> 2), certReadLen, _diCertBuf,
		                       certReadLen);
		if (res != DI_RESULT_OK)
			return res;
	}

	s32 esFd = OSOpenFD(ES_DEVICE_PATH, 0);
	if (esFd < 0)
		return DI_RESULT_SECURITY;

	u32 keyHandle = 0;
	FinalShaHash h3Hash;
	memset(h3Hash, 0, sizeof(h3Hash));

	IoctlvMessageData esVecs[6];
	esVecs[0].Data = (void*)certPtr;
	esVecs[0].Length = certLen;
	esVecs[1].Data = NULL;
	esVecs[1].Length = 0;
	esVecs[2].Data = (void*)ticketPtr;
	esVecs[2].Length = DI_TICKET_SIZE;
	esVecs[3].Data = _diTmdBuf;
	esVecs[3].Length = tmdSize;
	esVecs[4].Data = &keyHandle;
	esVecs[4].Length = sizeof(keyHandle);
	esVecs[5].Data = h3Hash;
	esVecs[5].Length = sizeof(h3Hash);

	s32 esRet = OSIoctlvFD(esFd, ES_IOCTLV_DIVERIFY, 4, 2, esVecs);
	OSCloseFD(esFd);

	if (vec[4].Data != NULL && vec[4].Length >= sizeof(u32))
	{
		*(s32*)vec[4].Data = esRet;
		OSDCFlushRange(vec[4].Data, sizeof(u32));
	}

	if (esRet != IPC_SUCCESS)
		return DI_RESULT_VERIFY_ERROR;

	state->PartitionOffset = partOffset;
	state->H3Offset = partOffset + h3Off;
	state->DataOffset = partOffset + dataOff;
	state->DataSize = dataSz;
	state->TitleKeyHandle = keyHandle;

	res = VerifyH3Table(state, h3Hash);
	if (res != DI_RESULT_OK)
	{
		CloseCurrentPartition(state);
		return res;
	}

	state->PartitionOpen = true;
	return DI_RESULT_OK;
}

s32 DiInit(DiState* state, void** queueBuf, u32 queueLen, void** irqQueueBuf, u32 irqQueueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->IrqQueueId = -1;
	state->H3CachedWindow = DI_H3_NO_WINDOW;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSCreateMessageQueue(irqQueueBuf, irqQueueLen);
	if (ret < 0)
		return ret;
	state->IrqQueueId = ret;

	DiHardwareInit(state);

	if (OSRegisterEventHandler(IRQ_DI, state->IrqQueueId, DI_MSG_IRQ) == IPC_SUCCESS)
		OSClearAndEnableDIInterrupt();

	ret = OSRegisterResourceManager(DI_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void DiProcessMessage(DiState* state, void* rawMessage)
{
	if (rawMessage == DI_MSG_IRQ)
	{
		if (state->CoverCloseWaitMsg != NULL && (DiReadCoverRegister() & DICVR_CVR) == 0)
		{
			DiClearCoverInterrupt();
			IpcMessage* waitMsg = state->CoverCloseWaitMsg;
			state->CoverCloseWaitMsg = NULL;
			OSRegisterEventHandler(IRQ_DI, state->IrqQueueId, DI_MSG_IRQ);
			OSResourceReply(waitMsg, DI_RESULT_COVER_CLOSED);
		}
		OSClearAndEnableDIInterrupt();
		return;
	}

	IpcMessage* message = (IpcMessage*)rawMessage;
	bool isAsync = false;
	s32 result = DI_RESULT_INVALID;

	switch (message->Request.Command)
	{
		case IOS_OPEN:
			result = HandleOpen(&message->Request);
			break;
		case IOS_CLOSE:
			result = HandleClose(state, &message->Request);
			break;
		case IOS_IOCTL:
			result = HandleIoctl(state, message, &isAsync);
			break;
		case IOS_IOCTLV:
			result = HandleIoctlv(state, message);
			break;
		default:
			result = DI_RESULT_INVALID;
			break;
	}

	if (!isAsync || result < 0)
		OSResourceReply(message, result);
}

#ifndef DI_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: DI: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = DiInit(&_diState, _diQueueBuffer, sizeof(_diQueueBuffer) / sizeof(_diQueueBuffer[0]),
	                 _diIrqQueueBuffer, sizeof(_diIrqQueueBuffer) / sizeof(_diIrqQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		void* rawMessage = NULL;
		ret = OSReceiveMessage(_diState.QueueId, &rawMessage, 0);
		if (ret < 0)
			continue;

		DiProcessMessage(&_diState, rawMessage);
	}

	return 0;
}
#endif
