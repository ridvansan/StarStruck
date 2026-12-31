/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	so_test - unit tests for SO (/dev/net/ip/top) socket stack

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/so.h>
#include <ios/syscalls.h>
#include <string.h>

#include "runtime/test.h"
#include "so.h"

// ---- Mock IOS syscalls ----

static s32 LastReplyResult;
static u32 ReplyCount;
static s32 NextQueueId;

s32 OSCreateMessageQueue(void* ptr UNUSED, u32 size UNUSED)
{
	return ++NextQueueId;
}

s32 OSRegisterResourceManager(const char* devicePath, const s32 queueid UNUSED)
{
	CHECK(strcmp(devicePath, SO_DEVICE_PATH) == 0);
	return IPC_SUCCESS;
}

s32 OSResourceReply(IpcMessage* message UNUSED, s32 requestReturnValue)
{
	LastReplyResult = requestReturnValue;
	ReplyCount++;
	return IPC_SUCCESS;
}

void OSDCFlushRange(const void* start UNUSED, u32 size UNUSED)
{
}

// ---- Helpers ----

static SoState State;
static void* QueueBuf[16];

static void ResetEnv(void)
{
	LastReplyResult = 0;
	ReplyCount = 0;
	NextQueueId = 0;
	CHECK_EQUAL(SoInit(&State, QueueBuf, 16), IPC_SUCCESS);
}

static s32 SendOpen(const char* path)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_OPEN;
	msg.Request.Message.Open.Filepath = (char*)path;
	SoProcessMessage(&State, &msg);
	return LastReplyResult;
}

static s32 SendIoctl(u32 ioctl, void* inBuf, u32 inLen, void* outBuf, u32 outLen)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTL;
	msg.Request.FileDescriptor = SO_FD_HANDLE;
	msg.Request.Message.Ioctl.Ioctl = ioctl;
	msg.Request.Message.Ioctl.InputBuffer = inBuf;
	msg.Request.Message.Ioctl.InputLength = inLen;
	msg.Request.Message.Ioctl.IoBuffer = outBuf;
	msg.Request.Message.Ioctl.IoLength = outLen;
	SoProcessMessage(&State, &msg);
	return LastReplyResult;
}

static s32 SendIoctlv(u32 ioctl, u32 inCount, u32 ioCount, IoctlvMessageData* vecs)
{
	IpcMessage msg;
	memset(&msg, 0, sizeof(msg));
	msg.Request.Command = IOS_IOCTLV;
	msg.Request.FileDescriptor = SO_FD_HANDLE;
	msg.Request.Message.Ioctlv.Ioctl = ioctl;
	msg.Request.Message.Ioctlv.InputArgc = inCount;
	msg.Request.Message.Ioctlv.IoArgc = ioCount;
	msg.Request.Message.Ioctlv.MessageData = vecs;
	SoProcessMessage(&State, &msg);
	return LastReplyResult;
}

// ---- Tests ----

