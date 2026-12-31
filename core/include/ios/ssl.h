/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ssl - SSL/TLS Resource Manager (/dev/net/ssl) public definitions

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"

#define SSL_DEVICE_PATH              "/dev/net/ssl"
#define SSL_MAX_CONTEXTS             4U
#define SSL_MAX_HOSTNAME_LEN         256U
#define SSL_MAX_RECORD_PAYLOAD       0x4000U

// /dev/net/ssl ioctlv command numbers (IOS58)
#define IOCTLV_SSL_NEW               0x01U
#define IOCTLV_SSL_CONNECT           0x02U
#define IOCTLV_SSL_HANDSHAKE         0x03U
#define IOCTLV_SSL_READ              0x04U
#define IOCTLV_SSL_WRITE             0x05U
#define IOCTLV_SSL_SHUTDOWN          0x06U
#define IOCTLV_SSL_SETCLIENTCERT     0x07U
#define IOCTLV_SSL_UNSETCLIENTCERT   0x08U
#define IOCTLV_SSL_SETROOTCA         0x09U
#define IOCTLV_SSL_SETBUILTINROOTCA  0x0AU
#define IOCTLV_SSL_SETBUILTINCLIENT  0x0BU
#define IOCTLV_SSL_DISABLEVERIFYOPT  0x0CU
#define IOCTLV_SSL_GETCIPHERINFO     0x0DU

// Verification option flags
#define SSL_VERIFY_COMMON_NAME       (1U << 0)
#define SSL_VERIFY_ROOT_CA           (1U << 1)
#define SSL_VERIFY_DATE              (1U << 2)
#define SSL_VERIFY_CHAIN             (1U << 3)
#define SSL_VERIFY_ALL               0x0FU

// Wii IOS /dev/net/ssl return codes
#define SSL_OK                       0
#define SSL_ERR_FAILED               (-1)
#define SSL_ERR_RAGAIN               (-2)
#define SSL_ERR_WAGAIN               (-3)
#define SSL_ERR_SYSCALL              (-5)
#define SSL_ERR_ZERO                 (-6)
#define SSL_ERR_CVERR                (-7)
#define SSL_ERR_ID                   (-8)
#define SSL_ERR_VCOMMONNAME          (-9)
#define SSL_ERR_VROOTCA              (-10)
#define SSL_ERR_VCHAIN               (-11)
#define SSL_ERR_VDATE                (-12)
#define SSL_ERR_MAX                  (-13)
#define SSL_ERR_INVALID              (-14)

// TLS 1.0 record types
#define TLS_REC_CHANGE_CIPHER_SPEC   0x14U
#define TLS_REC_ALERT                0x15U
#define TLS_REC_HANDSHAKE            0x16U
#define TLS_REC_APPLICATION_DATA     0x17U

#define TLS_HS_CLIENT_HELLO          0x01U
#define TLS_HS_SERVER_HELLO          0x02U
#define TLS_HS_CERTIFICATE           0x0BU
#define TLS_HS_CLIENT_KEY_EXCHANGE   0x10U
#define TLS_CIPHER_RSA_AES128_SHA    0x002FU
