#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <string.h>
#include <string>
#include <malloc.h>
#include <time.h>
#include <gccore.h>
#include <ogc/stm.h>
#include <wiiuse/wpad.h>
#include <ogc/ipc.h>
#include <ogc/machine/processor.h>
#include <ogc/machine/asm.h>

#include "gecko.h"

#include "armboot_bin.h"
#include "loadkernel_bin.h"

#define IOCTL_STM_LEDFLASH      0x6001
#define IOCTL_STM_LEDMODE       0x6002
#define IOCTL_STM_READVER       0x7001

#define IOCTL_DI_INQUIRY        0x12
#define IOCTL_DI_GETCOVERSTATUS 0x88

#define IOCTL_SDI_RESETCARD     0x04
#define IOCTL_SDI_GETSTATUS     0x0B
#define IOCTL_SDI_GETOCR        0x0C

#define IOCTL_USBV0_GETHUBSTATUS  0x05
#define IOCTL_USBV5_GETVERSION    0x00
#define IOCTLV_NCD_GETWIRELESSMAC 0x08
#define IOCTL_KD_GET_UTC_TIME     0x14
#define IOCTL_SO_GETHOSTID        0x10

#define STARSTRUCK_LOG_UNCACHED   0xD35D0000U
#define STARSTRUCK_LOG_MAGIC      0x53544C47U
#define STARSTRUCK_LOG_CAP        (0x4000U - 16U)

typedef struct
{
	vu32 Magic;
	vu32 WritePos;
	vu32 ReadPos;
	vu32 TotalBytes;
	char Data[STARSTRUCK_LOG_CAP];
} StarStruckLogBuffer;

static void dump_starstruck_kernel_log(u32 maxLines)
{
	StarStruckLogBuffer* log = (StarStruckLogBuffer*)STARSTRUCK_LOG_UNCACHED;
	if (log->Magic != STARSTRUCK_LOG_MAGIC)
		return;

	u32 writePos = log->WritePos;
	u32 readPos = log->ReadPos;
	if (writePos >= STARSTRUCK_LOG_CAP || readPos >= STARSTRUCK_LOG_CAP || readPos == writePos)
		return;

	printf("--- Starlet Kernel Log (%u bytes) ---\n", log->TotalBytes);
	u32 lines = 0;
	while (readPos != writePos && lines < maxLines)
	{
		char ch = log->Data[readPos];
		readPos = (readPos + 1U) % STARSTRUCK_LOG_CAP;
		putchar(ch);
		if (ch == '\n')
			lines++;
	}
	log->ReadPos = readPos;
}

static void* xfb = NULL;
static GXRModeObj* vmode = NULL;
static volatile u32 g_lastStmEvent = 0;

static void on_stm_event(u32 event)
{
	g_lastStmEvent = event;
}

static s32 stm_ioctl_u32(s32 fd, u32 ioctl, u32 inVal, u32* outVal)
{
	u32 inBuf[8] ATTRIBUTE_ALIGN(32) = { inVal, 0, 0, 0, 0, 0, 0, 0 };
	u32 outBuf[8] ATTRIBUTE_ALIGN(32) = { 0 };
	DCFlushRange(inBuf, sizeof(inBuf));
	DCFlushRange(outBuf, sizeof(outBuf));
	s32 ret = IOS_Ioctl(fd, ioctl, inBuf, sizeof(inBuf), outBuf, sizeof(outBuf));
	DCInvalidateRange(outBuf, sizeof(outBuf));
	if (outVal)
		*outVal = outBuf[0];
	return ret;
}