static void TestStartupHostIdFcntlAndSockOpt(void)
{
	ResetEnv();
	CHECK_EQUAL(SendOpen(SO_DEVICE_PATH), SO_FD_HANDLE);
	CHECK_EQUAL(SendOpen("/dev/net/ip/bad"), IPC_ENOENT);

	CHECK_EQUAL(SendIoctl(IOCTL_SO_STARTUP, NULL, 0, NULL, 0), SO_OK);
	CHECK(State.Started);
	CHECK_EQUAL((u32)SendIoctl(IOCTL_SO_GETHOSTID, NULL, 0, NULL, 0), SO_DEFAULT_HOSTID);

	u32 sockArgs[3] = { SO_AF_INET, SO_SOCK_STREAM, 0 };
	s32 fd = SendIoctl(IOCTL_SO_SOCKET, sockArgs, sizeof(sockArgs), NULL, 0);
	CHECK(fd >= 0);

	// fcntl non-blocking
	u32 fcntlSet[3] = { (u32)fd, SO_F_SETFL, SO_O_NONBLOCK };
	CHECK_EQUAL(SendIoctl(IOCTL_SO_FCNTL, fcntlSet, sizeof(fcntlSet), NULL, 0), SO_OK);
	u32 fcntlGet[3] = { (u32)fd, SO_F_GETFL, 0 };
	CHECK_EQUAL(SendIoctl(IOCTL_SO_FCNTL, fcntlGet, sizeof(fcntlGet), NULL, 0), (s32)SO_O_NONBLOCK);

	// setsockopt / getsockopt SO_REUSEADDR
	u32 setOpt[5] = { (u32)fd, SO_SOL_SOCKET, SO_OPT_REUSEADDR, 4, 1 };
	CHECK_EQUAL(SendIoctl(IOCTL_SO_SETSOCKOPT, setOpt, sizeof(setOpt), NULL, 0), SO_OK);
	u32 getOptIn[3] = { (u32)fd, SO_SOL_SOCKET, SO_OPT_REUSEADDR };
	u32 getOptOut[5] = { 0 };
	CHECK_EQUAL(SendIoctl(IOCTL_SO_GETSOCKOPT, getOptIn, sizeof(getOptIn), getOptOut, sizeof(getOptOut)), SO_OK);
	CHECK_EQUAL(getOptOut[4], 1U);

	CHECK_EQUAL(SendIoctl(IOCTL_SO_CLOSE, &fd, sizeof(fd), NULL, 0), SO_OK);
	CHECK_EQUAL(SendIoctl(IOCTL_SO_CLOSE, &fd, sizeof(fd), NULL, 0), SO_EBADF);
}

static void TestTcpLoopbackAcceptSendRecvPollShutdown(void)
{
	ResetEnv();
	u32 streamArgs[3] = { SO_AF_INET, SO_SOCK_STREAM, 0 };
	s32 listener = SendIoctl(IOCTL_SO_SOCKET, streamArgs, sizeof(streamArgs), NULL, 0);
	s32 client = SendIoctl(IOCTL_SO_SOCKET, streamArgs, sizeof(streamArgs), NULL, 0);
	CHECK(listener >= 0 && client >= 0);

	// Bind listener to port 8080 & listen
	u8 bindBuf[16];
	memset(bindBuf, 0, sizeof(bindBuf));
	SoSockAddrIn addr = { sizeof(SoSockAddrIn), SO_AF_INET, 8080, SO_DEFAULT_HOSTID };
	memcpy(bindBuf, &listener, 4);
	u32 hasAddr = 1;
	memcpy(bindBuf + 4, &hasAddr, 4);
	memcpy(bindBuf + 8, &addr, sizeof(addr));
	CHECK_EQUAL(SendIoctl(IOCTL_SO_BIND, bindBuf, sizeof(bindBuf), NULL, 0), SO_OK);

	// Verify getsockname
	SoSockAddrIn localOut;
	CHECK_EQUAL(SendIoctl(IOCTL_SO_GETSOCKNAME, &listener, 4, &localOut, sizeof(localOut)), SO_OK);
	CHECK_EQUAL(localOut.Port, 8080U);

	u32 listenArgs[2] = { (u32)listener, 4 };
	CHECK_EQUAL(SendIoctl(IOCTL_SO_LISTEN, listenArgs, sizeof(listenArgs), NULL, 0), SO_OK);

	// Connect client -> port 8080
	memcpy(bindBuf, &client, 4);
	CHECK_EQUAL(SendIoctl(IOCTL_SO_CONNECT, bindBuf, sizeof(bindBuf), NULL, 0), SO_OK);

	// Poll listener reports POLLIN for pending connection
	SoPollFd pfd = { listener, SO_POLLIN, 0 };
	CHECK_EQUAL(SendIoctl(IOCTL_SO_POLL, NULL, 0, &pfd, sizeof(pfd)), 1);
	CHECK((pfd.Revents & SO_POLLIN) != 0);

	// Accept returns paired server socket
	SoSockAddrIn peerAddr;
	s32 server = SendIoctl(IOCTL_SO_ACCEPT, &listener, 4, &peerAddr, sizeof(peerAddr));
	CHECK(server >= 0);

	// Send "HELLO WII" from client -> receive on server
	const char msg[] = "HELLO WII";
	u32 sendParams[3] = { (u32)client, 0, 0 };
	IoctlvMessageData sendVecs[2] = { { (void*)msg, sizeof(msg) }, { sendParams, sizeof(sendParams) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_SENDTO, 2, 0, sendVecs), (s32)sizeof(msg));

	char rxBuf[32];
	memset(rxBuf, 0, sizeof(rxBuf));
	u32 recvParams[2] = { (u32)server, 0 };
	IoctlvMessageData recvVecs[2] = { { recvParams, sizeof(recvParams) }, { rxBuf, sizeof(rxBuf) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_RECVFROM, 1, 1, recvVecs), (s32)sizeof(msg));
	CHECK_BYTES(rxBuf, msg, sizeof(msg));

	// Shutdown write on client -> server recv returns 0 (EOF) & poll reports POLLHUP
	u32 shutArgs[2] = { (u32)client, SO_SHUT_WR };
	CHECK_EQUAL(SendIoctl(IOCTL_SO_SHUTDOWN, shutArgs, sizeof(shutArgs), NULL, 0), SO_OK);
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_RECVFROM, 1, 1, recvVecs), 0);

	SoPollFd serverPoll = { server, SO_POLLIN, 0 };
	CHECK_EQUAL(SendIoctl(IOCTL_SO_POLL, NULL, 0, &serverPoll, sizeof(serverPoll)), 1);
	CHECK((serverPoll.Revents & SO_POLLHUP) != 0);
}

