/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	so - Network Socket Manager (/dev/net/ip/top) resource manager

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/printk.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "so.h"

#ifndef SO_TEST_BUILD
static SoState _soState;
static void* _soQueueBuffer[16] ALIGNED(16);
#endif

static SoSocket* GetSocket(SoState* state, s32 sfd)
{
	if (sfd < 0 || sfd >= (s32)SO_MAX_SOCKETS)
		return NULL;
	if (!state->Sockets[sfd].InUse)
		return NULL;
	return &state->Sockets[sfd];
}

static u16 AllocEphemeralPort(SoState* state)
{
	if (state->NextEphemeralPort < 49152U)
		state->NextEphemeralPort = 49152U;
	return state->NextEphemeralPort++;
}

static u32 RingWrite(SoSocket* sock, const u8* src, u32 len)
{
	u32 space = SO_RING_CAPACITY - sock->RxCount;
	u32 toWrite = len < space ? len : space;
	for (u32 i = 0; i < toWrite; i++)
	{
		sock->RxBuffer[sock->RxTail] = src[i];
		sock->RxTail = (sock->RxTail + 1U) % SO_RING_CAPACITY;
	}
	sock->RxCount += toWrite;
	return toWrite;
}

static u32 RingRead(SoSocket* sock, u8* dst, u32 len)
{
	u32 toRead = len < sock->RxCount ? len : sock->RxCount;
	for (u32 i = 0; i < toRead; i++)
	{
		dst[i] = sock->RxBuffer[sock->RxHead];
		sock->RxHead = (sock->RxHead + 1U) % SO_RING_CAPACITY;
	}
	sock->RxCount -= toRead;
	return toRead;
}

static s32 FindBoundSocket(const SoState* state, u32 type, u16 port, bool requireListening)
{
	for (u32 i = 0; i < SO_MAX_SOCKETS; i++)
	{
		const SoSocket* s = &state->Sockets[i];
		if (!s->InUse || !s->Bound || s->Type != type)
			continue;
		if (requireListening && !s->Listening)
			continue;
		if (s->LocalAddr.Port == port)
			return (s32)i;
	}
	return -1;
}

static bool ParseIpv4(const char* str, u32* outIp)
{
	if (str == NULL)
		return false;
	u32 parts[4] = { 0 };
	u32 idx = 0;
	const char* p = str;
	while (idx < 4)
	{
		if (*p < '0' || *p > '9')
			return false;
		u32 val = 0;
		while (*p >= '0' && *p <= '9')
		{
			val = val * 10U + (u32)(*p - '0');
			if (val > 255U)
				return false;
			p++;
		}
		parts[idx++] = val;
		if (idx < 4)
		{
			if (*p != '.')
				return false;
			p++;
		}
	}
	if (*p != '\0')
		return false;
	*outIp = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
	return true;
}

static u16 SoIpv4Checksum(const u8* hdr, u32 len)
{
	u32 sum = 0;
	for (u32 i = 0; i + 1U < len; i += 2U)
		sum += ((u32)hdr[i] << 8) | hdr[i + 1U];
	if (len & 1U)
		sum += (u32)hdr[len - 1U] << 8;
	while (sum >> 16)
		sum = (sum & 0xFFFFU) + (sum >> 16);
	return (u16)(~sum & 0xFFFFU);
}