static void run_starstruck_hardware_tests(void)
{
	printf("\n=== StarStruck 16-Module Hardware Test ===\n");

	// Stage 1: Open /dev/stm/immediate & check version + blue slot LED
	s32 stmFd = -1;
	for (int attempt = 0; attempt < 50; attempt++)
	{
		stmFd = IOS_Open("/dev/stm/immediate", 0);
		if (stmFd >= 0)
			break;
		usleep(100000);
	}
	printf("[1/6] IOS_Open(\"/dev/stm/immediate\") -> %d\n", stmFd);
	if (stmFd >= 0)
	{
		u32 ver = 0;
		s32 ret = stm_ioctl_u32(stmFd, IOCTL_STM_READVER, 0, &ver);
		printf("      STM READVER -> ret=%d ver=0x%08X\n", ret, ver);

		// Quick blue disc slot LED blink proof right on physical hardware!
		printf("      Testing Blue Slot LED: BRIGHT -> FLASH -> DIM...\n");
		stm_ioctl_u32(stmFd, IOCTL_STM_LEDMODE, 2, NULL);
		usleep(500000);
		stm_ioctl_u32(stmFd, IOCTL_STM_LEDFLASH, 1, NULL);
		usleep(1000000);
		stm_ioctl_u32(stmFd, IOCTL_STM_LEDFLASH, 0, NULL);
		stm_ioctl_u32(stmFd, IOCTL_STM_LEDMODE, 1, NULL);
	}

	// Stage 2: Register libogc STM EventHook (physical Power / Reset buttons!)
	s32 stmInit = __STM_Init();
	STM_RegisterEventHandler(on_stm_event);
	printf("[2/6] __STM_Init() -> %d (tap Wii Reset/Power to test EventHook!)\n", stmInit);

	// Stage 3: Probe /dev/di (Disc Interface)
	s32 diFd = IOS_Open("/dev/di", 0);
	printf("[3/6] IOS_Open(\"/dev/di\") -> %d\n", diFd);
	if (diFd >= 0)
	{
		u32 diIn[8] ATTRIBUTE_ALIGN(32) = { 0 };
		u32 diOut[8] ATTRIBUTE_ALIGN(32) = { 0 };

		diIn[0] = (IOCTL_DI_GETCOVERSTATUS << 24);
		DCFlushRange(diIn, sizeof(diIn));
		DCFlushRange(diOut, sizeof(diOut));
		s32 covRet = IOS_Ioctl(diFd, IOCTL_DI_GETCOVERSTATUS, diIn, sizeof(diIn), diOut, sizeof(diOut));
		DCInvalidateRange(diOut, sizeof(diOut));
		printf("      DI GETCOVERSTATUS -> ret=%d status=0x%X (%s)\n", covRet, diOut[0],
		       diOut[0] == 2 ? "CLOSED" : (diOut[0] == 1 ? "OPEN" : "UNKNOWN"));

		memset(diIn, 0, sizeof(diIn));
		memset(diOut, 0, sizeof(diOut));
		diIn[0] = (IOCTL_DI_INQUIRY << 24);
		DCFlushRange(diIn, sizeof(diIn));
		DCFlushRange(diOut, sizeof(diOut));
		s32 inqRet = IOS_Ioctl(diFd, IOCTL_DI_INQUIRY, diIn, sizeof(diIn), diOut, sizeof(diOut));
		DCInvalidateRange(diOut, sizeof(diOut));
		printf("      DI INQUIRY -> ret=%d rev=0x%04X dev=0x%04X date=0x%08X\n",
		       inqRet, (diOut[0] >> 16) & 0xFFFF, diOut[0] & 0xFFFF, diOut[1]);

		IOS_Close(diFd);
	}

	// Stage 4: Probe /dev/sdio/slot0 (SD Host Controller)
	s32 sdiFd = IOS_Open("/dev/sdio/slot0", 0);
	printf("[4/6] IOS_Open(\"/dev/sdio/slot0\") -> %d\n", sdiFd);
	if (sdiFd >= 0)
	{
		u32 sdiOut[8] ATTRIBUTE_ALIGN(32) = { 0 };
		DCFlushRange(sdiOut, sizeof(sdiOut));
		s32 stRet = IOS_Ioctl(sdiFd, IOCTL_SDI_GETSTATUS, NULL, 0, sdiOut, sizeof(u32));
		DCInvalidateRange(sdiOut, sizeof(u32));
		u32 st = sdiOut[0];
		printf("      SDI GETSTATUS -> ret=%d status=0x%08X (%s%s)\n", stRet, st,
		       (st & 1) ? "INSERTED" : "NO_CARD", (st & 4) ? ", LOCKED" : "");

		if (stRet == 0 && (st & 1))
		{
			sdiOut[0] = 0;
			DCFlushRange(sdiOut, sizeof(u32));
			s32 rstRet = IOS_Ioctl(sdiFd, IOCTL_SDI_RESETCARD, NULL, 0, sdiOut, sizeof(u32));
			DCInvalidateRange(sdiOut, sizeof(u32));
			u32 rca = sdiOut[0];

			sdiOut[0] = 0;
			DCFlushRange(sdiOut, sizeof(u32));
			s32 ocrRet = IOS_Ioctl(sdiFd, IOCTL_SDI_GETOCR, NULL, 0, sdiOut, sizeof(u32));
			DCInvalidateRange(sdiOut, sizeof(u32));
			u32 ocr = sdiOut[0];

			printf("      SDI RESETCARD -> ret=%d rca=0x%08X | GETOCR -> ret=%d ocr=0x%08X\n",
			       rstRet, rca, ocrRet, ocr);
		}
		IOS_Close(sdiFd);
	}

	// Stage 5: Probe /dev/usb/oh0 & /dev/usb/ehc (USB 1.1 & USB 2.0 Root Hubs)
	s32 oh0Fd = IOS_Open("/dev/usb/oh0", 0);
	s32 ehcFd = IOS_Open("/dev/usb/ehc", 0);
	printf("[5/6] IOS_Open(oh0)=%d | IOS_Open(ehc)=%d\n", oh0Fd, ehcFd);
	if (oh0Fd >= 0)
	{
		u32 hubStatus[8] ATTRIBUTE_ALIGN(32) = { 0 };
		DCFlushRange(hubStatus, sizeof(u32));
		s32 hubRet = IOS_Ioctl(oh0Fd, IOCTL_USBV0_GETHUBSTATUS, NULL, 0, hubStatus, sizeof(u32));
		DCInvalidateRange(hubStatus, sizeof(u32));
		printf("      OH0 GETHUBSTATUS -> ret=%d ports=%u\n", hubRet, hubStatus[0] & 0xFF);
		IOS_Close(oh0Fd);
	}
	if (ehcFd >= 0)
	{
		u32 hubStatus[8] ATTRIBUTE_ALIGN(32) = { 0 };
		DCFlushRange(hubStatus, sizeof(u32));
		s32 hubRet = IOS_Ioctl(ehcFd, IOCTL_USBV0_GETHUBSTATUS, NULL, 0, hubStatus, sizeof(u32));
		DCInvalidateRange(hubStatus, sizeof(u32));
		printf("      EHC GETHUBSTATUS -> ret=%d ports=%u\n", hubRet, hubStatus[0] & 0x0F);
		IOS_Close(ehcFd);
	}

	// Quick NCD MAC & KD Time check
	s32 ncdFd = IOS_Open("/dev/net/ncd/manage", 0);
	if (ncdFd >= 0)
	{
		u8 ncdSt[32] ATTRIBUTE_ALIGN(32) = { 0 };
		u8 mac[32] ATTRIBUTE_ALIGN(32) = { 0 };
		ioctlv vecs[2] ATTRIBUTE_ALIGN(32);
		vecs[0].data = ncdSt;
		vecs[0].len = sizeof(ncdSt);
		vecs[1].data = mac;
		vecs[1].len = 6;
		DCFlushRange(ncdSt, sizeof(ncdSt));
		DCFlushRange(mac, sizeof(mac));
		s32 macRet = IOS_Ioctlv(ncdFd, IOCTLV_NCD_GETWIRELESSMAC, 0, 2, vecs);
		DCInvalidateRange(mac, sizeof(mac));
		printf("      NCD MAC -> ret=%d %02X:%02X:%02X:%02X:%02X:%02X\n",
		       macRet, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
		IOS_Close(ncdFd);
	}
	s32 kdFd = IOS_Open("/dev/net/kd/time", 0);
	if (kdFd >= 0)
	{
		u32 kdOut[8] ATTRIBUTE_ALIGN(32) = { 0 };
		DCFlushRange(kdOut, sizeof(kdOut));
		s32 kdRet = IOS_Ioctl(kdFd, IOCTL_KD_GET_UTC_TIME, NULL, 0, kdOut, 12);
		DCInvalidateRange(kdOut, sizeof(kdOut));
		printf("      KD TIME -> ret=%d status=%d\n", kdRet, (s32)kdOut[0]);
		IOS_Close(kdFd);
	}
	s32 venFd = IOS_Open("/dev/usb/ven", 0);
	s32 soFd = IOS_Open("/dev/net/ip/top", 0);
	s32 sslFd = IOS_Open("/dev/net/ssl", 0);
	u32 venVer[8] ATTRIBUTE_ALIGN(32) = { 0 };
	if (venFd >= 0)
	{
		DCFlushRange(venVer, sizeof(venVer));
		IOS_Ioctl(venFd, IOCTL_USBV5_GETVERSION, NULL, 0, venVer, sizeof(venVer));
		DCInvalidateRange(venVer, sizeof(venVer));
		IOS_Close(venFd);
	}
	s32 hostId = 0;
	if (soFd >= 0)
	{
		hostId = IOS_Ioctl(soFd, IOCTL_SO_GETHOSTID, NULL, 0, NULL, 0);
		IOS_Close(soFd);
	}
	if (sslFd >= 0)
		IOS_Close(sslFd);
	printf("      USBv5=0x%X | SO hostId=0x%08X | SSL fd=%d\n", venVer[0], (u32)hostId, sslFd);
	s32 wlFd = IOS_Open("/dev/wl0", 0);
	s32 wdFd = IOS_Open("/dev/net/wd/command", 0);
	s32 ethFd = IOS_Open("/dev/net/usbeth/top", 0);
	u32 wlChip[8] ATTRIBUTE_ALIGN(32) = { 0 };
	if (wlFd >= 0)
	{
		DCFlushRange(wlChip, sizeof(wlChip));
		IOS_Ioctl(wlFd, 0x05 /* IOCTL_WL_GET_STATUS */, NULL, 0, wlChip, sizeof(wlChip));
		DCInvalidateRange(wlChip, sizeof(wlChip));
		IOS_Close(wlFd);
	}
	if (wdFd >= 0)
		IOS_Close(wdFd);
	if (ethFd >= 0)
		IOS_Close(ethFd);
	printf("      WL chip=0x%04X | WD fd=%d | USBEth fd=%d\n", wlChip[1], wdFd, ethFd);
	dump_starstruck_kernel_log(8);

	// Stage 6: Start WPAD under StarStruck OH1 and control STM live with Wiimote
	printf("[6/6] Starting WPAD_Init() under StarStruck OH1...\n");
	printf("      Wiimote Controls:\n");
	printf("        [1] LED Bright   [2] LED Dim   [+] LED Flash   [-] LED Off\n");
	printf("        [A] Dump Kernel Log  [B] Rumble  [HOME] Hot Reset Wii\n\n");

	WPAD_Init();
	bool rumble = false;
	u32 lastType = 0xFFFFFFFF;
	while (1)
	{
		if (g_lastStmEvent != 0)
		{
			u32 ev = g_lastStmEvent;
			g_lastStmEvent = 0;
			printf("STM EVENTHOOK FIRED! event=0x%08X (%s)\n", ev,
			       ev == STM_EVENT_RESET ? "RESET BUTTON" : (ev == STM_EVENT_POWER ? "POWER BUTTON" : "OTHER"));
		}

		WPAD_ScanPads();
		u32 type = 0;
		if (WPAD_Probe(0, &type) == WPAD_ERR_NONE && type != lastType)
		{
			lastType = type;
			printf("Wiimote #1 connected under StarStruck (type=%u)!\n", type);
		}

		u32 down = WPAD_ButtonsDown(0);
		if (stmFd >= 0)
		{
			if (down & WPAD_BUTTON_1)
			{
				stm_ioctl_u32(stmFd, IOCTL_STM_LEDFLASH, 0, NULL);
				stm_ioctl_u32(stmFd, IOCTL_STM_LEDMODE, 2, NULL);
				printf("STM LED -> BRIGHT\n");
			}
			if (down & WPAD_BUTTON_2)
			{
				stm_ioctl_u32(stmFd, IOCTL_STM_LEDFLASH, 0, NULL);
				stm_ioctl_u32(stmFd, IOCTL_STM_LEDMODE, 1, NULL);
				printf("STM LED -> DIM (PWM)\n");
			}
			if (down & WPAD_BUTTON_PLUS)
			{
				stm_ioctl_u32(stmFd, IOCTL_STM_LEDFLASH, 1, NULL);
				printf("STM LED -> FLASH\n");
			}
			if (down & WPAD_BUTTON_MINUS)
			{
				stm_ioctl_u32(stmFd, IOCTL_STM_LEDFLASH, 0, NULL);
				stm_ioctl_u32(stmFd, IOCTL_STM_LEDMODE, 0, NULL);
				printf("STM LED -> OFF\n");
			}
		}

		if (down & WPAD_BUTTON_A)
		{
			dump_starstruck_kernel_log(14);
		}
		if (down & WPAD_BUTTON_B)
		{
			rumble = !rumble;
			WPAD_Rumble(0, rumble ? 1 : 0);
			printf("Wiimote rumble -> %s\n", rumble ? "ON" : "OFF");
		}
		if (down & WPAD_BUTTON_HOME)
		{
			printf("Triggering STM_RebootSystem()...\n");
			STM_RebootSystem();
		}

		VIDEO_WaitVSync();
	}
}

//---------------------------------------------------------------------------------
int main(int argc, char** argv)
//---------------------------------------------------------------------------------
{
	VIDEO_Init();
	vmode = VIDEO_GetPreferredMode(NULL);
	xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(vmode));

	VIDEO_Configure(vmode);
	VIDEO_SetNextFramebuffer(xfb);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (vmode->viTVMode & VI_NON_INTERLACE)
		VIDEO_WaitVSync();

	CON_Init(xfb, (vmode->viWidth + vmode->viXOrigin - 640) / 2,
	         (vmode->viHeight + vmode->viYOrigin - 480) / 2, 640, 480, 640 * VI_DISPLAY_PIX_SZ);
	CheckForGecko();
	VIDEO_ClearFrameBuffer(vmode, xfb, COLOR_BLACK);

	WPAD_Init();
	PAD_Init();

	printf("StarStruck 16-Module Loader (Full IOS58 Core + USB + Net + WiFi + SSL)\n");
	printf("----------------------------------------------------------------------\n");
	if (read32(0x0d800064) != 0xFFFFFFFF)
	{
		printf("ERROR: AHB Access Disabled (enable <ahb_access/> in meta.xml)\n");
		sleep(5);
		exit(0);
	}

	printf("AHB Access: ENABLED\n");
	printf("Press [A] on Wiimote to boot StarStruck (16 IOS Modules)\n");
	printf("Press [HOME] to return to Homebrew Channel\n\n");
	write16(0x0d8b420a, 0);

	while (1)
	{
		WPAD_ScanPads();
		PAD_ScanPads();

		u32 pressed = WPAD_ButtonsDown(0);
		u32 gcPressed = PAD_ButtonsDown(0);

		if (pressed & WPAD_BUTTON_HOME || gcPressed & PAD_BUTTON_START)
			return 0;

		if (pressed & WPAD_BUTTON_A || gcPressed & PAD_BUTTON_A)
		{
			printf("Shutting down WPAD/STM and booting StarStruck...\n");
			WPAD_Shutdown();
			__STM_Close();

			s32 fd = -1;
			ioctlv* params = NULL;
			bool booted = false;
			try
			{
				__IOS_ShutdownSubsystems();
				void* mini = (void*)0x90100000;
				memcpy(mini, armboot_bin, armboot_bin_size);
				DCFlushRange(mini, armboot_bin_size);

				fd = IOS_Open("/dev/sha", 0);
				if (fd < 0)
					throw "Failed to open /dev/sha : " + std::to_string(fd);

				params = (ioctlv*)memalign(32, sizeof(ioctlv) * 4);
				if (params == NULL)
					throw "Failed to alloc IOS call data";

				memset(params, 0, sizeof(ioctlv) * 4);
				params[1].data = (void*)0xFFFE0028;
				params[1].len = 0;
				DCFlushRange(params, sizeof(ioctlv) * 4);

				memcpy((void*)0x80000000, loadkernel_bin, loadkernel_bin_size);
				DCFlushRange((void*)0x80000000, loadkernel_bin_size);
				ICInvalidateRange((void*)0x80000000, loadkernel_bin_size);

				s32 ret = IOS_Ioctlv(fd, 0x00, 1, 2, params);
				if (ret < 0)
					throw "Failed to send SHA init : " + std::to_string(ret);

				fd = -1;

				raw_irq_handler_t irq_handler;
				__MaskIrq(IM_PI_ACR);
				irq_handler = IRQ_Free(IRQ_PI_ACR);

				for (u32 counter = 0; !(read32(0x0d000004) & 2); counter++)
				{
					usleep(1000);
					if (counter >= 400)
						break;
				}

				IRQ_Request(IRQ_PI_ACR, irq_handler, NULL);
				__UnmaskIrq(IM_PI_ACR);
				__IPC_Reinitialize();
				printf("StarStruck booted & IPC reinitialized!\n");
				booted = true;
			}
			catch (const std::string& ex)
			{
				printf("IOSBoot Exception -> %s\n", ex.c_str());
			}
			catch (char const* ex)
			{
				printf("IOSBoot Exception -> %s\n", ex);
			}
			catch (...)
			{
				printf("IOSBoot Exception was thrown\n");
			}

			if (params)
				free(params);
			if (fd >= 0)
				IOS_Close(fd);

			if (booted)
			{
				run_starstruck_hardware_tests();
				while (1)
					VIDEO_WaitVSync();
			}
		}

		VIDEO_WaitVSync();
	}

	return 0;
}