static void TestUdpLoopbackSendRecv(void)
{
	ResetEnv();
	u32 dgramArgs[3] = { SO_AF_INET, SO_SOCK_DGRAM, 0 };
	s32 rxSock = SendIoctl(IOCTL_SO_SOCKET, dgramArgs, sizeof(dgramArgs), NULL, 0);
	s32 txSock = SendIoctl(IOCTL_SO_SOCKET, dgramArgs, sizeof(dgramArgs), NULL, 0);
	CHECK(rxSock >= 0 && txSock >= 0);

	// Bind rxSock to port 5353
	u8 bindBuf[16];
	SoSockAddrIn dst = { sizeof(SoSockAddrIn), SO_AF_INET, 5353, SO_DEFAULT_HOSTID };
	u32 hasAddr = 1;
	memcpy(bindBuf, &rxSock, 4);
	memcpy(bindBuf + 4, &hasAddr, 4);
	memcpy(bindBuf + 8, &dst, sizeof(dst));
	CHECK_EQUAL(SendIoctl(IOCTL_SO_BIND, bindBuf, sizeof(bindBuf), NULL, 0), SO_OK);

	// Send UDP datagram from txSock -> 5353
	const u8 pkt[6] = { 1, 2, 3, 4, 5, 6 };
	u8 sendParams[20];
	memset(sendParams, 0, sizeof(sendParams));
	memcpy(sendParams, &txSock, 4);
	memcpy(sendParams + 8, &hasAddr, 4);
	memcpy(sendParams + 12, &dst, sizeof(dst));
	IoctlvMessageData sendVecs[2] = { { (void*)pkt, sizeof(pkt) }, { sendParams, sizeof(sendParams) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_SENDTO, 2, 0, sendVecs), 6);

	u8 outBuf[16];
	SoSockAddrIn fromAddr;
	memset(&fromAddr, 0, sizeof(fromAddr));
	u32 recvParams[2] = { (u32)rxSock, 0 };
	IoctlvMessageData recvVecs[3] = {
		{ recvParams, sizeof(recvParams) },
		{ outBuf, sizeof(outBuf) },
		{ &fromAddr, sizeof(fromAddr) },
	};
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_RECVFROM, 1, 2, recvVecs), 6);
	CHECK_BYTES(outBuf, pkt, 6);
	CHECK(fromAddr.Port >= 49152U);
}