static s32 ProcessIncomingEthernetFrame(SoState* state, const u8* frame, u32 frameLen, u8* replyBuf, u32 replyMax)
{
	if (frame == NULL || frameLen < 14U)
		return SO_EINVAL;

	u16 etherType = (u16)(((u16)frame[12] << 8) | frame[13]);

	// ARP Request (EtherType 0x0806, op=1) for our IP -> build 42-byte Ethernet ARP Reply
	if (etherType == 0x0806U && frameLen >= 42U)
	{
		u16 op = (u16)(((u16)frame[20] << 8) | frame[21]);
		u32 targetIp = ((u32)frame[38] << 24) | ((u32)frame[39] << 16) | ((u32)frame[40] << 8) | frame[41];
		if (op == 1U && targetIp == state->HostId && replyBuf != NULL && replyMax >= 42U)
		{
			memcpy(replyBuf + 0, frame + 6, 6U);      // Dst MAC = requester MAC
			memcpy(replyBuf + 6, state->MacAddr, 6U); // Src MAC = Wii MAC
			replyBuf[12] = 0x08;
			replyBuf[13] = 0x06;
			replyBuf[14] = 0x00;
			replyBuf[15] = 0x01; // HTYPE Ethernet
			replyBuf[16] = 0x08;
			replyBuf[17] = 0x00; // PTYPE IPv4
			replyBuf[18] = 6;
			replyBuf[19] = 4;
			replyBuf[20] = 0x00;
			replyBuf[21] = 0x02;                       // OPER = ARP Reply
			memcpy(replyBuf + 22, state->MacAddr, 6U); // SHA
			replyBuf[28] = (u8)(state->HostId >> 24);
			replyBuf[29] = (u8)(state->HostId >> 16);
			replyBuf[30] = (u8)(state->HostId >> 8);
			replyBuf[31] = (u8)(state->HostId & 0xFFU);
			memcpy(replyBuf + 32, frame + 22, 10U); // THA + TPA
			OSDCFlushRange(replyBuf, 42U);
			return 42;
		}
		return 0;
	}

	// IPv4 (EtherType 0x0800) + UDP (protocol 17) delivery directly to bound UDP socket
	if (etherType == 0x0800U && frameLen >= 42U)
	{
		const u8* ip = frame + 14U;
		u32 ihl = (u32)(ip[0] & 0x0FU) * 4U;
		if ((ip[0] >> 4) != 4U || ihl < 20U || 14U + ihl + 8U > frameLen)
			return SO_EINVAL;
		if (SoIpv4Checksum(ip, ihl) != 0)
			return SO_EINVAL;

		if (ip[9] == 17U) // UDP
		{
			u32 srcIp = ((u32)ip[12] << 24) | ((u32)ip[13] << 16) | ((u32)ip[14] << 8) | ip[15];
			const u8* udp = ip + ihl;
			u16 srcPort = (u16)(((u16)udp[0] << 8) | udp[1]);
			u16 dstPort = (u16)(((u16)udp[2] << 8) | udp[3]);
			u16 udpLen = (u16)(((u16)udp[4] << 8) | udp[5]);
			if (udpLen < 8U || 14U + ihl + udpLen > frameLen)
				return SO_EINVAL;

			s32 targetFd = FindBoundSocket(state, SO_SOCK_DGRAM, dstPort, false);
			if (targetFd < 0)
				return 0;

			SoSocket* target = &state->Sockets[targetFd];
			target->LastDatagramFrom.Len = sizeof(SoSockAddrIn);
			target->LastDatagramFrom.Family = SO_AF_INET;
			target->LastDatagramFrom.Port = srcPort;
			target->LastDatagramFrom.Addr = srcIp;
			return (s32)RingWrite(target, udp + 8U, (u32)(udpLen - 8U));
		}
	}

	return 0;
}

static s32 HandleOpen(const IpcRequest* request)
{
	const char* path = request->Message.Open.Filepath;
	if (path == NULL)
		return IPC_EINVAL;

	if (strcmp(path, SO_DEVICE_PATH) == 0)
		return SO_FD_HANDLE;

	return IPC_ENOENT;
}

static s32 HandleClose(const IpcRequest* request)
{
	if (request->FileDescriptor != SO_FD_HANDLE)
		return IPC_EINVAL;
	return IPC_SUCCESS;
}

