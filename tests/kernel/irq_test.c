/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	irq_test - unit tests for kernel IRQ dispatch and event handler syscalls

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/processor.h>
#include <string.h>

#include "core/hollywood.h"
#include "interrupt/irq.h"
#include "messaging/messageQueue.h"
#include "runtime/mock_kernel.h"
#include "runtime/test.h"
#include "scheduler/threads.h"

extern void IrqHandler(ThreadContext* context);

static ThreadInfo MainThread;
static ThreadInfo WaitingThread;
static ThreadInfo SentinelThread;
ThreadInfo* CurrentThread = &MainThread;
ThreadQueue SchedulerQueue;
MessageQueue MessageQueues[MAX_MESSAGEQUEUES];

static u32 SdhcFallbackCount = 0;
static u32 UnknownIrqLogCount = 0;
static u32 PushedThreadCount = 0;
static ThreadInfo* LastPushedThread = NULL;

void SetDomainAccessControlRegister(u32 value UNUSED)
{
}

u32 GetProcessID(void)
{
	return CurrentThread->ProcessId;
}

void sdhc_irq(void)
{
	SdhcFallbackCount++;
}

int gecko_printf(const char* fmt UNUSED, ...)
{
	UnknownIrqLogCount++;
	return 0;
}

void ThreadQueue_PushThread(ThreadQueue* queue, ThreadInfo* thread)
{
	(void)queue;
	PushedThreadCount++;
	LastPushedThread = thread;
}

ThreadInfo* ThreadQueue_PopThread(ThreadQueue* queue)
{
	ThreadInfo* first = queue->NextThread;
	queue->NextThread = first->NextThread;
	first->NextThread = NULL;
	return first;
}

static void SetupQueue(s32 qid, u32 pid, void** heap, u32 size)
{
	memset(&MessageQueues[qid], 0, sizeof(MessageQueues[qid]));
	SentinelThread.NextThread = NULL;
	MessageQueues[qid].ReceiveThreadQueue.NextThread = &SentinelThread;
	MessageQueues[qid].SendThreadQueue.NextThread = &SentinelThread;
	MessageQueues[qid].ProcessId = pid;
	MessageQueues[qid].QueueSize = size;
	MessageQueues[qid].QueueHeap = heap;
}

static void TestClearAndEnablePermissions(void)
{
	static const struct
	{
		u32 irq;
		u32 allowedPid;
		u32 maskBit;
	} table[] = {
		{ IRQ_EHCI, EHCIId, IRQF_EHCI },
		{ IRQ_OHCI0, OH0Id, IRQF_OHCI0 },
		{ IRQ_OHCI1, OH1Id, IRQF_OHCI1 },
		{ IRQ_SDHC, SDIId, IRQF_SDHC },
		{ IRQ_WIFI, WLId, IRQF_WIFI },
		{ IRQ_GPIO1, STMId, IRQF_GPIO1 },
		{ IRQ_RESET, STMId, IRQF_RESET },
		{ IRQ_DI, DIId, IRQF_DI },
		{ IRQ_IPC, KernelId, IRQF_IPC },
	};

	for (u32 i = 0; i < ARRAY_LENGTH(table); i++)
	{
		// Wrong PID must be rejected
		write32(HW_ARMIRQMASK, 0);
		write32(HW_ARMIRQFLAG, 0);
		CurrentThread->ProcessId = (table[i].allowedPid == KernelId) ? ESId : KernelId;
		CHECK_EQUAL(ClearAndEnableEvent(table[i].irq), IPC_EACCES);
		CHECK_EQUAL(read32(HW_ARMIRQMASK), 0U);

		// Owning PID succeeds and sets mask bit
		CurrentThread->ProcessId = table[i].allowedPid;
		CHECK_EQUAL(ClearAndEnableEvent(table[i].irq), IPC_SUCCESS);
		CHECK_EQUAL(read32(HW_ARMIRQMASK), table[i].maskBit);
		CHECK_EQUAL(read32(HW_ARMIRQFLAG), table[i].maskBit);
	}

	// Convenience wrappers
	write32(HW_ARMIRQMASK, 0);
	CurrentThread->ProcessId = DIId;
	CHECK_EQUAL(ClearAndEnableDIInterrupt(), IPC_SUCCESS);
	CHECK_EQUAL(read32(HW_ARMIRQMASK), IRQF_DI);

	write32(HW_ARMIRQMASK, 0);
	CurrentThread->ProcessId = SDIId;
	CHECK_EQUAL(ClearAndEnableSDInterrupt(0), IPC_SUCCESS);
	CHECK_EQUAL(read32(HW_ARMIRQMASK), IRQF_SDHC);

	write32(HW_ARMIRQMASK, 0);
	CurrentThread->ProcessId = WLId;
	CHECK_EQUAL(ClearAndEnableSDInterrupt(1), IPC_SUCCESS);
	CHECK_EQUAL(read32(HW_ARMIRQMASK), IRQF_WIFI);

	// Unknown IRQ returns IPC_EINVAL
	CHECK_EQUAL(ClearAndEnableEvent(99), IPC_EINVAL);
	MockCheckInterruptsAreEnabled();
}