static void TestIpv4ParsingInterfaceOptsAndDns(void)
{
	ResetEnv();

	// inet_aton & inet_ntop round-trip
	u32 ipOut = 0;
	CHECK_EQUAL(SendIoctl(IOCTL_SO_INETATON, (void*)"192.168.1.42", 13, &ipOut, sizeof(ipOut)), 1);
	CHECK_EQUAL(ipOut, 0xC0A8012AU);
	CHECK_EQUAL(SendIoctl(IOCTL_SO_INETATON, (void*)"999.1.2.3", 10, &ipOut, sizeof(ipOut)), 0);

	u32 ntopIn[2] = { SO_AF_INET, 0xC0A8012AU };
	char ntopOut[32];
	memset(ntopOut, 0, sizeof(ntopOut));
	CHECK_EQUAL(SendIoctl(IOCTL_SO_INETNTOP, ntopIn, sizeof(ntopIn), ntopOut, sizeof(ntopOut)), SO_OK);
	CHECK(strcmp(ntopOut, "192.168.1.42") == 0);

	// gethostbyname localhost & dotted-quad
	u32 hostOut[8];
	CHECK_EQUAL(SendIoctl(IOCTL_SO_GETHOSTBYNAME, (void*)"localhost", 10, hostOut, sizeof(hostOut)), SO_OK);
	CHECK_EQUAL(hostOut[0], SO_DEFAULT_HOSTID);

	// SETINTERFACEOPT / GETINTERFACEOPT for IP & DNS
	u32 ifKey[2] = { 0, SO_IFOPT_IP };
	u32 newIp = 0x0A000005U;
	IoctlvMessageData setVec[2] = { { ifKey, sizeof(ifKey) }, { &newIp, sizeof(newIp) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_SETINTERFACEOPT, 2, 0, setVec), SO_OK);

	u32 readIp = 0;
	u32 readLen = 0;
	IoctlvMessageData getVec[3] = { { ifKey, sizeof(ifKey) }, { &readIp, sizeof(readIp) }, { &readLen, sizeof(readLen) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_GETINTERFACEOPT, 1, 2, getVec), SO_OK);
	CHECK_EQUAL(readIp, 0x0A000005U);
	CHECK_EQUAL(readLen, 4U);
	CHECK_EQUAL((u32)SendIoctl(IOCTL_SO_GETHOSTID, NULL, 0, NULL, 0), 0x0A000005U);
}