static s32 HandleIoctl(SoState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != SO_FD_HANDLE)
		return IPC_EINVAL;

	const IoctlMessage* ioctl = &request->Message.Ioctl;
	const u32* in = (const u32*)ioctl->InputBuffer;
	u32* out = (u32*)ioctl->IoBuffer;

	switch (ioctl->Ioctl)
	{
		case IOCTL_SO_STARTUP:
			state->Started = true;
			return SO_OK;

		case IOCTL_SO_CLEANUP:
			state->Started = false;
			return SO_OK;

		case IOCTL_SO_GETHOSTID:
			return (s32)state->HostId;

		case IOCTL_SO_INETATON:
		case IOCTL_SO_INETPTON:
		{
			if (ioctl->InputBuffer == NULL || out == NULL || ioctl->IoLength < sizeof(u32))
				return SO_EINVAL;
			const char* str = (const char*)ioctl->InputBuffer;
			if (ioctl->Ioctl == IOCTL_SO_INETPTON)
			{
				if (ioctl->InputLength < 8U)
					return SO_EINVAL;
				str = (const char*)ioctl->InputBuffer + 4U;
			}
			u32 ip = 0;
			if (!ParseIpv4(str, &ip))
				return 0;
			out[0] = ip;
			OSDCFlushRange(out, sizeof(u32));
			return 1;
		}

		case IOCTL_SO_INETNTOP:
		{
			// Input: u32 family, u32 ipv4; Output: formatted "a.b.c.d"
			if (in == NULL || ioctl->InputLength < 8U || out == NULL || ioctl->IoLength < 16U)
				return SO_EINVAL;
			u32 ip = in[1];
			snprintf((char*)out, ioctl->IoLength, "%u.%u.%u.%u", (ip >> 24) & 0xFFU, (ip >> 16) & 0xFFU,
			         (ip >> 8) & 0xFFU, ip & 0xFFU);
			OSDCFlushRange(out, ioctl->IoLength);
			return SO_OK;
		}

		case IOCTL_SO_GETHOSTBYNAME:
		{
			if (ioctl->InputBuffer == NULL || out == NULL || ioctl->IoLength < 32U)
				return SO_EINVAL;
			const char* host = (const char*)ioctl->InputBuffer;
			u32 ip = 0;
			if (strcmp(host, "localhost") == 0)
				ip = SO_DEFAULT_HOSTID;
			else if (!ParseIpv4(host, &ip))
				return SO_EINVAL;
			memset(out, 0, ioctl->IoLength);
			out[0] = ip;
			OSDCFlushRange(out, sizeof(u32));
			return SO_OK;
		}

		case IOCTL_SO_GETLASTERROR:
			if (in != NULL && ioctl->InputLength >= sizeof(s32))
			{
				SoSocket* s = GetSocket(state, (s32)in[0]);
				if (s != NULL)
					return s->LastError;
			}
			return state->GlobalLastError;

		case IOCTL_SO_SOCKET:
		{
			if (in == NULL || ioctl->InputLength < 12U)
				return SO_EINVAL;
			u32 family = in[0];
			u32 type = in[1];
			u32 proto = in[2];
			if (family != SO_AF_INET || (type != SO_SOCK_STREAM && type != SO_SOCK_DGRAM))
				return SO_EINVAL;

			for (u32 i = 0; i < SO_MAX_SOCKETS; i++)
			{
				if (state->Sockets[i].InUse)
					continue;
				SoSocket* s = &state->Sockets[i];
				memset(s, 0, sizeof(*s));
				s->InUse = true;
				s->Family = family;
				s->Type = type;
				s->Protocol = proto;
				s->PeerSock = -1;
				s->PendingAccept = -1;
				s->SendBufSize = SO_RING_CAPACITY;
				s->RecvBufSize = SO_RING_CAPACITY;
				return (s32)i;
			}
			return SO_EMFILE;
		}

		case IOCTL_SO_CLOSE:
		{
			if (in == NULL || ioctl->InputLength < sizeof(s32))
				return SO_EINVAL;
			s32 sfd = (s32)in[0];
			SoSocket* s = GetSocket(state, sfd);
			if (s == NULL)
				return SO_EBADF;

			if (s->PeerSock >= 0)
			{
				SoSocket* peer = GetSocket(state, s->PeerSock);
				if (peer != NULL)
				{
					peer->PeerSock = -1;
					peer->ShutRd = true;
				}
			}
			memset(s, 0, sizeof(*s));
			return SO_OK;
		}

		case IOCTL_SO_BIND:
		{
			// Input layout: u32 sockfd, u32 hasAddr, SoSockAddrIn addr (at +8)
			if (in == NULL || ioctl->InputLength < 8U + sizeof(SoSockAddrIn))
				return SO_EINVAL;
			SoSocket* s = GetSocket(state, (s32)in[0]);
			if (s == NULL)
				return SO_EBADF;

			SoSockAddrIn addr;
			memcpy(&addr, (const u8*)in + 8U, sizeof(addr));
			if (addr.Port == 0)
				addr.Port = AllocEphemeralPort(state);
			if (!s->ReuseAddr && FindBoundSocket(state, s->Type, addr.Port, false) >= 0)
				return SO_EADDRINUSE;

			addr.Len = sizeof(SoSockAddrIn);
			addr.Family = SO_AF_INET;
			if (addr.Addr == 0)
				addr.Addr = state->HostId;
			s->LocalAddr = addr;
			s->Bound = true;
			return SO_OK;
		}

		case IOCTL_SO_LISTEN:
		{
			if (in == NULL || ioctl->InputLength < 8U)
				return SO_EINVAL;
			SoSocket* s = GetSocket(state, (s32)in[0]);
			if (s == NULL)
				return SO_EBADF;
			if (s->Type != SO_SOCK_STREAM)
				return SO_EOPNOTSUPP;
			if (!s->Bound)
				return SO_EINVAL;
			s->Listening = true;
			return SO_OK;
		}

		case IOCTL_SO_CONNECT:
		{
			// Input layout: u32 sockfd, u32 hasAddr, SoSockAddrIn addr (at +8)
			if (in == NULL || ioctl->InputLength < 8U + sizeof(SoSockAddrIn))
				return SO_EINVAL;
			s32 clientFd = (s32)in[0];
			SoSocket* client = GetSocket(state, clientFd);
			if (client == NULL)
				return SO_EBADF;

			SoSockAddrIn dst;
			memcpy(&dst, (const u8*)in + 8U, sizeof(dst));
			if (!client->Bound)
			{
				client->LocalAddr.Len = sizeof(SoSockAddrIn);
				client->LocalAddr.Family = SO_AF_INET;
				client->LocalAddr.Port = AllocEphemeralPort(state);
				client->LocalAddr.Addr = state->HostId;
				client->Bound = true;
			}

			client->PeerAddr = dst;
			if (client->Type == SO_SOCK_DGRAM)
			{
				client->Connected = true;
				return SO_OK;
			}

			// Loopback TCP connection to a local listening socket
			s32 listenerFd = FindBoundSocket(state, SO_SOCK_STREAM, dst.Port, true);
			if (listenerFd < 0)
				return SO_ECONNREFUSED;

			SoSocket* listener = &state->Sockets[listenerFd];
			if (listener->PendingAccept >= 0)
				return SO_ECONNREFUSED;

			listener->PendingAccept = clientFd;
			client->Connected = true;
			return SO_OK;
		}

		case IOCTL_SO_ACCEPT:
		{
			if (in == NULL || ioctl->InputLength < sizeof(s32))
				return SO_EINVAL;
			SoSocket* listener = GetSocket(state, (s32)in[0]);
			if (listener == NULL)
				return SO_EBADF;
			if (!listener->Listening)
				return SO_EINVAL;
			if (listener->PendingAccept < 0)
				return SO_EWOULDBLOCK;

			s32 clientFd = listener->PendingAccept;
			listener->PendingAccept = -1;
			SoSocket* client = GetSocket(state, clientFd);
			if (client == NULL)
				return SO_ECONNREFUSED;

			// Allocate accepted server-side socket and pair both endpoints for bidirectional loopback
			s32 serverFd = -1;
			for (u32 i = 0; i < SO_MAX_SOCKETS; i++)
			{
				if (!state->Sockets[i].InUse)
				{
					serverFd = (s32)i;
					break;
				}
			}
			if (serverFd < 0)
				return SO_EMFILE;

			SoSocket* server = &state->Sockets[serverFd];
			memset(server, 0, sizeof(*server));
			server->InUse = true;
			server->Family = SO_AF_INET;
			server->Type = SO_SOCK_STREAM;
			server->Bound = true;
			server->Connected = true;
			server->LocalAddr = listener->LocalAddr;
			server->PeerAddr = client->LocalAddr;
			server->PeerSock = clientFd;
			server->PendingAccept = -1;
			server->SendBufSize = SO_RING_CAPACITY;
			server->RecvBufSize = SO_RING_CAPACITY;
			client->PeerSock = serverFd;

			if (out != NULL && ioctl->IoLength >= sizeof(SoSockAddrIn))
			{
				memcpy(out, &client->LocalAddr, sizeof(SoSockAddrIn));
				OSDCFlushRange(out, sizeof(SoSockAddrIn));
			}
			return serverFd;
		}

		case IOCTL_SO_FCNTL:
		{
			if (in == NULL || ioctl->InputLength < 12U)
				return SO_EINVAL;
			SoSocket* s = GetSocket(state, (s32)in[0]);
			if (s == NULL)
				return SO_EBADF;
			u32 cmd = in[1];
			u32 arg = in[2];
			if (cmd == SO_F_GETFL)
				return (s32)s->Flags;
			if (cmd == SO_F_SETFL)
			{
				s->Flags = arg;
				return SO_OK;
			}
			return SO_EINVAL;
		}

		case IOCTL_SO_GETSOCKNAME:
		{
			if (in == NULL || ioctl->InputLength < sizeof(s32) || out == NULL || ioctl->IoLength < sizeof(SoSockAddrIn))
				return SO_EINVAL;
			SoSocket* s = GetSocket(state, (s32)in[0]);
			if (s == NULL)
				return SO_EBADF;
			memcpy(out, &s->LocalAddr, sizeof(SoSockAddrIn));
			OSDCFlushRange(out, sizeof(SoSockAddrIn));
			return SO_OK;
		}

		case IOCTL_SO_GETPEERNAME:
		{
			if (in == NULL || ioctl->InputLength < sizeof(s32) || out == NULL || ioctl->IoLength < sizeof(SoSockAddrIn))
				return SO_EINVAL;
			SoSocket* s = GetSocket(state, (s32)in[0]);
			if (s == NULL)
				return SO_EBADF;
			if (!s->Connected)
				return SO_ENOTCONN;
			memcpy(out, &s->PeerAddr, sizeof(SoSockAddrIn));
			OSDCFlushRange(out, sizeof(SoSockAddrIn));
			return SO_OK;
		}

		case IOCTL_SO_SETSOCKOPT:
		{
			// Input: u32 fd, u32 level, u32 optname, u32 optlen, u8 optval[20]
			if (in == NULL || ioctl->InputLength < 20U)
				return SO_EINVAL;
			SoSocket* s = GetSocket(state, (s32)in[0]);
			if (s == NULL)
				return SO_EBADF;
			u32 level = in[1];
			u32 optName = in[2];
			u32 optVal = in[4];
			if (level != SO_SOL_SOCKET)
				return SO_OK;
			if (optName == SO_OPT_REUSEADDR)
				s->ReuseAddr = (optVal != 0);
			else if (optName == SO_OPT_SNDBUF)
				s->SendBufSize = optVal;
			else if (optName == SO_OPT_RCVBUF)
				s->RecvBufSize = optVal;
			return SO_OK;
		}

		case IOCTL_SO_GETSOCKOPT:
		{
			if (in == NULL || ioctl->InputLength < 12U || out == NULL || ioctl->IoLength < 20U)
				return SO_EINVAL;
			SoSocket* s = GetSocket(state, (s32)in[0]);
			if (s == NULL)
				return SO_EBADF;
			u32 optName = in[2];
			u32 val = 0;
			if (optName == SO_OPT_REUSEADDR)
				val = s->ReuseAddr ? 1U : 0U;
			else if (optName == SO_OPT_SNDBUF)
				val = s->SendBufSize;
			else if (optName == SO_OPT_RCVBUF)
				val = s->RecvBufSize;
			else if (optName == SO_OPT_ERROR)
				val = (u32)s->LastError;
			out[0] = in[0];
			out[1] = in[1];
			out[2] = optName;
			out[3] = sizeof(u32);
			out[4] = val;
			OSDCFlushRange(out, 20U);
			return SO_OK;
		}

		case IOCTL_SO_SHUTDOWN:
		{
			if (in == NULL || ioctl->InputLength < 8U)
				return SO_EINVAL;
			SoSocket* s = GetSocket(state, (s32)in[0]);
			if (s == NULL)
				return SO_EBADF;
			u32 how = in[1];
			if (how == SO_SHUT_RD || how == SO_SHUT_RDWR)
				s->ShutRd = true;
			if (how == SO_SHUT_WR || how == SO_SHUT_RDWR)
			{
				s->ShutWr = true;
				if (s->PeerSock >= 0)
				{
					SoSocket* peer = GetSocket(state, s->PeerSock);
					if (peer != NULL)
						peer->ShutRd = true;
				}
			}
			return SO_OK;
		}

		case IOCTL_SO_POLL:
		{
			if (out == NULL || ioctl->IoLength < sizeof(SoPollFd))
				return SO_EINVAL;
			u32 count = ioctl->IoLength / sizeof(SoPollFd);
			SoPollFd* fds = (SoPollFd*)out;
			s32 ready = 0;

			for (u32 i = 0; i < count; i++)
			{
				fds[i].Revents = 0;
				SoSocket* s = GetSocket(state, fds[i].Fd);
				if (s == NULL)
				{
					fds[i].Revents = SO_POLLNVAL;
					ready++;
					continue;
				}
				if ((fds[i].Events & SO_POLLIN) && (s->RxCount > 0 || s->PendingAccept >= 0 || s->ShutRd))
					fds[i].Revents |= SO_POLLIN;
				if ((fds[i].Events & SO_POLLOUT) && !s->ShutWr && (s->Connected || s->Type == SO_SOCK_DGRAM))
					fds[i].Revents |= SO_POLLOUT;
				if (s->ShutRd && s->RxCount == 0)
					fds[i].Revents |= SO_POLLHUP;
				if (fds[i].Revents != 0)
					ready++;
			}

			OSDCFlushRange(out, ioctl->IoLength);
			return ready;
		}

		default:
			return SO_EINVAL;
	}
}

