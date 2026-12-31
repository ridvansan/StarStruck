/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	so - Network Socket Manager (/dev/net/ip/top) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define SO_DEVICE_PATH          "/dev/net/ip/top"

// Wii IOS58 /dev/net/ip/top ioctl & ioctlv command numbers
#define IOCTL_SO_ACCEPT         0x01U
#define IOCTL_SO_BIND           0x02U
#define IOCTL_SO_CLOSE          0x03U
#define IOCTL_SO_CONNECT        0x04U
#define IOCTL_SO_FCNTL          0x05U
#define IOCTL_SO_GETPEERNAME    0x06U
#define IOCTL_SO_GETSOCKNAME    0x07U
#define IOCTL_SO_GETSOCKOPT     0x08U
#define IOCTL_SO_SETSOCKOPT     0x09U
#define IOCTL_SO_LISTEN         0x0AU
#define IOCTL_SO_POLL           0x0BU
#define IOCTLV_SO_RECVFROM      0x0CU
#define IOCTLV_SO_SENDTO        0x0DU
#define IOCTL_SO_SHUTDOWN       0x0EU
#define IOCTL_SO_SOCKET         0x0FU
#define IOCTL_SO_GETHOSTID        0x10U
#define IOCTL_SO_GETHOSTBYNAME    0x11U
#define IOCTL_SO_GETLASTERROR     0x15U
#define IOCTL_SO_INETATON         0x16U
#define IOCTL_SO_INETPTON         0x17U
#define IOCTL_SO_INETNTOP         0x18U
#define IOCTL_SO_STARTUP          0x1FU
#define IOCTL_SO_CLEANUP          0x20U
#define IOCTLV_SO_GETINTERFACEOPT 0x21U
#define IOCTLV_SO_SETINTERFACEOPT 0x22U
#define IOCTLV_SO_INJECT_RX_FRAME 0x30U // NIC -> SO Ethernet frame ingress (ARP/IPv4/UDP)

// Interface option IDs (matching libogc network_wii.c)
#define SO_IFOPT_IP               0x4003U
#define SO_IFOPT_NETMASK          0x4004U
#define SO_IFOPT_GATEWAY          0x4005U
#define SO_IFOPT_MAC              0x1004U
#define SO_IFOPT_LINK_STATE       0x1005U
#define SO_IFOPT_DNS              0xB003U

// Address families & socket types
#define SO_AF_INET              2U
#define SO_SOCK_STREAM          1U
#define SO_SOCK_DGRAM           2U

// fcntl commands & flags
#define SO_F_GETFL              3U
#define SO_F_SETFL              4U
#define SO_O_NONBLOCK           4U

// Poll event bits
#define SO_POLLRDNORM           0x0001U
#define SO_POLLIN               0x0001U
#define SO_POLLWRNORM           0x0008U
#define SO_POLLOUT              0x0008U
#define SO_POLLERR              0x0020U
#define SO_POLLHUP              0x0040U
#define SO_POLLNVAL             0x0080U

// Shutdown modes
#define SO_SHUT_RD              0U
#define SO_SHUT_WR              1U
#define SO_SHUT_RDWR            2U

// Socket options (SOL_SOCKET = 0xFFFF)
#define SO_SOL_SOCKET           0xFFFFU
#define SO_OPT_REUSEADDR        0x0004U
#define SO_OPT_SNDBUF           0x1001U
#define SO_OPT_RCVBUF           0x1002U
#define SO_OPT_ERROR            0x1009U

// Wii IOS SO negative error codes
#define SO_OK                   0
#define SO_EADDRINUSE           (-3)
#define SO_EAGAIN               (-6)
#define SO_EWOULDBLOCK          (-6)
#define SO_EBADF                (-8)
#define SO_ECONNREFUSED         (-11)
#define SO_EINVAL               (-28)
#define SO_EMFILE               (-33)
#define SO_ENOBUFS              (-42)
#define SO_ENOTCONN             (-56)
#define SO_EOPNOTSUPP           (-62)

// BSD/Wii 8-byte IPv4 sockaddr
typedef struct
{
	u8 Len;
	u8 Family;
	u16 Port;
	u32 Addr;
} SoSockAddrIn;
CHECK_SIZE(SoSockAddrIn, 8);

// Poll descriptor (matches Wii IOS SOPollFD)
typedef struct
{
	s32 Fd;
	u32 Events;
	u32 Revents;
} SoPollFd;
CHECK_SIZE(SoPollFd, 12);