static void TestEthernetArpAndIpv4UdpIngress(void)
{
	ResetEnv();
	State.HostId = 0xC0A80164U; // 192.168.1.100

	// 1. ARP Request for 192.168.1.100 -> SO generates 42-byte Ethernet ARP Reply with Wii MAC
	u8 arpReq[42];
	memset(arpReq, 0, sizeof(arpReq));
	memset(arpReq, 0xFF, 6);
	arpReq[6] = 0xAA;
	arpReq[11] = 0xBB;
	arpReq[12] = 0x08;
	arpReq[13] = 0x06;
	arpReq[15] = 0x01;
	arpReq[16] = 0x08;
	arpReq[18] = 6;
	arpReq[19] = 4;
	arpReq[21] = 1; // ARP Request
	arpReq[22] = 0xAA;
	arpReq[27] = 0xBB;
	arpReq[38] = 192;
	arpReq[39] = 168;
	arpReq[40] = 1;
	arpReq[41] = 100;

	u8 arpReply[64];
	memset(arpReply, 0, sizeof(arpReply));
	IoctlvMessageData arpVecs[2] = { { arpReq, sizeof(arpReq) }, { arpReply, sizeof(arpReply) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_INJECT_RX_FRAME, 1, 1, arpVecs), 42);
	CHECK_EQUAL(arpReply[21], 2U); // ARP Reply
	CHECK_EQUAL(arpReply[22], 0x00U);
	CHECK_EQUAL(arpReply[24], 0xABU); // Wii OUI MAC

	// 2. Ethernet + IPv4 (valid RFC 791 checksum) + UDP frame delivered straight to bound UDP socket!
	u32 dgramArgs[3] = { SO_AF_INET, SO_SOCK_DGRAM, 0 };
	s32 udpSock = SendIoctl(IOCTL_SO_SOCKET, dgramArgs, sizeof(dgramArgs), NULL, 0);
	u8 bindBuf[16];
	SoSockAddrIn baddr = { sizeof(SoSockAddrIn), SO_AF_INET, 9000, State.HostId };
	u32 hasAddr = 1;
	memcpy(bindBuf, &udpSock, 4);
	memcpy(bindBuf + 4, &hasAddr, 4);
	memcpy(bindBuf + 8, &baddr, sizeof(baddr));
	CHECK_EQUAL(SendIoctl(IOCTL_SO_BIND, bindBuf, sizeof(bindBuf), NULL, 0), SO_OK);

	const char payload[] = "WIILAN";
	u8 ethUdp[14 + 20 + 8 + 6];
	memset(ethUdp, 0, sizeof(ethUdp));
	ethUdp[12] = 0x08;
	ethUdp[13] = 0x00;
	u8* ip = ethUdp + 14;
	ip[0] = 0x45;
	ip[3] = 20 + 8 + 6;
	ip[8] = 64;
	ip[9] = 17; // UDP
	ip[12] = 192;
	ip[13] = 168;
	ip[14] = 1;
	ip[15] = 1;
	ip[16] = 192;
	ip[17] = 168;
	ip[18] = 1;
	ip[19] = 100;
	// Compute IPv4 header checksum
	u32 sum = 0;
	for (u32 i = 0; i < 20; i += 2)
		sum += ((u32)ip[i] << 8) | ip[i + 1];
	while (sum >> 16)
		sum = (sum & 0xFFFFU) + (sum >> 16);
	u16 csum = (u16)(~sum & 0xFFFFU);
	ip[10] = (u8)(csum >> 8);
	ip[11] = (u8)(csum & 0xFF);

	u8* udp = ip + 20;
	udp[0] = 0x10;
	udp[1] = 0x01; // src port 4097
	udp[2] = (u8)(9000 >> 8);
	udp[3] = (u8)(9000 & 0xFF);
	udp[5] = 8 + 6;
	memcpy(udp + 8, payload, 6);

	IoctlvMessageData ethVec[1] = { { ethUdp, sizeof(ethUdp) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_INJECT_RX_FRAME, 1, 0, ethVec), 6);

	char outBuf[16];
	SoSockAddrIn fromAddr;
	memset(outBuf, 0, sizeof(outBuf));
	u32 recvParams[2] = { (u32)udpSock, 0 };
	IoctlvMessageData recvVecs[3] = { { recvParams, sizeof(recvParams) }, { outBuf, sizeof(outBuf) }, { &fromAddr, sizeof(fromAddr) } };
	CHECK_EQUAL(SendIoctlv(IOCTLV_SO_RECVFROM, 1, 2, recvVecs), 6);
	CHECK_BYTES(outBuf, payload, 6);
	CHECK_EQUAL(fromAddr.Addr, 0xC0A80101U);
	CHECK_EQUAL(fromAddr.Port, 4097U);
}

int main(void)
{
	TestStartupHostIdFcntlAndSockOpt();
	TestTcpLoopbackAcceptSendRecvPollShutdown();
	TestUdpLoopbackSendRecv();
	TestIpv4ParsingInterfaceOptsAndDns();
	TestEthernetArpAndIpv4UdpIngress();
	return TestFinish("so");
}