static s32 HandleIoctlv(SoState* state, const IpcRequest* request)
{
	if (request->FileDescriptor != SO_FD_HANDLE)
		return IPC_EINVAL;

	const IoctlvMessage* ioctlv = &request->Message.Ioctlv;
	const IoctlvMessageData* vec = ioctlv->MessageData;

	switch (ioctlv->Ioctl)
	{
		case IOCTLV_SO_SENDTO:
		{
			// 2 inputs: vec[0]=payload, vec[1]=params { s32 fd, u32 flags, u32 hasDest, SoSockAddrIn dest }
			if (ioctlv->InputArgc < 2 || vec[1].Data == NULL || vec[1].Length < 12U)
				return SO_EINVAL;

			const u32* params = (const u32*)vec[1].Data;
			SoSocket* sock = GetSocket(state, (s32)params[0]);
			if (sock == NULL)
				return SO_EBADF;
			if (sock->ShutWr)
				return SO_ENOTCONN;

			const u8* payload = (const u8*)vec[0].Data;
			u32 len = vec[0].Length;
			if (payload == NULL && len > 0)
				return SO_EINVAL;

			if (sock->Type == SO_SOCK_STREAM)
			{
				if (!sock->Connected || sock->PeerSock < 0)
					return SO_ENOTCONN;
				SoSocket* peer = GetSocket(state, sock->PeerSock);
				if (peer == NULL)
					return SO_ENOTCONN;
				u32 written = RingWrite(peer, payload, len);
				return (written == 0 && len > 0) ? SO_ENOBUFS : (s32)written;
			}

			// UDP loopback delivery
			SoSockAddrIn dst = sock->PeerAddr;
			if (params[2] != 0 && vec[1].Length >= 12U + sizeof(SoSockAddrIn))
				memcpy(&dst, (const u8*)vec[1].Data + 12U, sizeof(dst));
			else if (!sock->Connected)
				return SO_ENOTCONN;

			s32 targetFd = FindBoundSocket(state, SO_SOCK_DGRAM, dst.Port, false);
			if (targetFd < 0)
				return (s32)len; // UDP datagram dropped cleanly if no local listener

			SoSocket* target = &state->Sockets[targetFd];
			if (!sock->Bound)
			{
				sock->LocalAddr.Len = sizeof(SoSockAddrIn);
				sock->LocalAddr.Family = SO_AF_INET;
				sock->LocalAddr.Port = AllocEphemeralPort(state);
				sock->LocalAddr.Addr = state->HostId;
				sock->Bound = true;
			}
			target->LastDatagramFrom = sock->LocalAddr;
			u32 written = RingWrite(target, payload, len);
			return (s32)written;
		}

		case IOCTLV_SO_RECVFROM:
		{
			// 1 input: vec[0]={ s32 fd, u32 flags }; 2 outputs: vec[1]=payload, vec[2]=optional SoSockAddrIn
			if (ioctlv->InputArgc < 1 || ioctlv->IoArgc < 1 || vec[0].Data == NULL || vec[0].Length < 8U)
				return SO_EINVAL;

			const u32* params = (const u32*)vec[0].Data;
			SoSocket* sock = GetSocket(state, (s32)params[0]);
			if (sock == NULL)
				return SO_EBADF;

			u8* outBuf = (u8*)vec[1].Data;
			u32 outLen = vec[1].Length;
			if (outBuf == NULL && outLen > 0)
				return SO_EINVAL;

			if (sock->RxCount == 0)
			{
				if (sock->ShutRd)
					return 0; // EOF
				return SO_EWOULDBLOCK;
			}

			u32 n = RingRead(sock, outBuf, outLen);
			if (n > 0)
				OSDCFlushRange(outBuf, n);

			if (ioctlv->IoArgc >= 2 && vec[2].Data != NULL && vec[2].Length >= sizeof(SoSockAddrIn))
			{
				SoSockAddrIn from = (sock->Type == SO_SOCK_DGRAM) ? sock->LastDatagramFrom : sock->PeerAddr;
				memcpy(vec[2].Data, &from, sizeof(from));
				OSDCFlushRange(vec[2].Data, sizeof(from));
			}

			return (s32)n;
		}

		case IOCTLV_SO_GETINTERFACEOPT:
		{
			// vec[0]=in { u32 iface, u32 opt }, vec[1]=out value, vec[2]=optional out len
			if (ioctlv->InputArgc < 1 || ioctlv->IoArgc < 1 || vec[0].Data == NULL || vec[0].Length < 8U ||
			    vec[1].Data == NULL || vec[1].Length < sizeof(u32))
				return SO_EINVAL;
			u32 opt = ((const u32*)vec[0].Data)[1];
			u32 outLen = sizeof(u32);
			if (opt == SO_IFOPT_IP)
				*(u32*)vec[1].Data = state->HostId;
			else if (opt == SO_IFOPT_NETMASK)
				*(u32*)vec[1].Data = state->Netmask;
			else if (opt == SO_IFOPT_GATEWAY)
				*(u32*)vec[1].Data = state->Gateway;
			else if (opt == SO_IFOPT_LINK_STATE)
				*(u32*)vec[1].Data = state->LinkState;
			else if (opt == SO_IFOPT_MAC && vec[1].Length >= 6U)
			{
				memcpy(vec[1].Data, state->MacAddr, 6U);
				outLen = 6U;
			}
			else if (opt == SO_IFOPT_DNS && vec[1].Length >= 8U)
			{
				((u32*)vec[1].Data)[0] = state->PrimaryDns;
				((u32*)vec[1].Data)[1] = state->SecondaryDns;
				outLen = 8U;
			}
			else
				return SO_EINVAL;

			OSDCFlushRange(vec[1].Data, outLen);
			if (ioctlv->IoArgc >= 2 && vec[2].Data != NULL && vec[2].Length >= sizeof(u32))
			{
				*(u32*)vec[2].Data = outLen;
				OSDCFlushRange(vec[2].Data, sizeof(u32));
			}
			return SO_OK;
		}

		case IOCTLV_SO_SETINTERFACEOPT:
		{
			if (ioctlv->InputArgc < 2 || vec[0].Data == NULL || vec[0].Length < 8U || vec[1].Data == NULL ||
			    vec[1].Length < sizeof(u32))
				return SO_EINVAL;
			u32 opt = ((const u32*)vec[0].Data)[1];
			if (opt == SO_IFOPT_IP)
				state->HostId = *(const u32*)vec[1].Data;
			else if (opt == SO_IFOPT_NETMASK)
				state->Netmask = *(const u32*)vec[1].Data;
			else if (opt == SO_IFOPT_GATEWAY)
				state->Gateway = *(const u32*)vec[1].Data;
			else if (opt == SO_IFOPT_LINK_STATE)
				state->LinkState = *(const u32*)vec[1].Data;
			else if (opt == SO_IFOPT_MAC && vec[1].Length >= 6U)
				memcpy(state->MacAddr, vec[1].Data, 6U);
			else if (opt == SO_IFOPT_DNS && vec[1].Length >= 8U)
			{
				state->PrimaryDns = ((const u32*)vec[1].Data)[0];
				state->SecondaryDns = ((const u32*)vec[1].Data)[1];
			}
			else
				return SO_EINVAL;
			return SO_OK;
		}

		case IOCTLV_SO_INJECT_RX_FRAME:
		{
			if (ioctlv->InputArgc < 1 || vec[0].Data == NULL)
				return SO_EINVAL;
			u8* replyBuf = (ioctlv->IoArgc >= 1) ? (u8*)vec[1].Data : NULL;
			u32 replyMax = (ioctlv->IoArgc >= 1) ? vec[1].Length : 0;
			return ProcessIncomingEthernetFrame(state, (const u8*)vec[0].Data, vec[0].Length, replyBuf, replyMax);
		}

		default:
			return SO_EINVAL;
	}
}