static void TestIrqDispatchForModules(void)
{
	static const struct
	{
		u8 irq;
		u32 pid;
		u32 flagBit;
		void* sentinel;
	} cases[] = {
		{ IRQ_DI, DIId, IRQF_DI, (void*)0x11110001 },
		{ IRQ_SDHC, SDIId, IRQF_SDHC, (void*)0x11110002 },
		{ IRQ_GPIO1, STMId, IRQF_GPIO1, (void*)0x11110003 },
		{ IRQ_RESET, STMId, IRQF_RESET, (void*)0x11110004 },
		{ IRQ_OHCI0, OH0Id, IRQF_OHCI0, (void*)0x11110005 },
		{ IRQ_OHCI1, OH1Id, IRQF_OHCI1, (void*)0x11110006 },
		{ IRQ_EHCI, EHCIId, IRQF_EHCI, (void*)0x11110007 },
		{ IRQ_WIFI, WLId, IRQF_WIFI, (void*)0x11110008 },
		{ IRQ_IPC, KernelId, IRQF_IPC, (void*)0x11110009 },
	};

	void* qHeap[4];
	UnknownIrqLogCount = 0;

	for (u32 i = 0; i < ARRAY_LENGTH(cases); i++)
	{
		SetupQueue((s32)i, cases[i].pid, qHeap, 4);
		CurrentThread->ProcessId = cases[i].pid;
		CHECK_EQUAL(RegisterEventHandler(cases[i].irq, (s32)i, cases[i].sentinel), IPC_SUCCESS);

		// Simulate hardware raising this IRQ while unmasked
		write32(HW_ARMIRQMASK, cases[i].flagBit);
		write32(HW_ARMIRQFLAG, cases[i].flagBit);
		IrqHandler(&MainThread.Context);

		// IRQ must be masked after dispatch so user module can re-enable via ClearAndEnableEvent
		CHECK_EQUAL(read32(HW_ARMIRQMASK) & cases[i].flagBit, 0U);
		CHECK_EQUAL(MessageQueues[i].Used, 1U);
		CHECK_EQUAL(qHeap[0], cases[i].sentinel);

		CHECK_EQUAL(UnregisterEventHandler(cases[i].irq), IPC_SUCCESS);
	}

	CHECK_EQUAL(UnknownIrqLogCount, 0U);
	MockCheckInterruptsAreEnabled();
}

static void TestSdhcBootFallbackAndWakeup(void)
{
	// With no SDI handler registered, IRQF_SDHC falls back to kernel boot sdhc_irq()
	SdhcFallbackCount = 0;
	write32(HW_ARMIRQMASK, IRQF_SDHC);
	write32(HW_ARMIRQFLAG, IRQF_SDHC);
	IrqHandler(&MainThread.Context);
	CHECK_EQUAL(SdhcFallbackCount, 1U);
	CHECK_EQUAL(read32(HW_ARMIRQMASK) & IRQF_SDHC, 0U);

	// Register SDI handler and attach a waiting receiver thread; IRQ must wake it up
	void* qHeap[4];
	SetupQueue(10, SDIId, qHeap, 4);
	WaitingThread.ThreadState = Waiting;
	WaitingThread.NextThread = &SentinelThread;
	MessageQueues[10].ReceiveThreadQueue.NextThread = &WaitingThread;

	CurrentThread->ProcessId = SDIId;
	CHECK_EQUAL(RegisterEventHandler(IRQ_SDHC, 10, (void*)0x22220001), IPC_SUCCESS);

	PushedThreadCount = 0;
	LastPushedThread = NULL;
	write32(HW_ARMIRQMASK, IRQF_SDHC);
	write32(HW_ARMIRQFLAG, IRQF_SDHC);
	IrqHandler(&MainThread.Context);

	CHECK_EQUAL(SdhcFallbackCount, 1U);
	CHECK_EQUAL(MessageQueues[10].Used, 1U);
	CHECK_EQUAL(qHeap[0], (void*)0x22220001);
	CHECK_EQUAL(WaitingThread.ThreadState, Ready);
	CHECK_EQUAL(WaitingThread.Context.Registers[0], (u32)IPC_SUCCESS);
	CHECK_EQUAL(LastPushedThread, &WaitingThread);
	CHECK_EQUAL(UnregisterEventHandler(IRQ_SDHC), IPC_SUCCESS);
}

int main(void)
{
	TestClearAndEnablePermissions();
	TestIrqDispatchForModules();
	TestSdhcBootFallbackAndWakeup();
	return TestFinish("irq");
}