s32 SoInit(SoState* state, void** queueBuf, u32 queueLen)
{
	memset(state, 0, sizeof(*state));
	state->QueueId = -1;
	state->HostId = SO_DEFAULT_HOSTID;
	state->Netmask = 0xFF000000U;
	state->Gateway = SO_DEFAULT_HOSTID;
	state->LinkState = 1U;
	state->MacAddr[0] = 0x00;
	state->MacAddr[1] = 0x17;
	state->MacAddr[2] = 0xAB;
	state->NextEphemeralPort = 49152U;

	s32 ret = OSCreateMessageQueue(queueBuf, queueLen);
	if (ret < 0)
		return ret;
	state->QueueId = ret;

	ret = OSRegisterResourceManager(SO_DEVICE_PATH, state->QueueId);
	if (ret < 0)
		return ret;

	return IPC_SUCCESS;
}

void SoProcessMessage(SoState* state, IpcMessage* message)
{
	s32 result = IPC_EINVAL;
	switch (message->Request.Command)
	{
		case IOS_OPEN:
			result = HandleOpen(&message->Request);
			break;
		case IOS_CLOSE:
			result = HandleClose(&message->Request);
			break;
		case IOS_IOCTL:
			result = HandleIoctl(state, &message->Request);
			break;
		case IOS_IOCTLV:
			result = HandleIoctlv(state, &message->Request);
			break;
		default:
			result = IPC_EINVAL;
			break;
	}
	OSResourceReply(message, result);
}

#ifndef SO_TEST_BUILD
int main(void)
{
	printk("$IOSVersion: SO: %s %s 64M $\n", __DATE__, __TIME__);

	s32 ret = SoInit(&_soState, _soQueueBuffer, sizeof(_soQueueBuffer) / sizeof(_soQueueBuffer[0]));
	if (ret < 0)
		return ret;

	while (true)
	{
		IpcMessage* message = NULL;
		ret = OSReceiveMessage(_soState.QueueId, &message, 0);
		if (ret < 0 || message == NULL)
			continue;

		SoProcessMessage(&_soState, message);
	}

	return 0;
}
#endif
