/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_ios - the kernel for OH1: its syscalls and threads, and sending it messages

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/irq.h>
#include <ios/gecko.h>
#include <ios/printk.h>
#include <ios/processor.h>
#include <ios/syscalls.h>
#include <string.h>

#include "deviceManagement.h"
#include "oh1/mock_ios.h"
#include "oh1/mock_ohci.h"
#include "runtime/test.h"
#include "runtime/test_heap.h"

#define MAIN_STACK_SIZE    0x800 // the size in the Makefile of OH0/OH1
#define MAIN_PRIORITY      0x58  // same
#ifdef OHCI_TEST_OH0
#define HCCA               ((u8*)0x13870000)
#define INTERRUPT_TABLE    ((u8*)0x13870400) // 63 endpoints
#define OHCI_TEST_PATH     "/dev/usb/oh0"
#define OHCI_TEST_IRQ      IRQ_OHCI0
#else
#define HCCA               ((u8*)0x13880000)
#define INTERRUPT_TABLE    ((u8*)0x13880400) // 63 endpoints
#define OHCI_TEST_PATH     "/dev/usb/oh1"
#define OHCI_TEST_IRQ      IRQ_OHCI1
#endif
#define INTERRUPT_COUNT    63
#define USB_MEMORY_SIZE    0x5400
#define HEAP_ID            2
#define TIMER_ID           3
#define FIRST_QUEUE_ID     4
#define MAX_QUEUES         4
#define MAX_FLUSHES        0x20
#define FRAME_MICROSECONDS 1000
#define UNUSED_STACK       0xDEADBEEF
#define SAVED_REGISTERS    9

enum
{
	TestThread, // it only runs when the driver has nothing to do
	MainThread,
	WorkerThread,
	THREAD_COUNT,
};

typedef struct
{
	ThreadFunc Function;
	void* Argument;
	u32* Stack;
	u32 StackSize;
	u32 StackPointer;
	s32 Priority;
	s32 QueueId;     // it waits for a message in this queue, or -1
	s32 FullQueueId; // it waits for a place in this queue, or -1
	bool IsStarted;
} Thread;

typedef struct
{
	void** Messages;
	u32 Size;
	u32 First;
	u32 Used;
} Queue;

int Oh1Main(void);
void SwitchStack(u32* savedStack, u32 newStack);
s32 CallOnStack(const void* function, const u32 arguments[8], u32 stackTop);

static Thread Threads[THREAD_COUNT];
static u32 CurrentThread;
static u32 MainStack[MAIN_STACK_SIZE / sizeof(u32)] ALIGNED(8);
static u32 StackUse[THREAD_COUNT];
static u32 InterruptStack[0x400] ALIGNED(8);

static Queue Queues[MAX_QUEUES];
static u32 QueueCount;
static s32 DeviceQueueId;

static struct
{
	s32 QueueId;
	void* Message;
	u32 EndFrame;
	bool IsRunning;
} Timer;

static struct
{
	s32 QueueId;
	void* Message;
	bool IsEnabled;
} Event;

static TestHeap Heap;
static u32 AllocationsLeft;
static bool IsStopped;
static u32 PendingCount;
static u32 InterruptionSeed;
static bool IsInterrupted;
static bool IsMiddleOfFrame;

static struct
{
	u32 Start;
	u32 Size;
} Flushes[MAX_FLUSHES];
static u32 FlushCount;

// ---- threads

static bool CanRun(const Thread* thread)
{
	if (thread->QueueId >= 0 && Queues[thread->QueueId - FIRST_QUEUE_ID].Used == 0)
		return false;
	if (thread->FullQueueId >= 0 &&
	    Queues[thread->FullQueueId - FIRST_QUEUE_ID].Used == Queues[thread->FullQueueId - FIRST_QUEUE_ID].Size)
		return false;

	return thread->IsStarted;
}

// Starts the thread with the highest priority, a thread with the same priority has to wait
static void Schedule(void)
{
	const u32 previous = CurrentThread;
	u32 next = CanRun(&Threads[previous]) ? previous : TestThread;

	for (u32 index = 0; index < THREAD_COUNT; index++)
	{
		if (CanRun(&Threads[index]) && Threads[index].Priority > Threads[next].Priority)
			next = index;
	}

	if (next == previous)
		return;

	CurrentThread = next;
	SwitchStack(&Threads[previous].StackPointer, Threads[next].StackPointer);
}

static void StopCurrentThread(void)
{
	Threads[CurrentThread].IsStarted = false;
	Schedule();
	CHECK(!"a stopped thread runs again");
}

static void StartOfThread(void)
{
	Thread* thread = &Threads[CurrentThread];
	thread->Function(thread->Argument);
	StopCurrentThread();
}

static int RunMain(void* argument UNUSED)
{
	return Oh1Main();
}

static void PrepareThread(u32 index, ThreadFunc function, void* argument, u32* stackTop, u32 stackSize, s32 priority)
{
	u32* registers = stackTop - SAVED_REGISTERS;

	for (u32* word = stackTop - stackSize / sizeof(u32); word < stackTop; word++) *word = UNUSED_STACK;
	registers[SAVED_REGISTERS - 1] = (u32)StartOfThread;
	Threads[index] = (Thread){ .Function = function,
		                       .Argument = argument,
		                       .Stack = stackTop - stackSize / sizeof(u32),
		                       .StackSize = stackSize,
		                       .StackPointer = (u32)registers,
		                       .Priority = priority,
		                       .QueueId = -1,
		                       .FullQueueId = -1 };
}

static bool SendToQueue(s32 queueId, void* message)
{
	Queue* queue = &Queues[queueId - FIRST_QUEUE_ID];

	if (queue->Used == queue->Size)
		return false;

	queue->Messages[(queue->First + queue->Used) % queue->Size] = message;
	queue->Used++;
	return true;
}

// ---- time and interrupts

static void RunInterrupt(bool isLate)
{
	if (!Event.IsEnabled || !(isLate || ControllerHasInterrupt()))
		return;

	Event.IsEnabled = false;
	SendToQueue(Event.QueueId, Event.Message);
}

static void RunHalfFrame(void)
{
	IsMiddleOfFrame = !IsMiddleOfFrame;
	if (!IsMiddleOfFrame)
	{
		ControllerRunTransfers();
		return;
	}

	ControllerStartFrame();
	if (Timer.IsRunning && ControllerGetFrame() >= Timer.EndFrame)
	{
		Timer.IsRunning = false;
		SendToQueue(Timer.QueueId, Timer.Message);
	}
}

// Every syscall is a moment where an interrupt can start the other thread
static void EnterKernel(void)
{
	static const u32 arguments[8];
	bool isLate = false;

	if (InterruptionSeed != 0 && CurrentThread != TestThread && !IsInterrupted)
	{
		InterruptionSeed ^= InterruptionSeed << 13;
		InterruptionSeed ^= InterruptionSeed >> 17;
		InterruptionSeed ^= InterruptionSeed << 5;
		if ((InterruptionSeed & 3) == 0)
		{
			IsInterrupted = true;
			CallOnStack(RunHalfFrame, arguments, (u32)&InterruptStack[ARRAY_LENGTH(InterruptStack)]);
			IsInterrupted = false;
			// the interrupt could be on its way when the driver turned it off
			isLate = (InterruptionSeed & 4) != 0;
		}
	}

	RunInterrupt(isLate);
	Schedule();
}

void Oh1RunFrames(u32 count)
{
	for (u32 half = 0; half < 2 * count; half++)
	{
		RunHalfFrame();
		RunInterrupt(false);
		Schedule();
	}
}

static bool IsWaitingForMessages(void)
{
	const Thread* thread = &Threads[MainThread];
	return !thread->IsStarted || (DeviceQueueId != 0 && thread->QueueId == DeviceQueueId);
}

// ---- running the driver

void Oh1Start(void)
{
	memset(HCCA, 0xCD, USB_MEMORY_SIZE);
	memset(Devices, 0, sizeof(Devices));
	memset(Queues, 0, sizeof(Queues));
	memset(&Timer, 0, sizeof(Timer));
	memset(&Event, 0, sizeof(Event));
	memset(Threads, 0, sizeof(Threads));
	QueueCount = 0;
	DeviceQueueId = 0;
	PendingCount = 0;
	IsStopped = false;
	IsMiddleOfFrame = false;
	CurrentThread = TestThread;
	Threads[TestThread] = (Thread){ .Priority = -1, .QueueId = -1, .FullQueueId = -1, .IsStarted = true };
	PrepareThread(MainThread, RunMain, NULL, &MainStack[ARRAY_LENGTH(MainStack)], sizeof(MainStack), MAIN_PRIORITY);
	Threads[MainThread].IsStarted = true;
	Schedule();
	for (u32 frame = 0; !IsWaitingForMessages() && frame < OH1_DEFAULT_FRAMES; frame++) Oh1RunFrames(1);
	CHECK(IsWaitingForMessages());
}

u32 Oh1GetStackUse(bool isWorker)
{
	return StackUse[isWorker ? WorkerThread : MainThread];
}

bool Oh1IsRunning(void)
{
	return Threads[MainThread].IsStarted && !IsStopped;
}

void Oh1Stop(void)
{
	CHECK_EQUAL(PendingCount, 0);
	for (u32 index = MainThread; index < THREAD_COUNT; index++)
	{
		const Thread* thread = &Threads[index];
		if (thread->Stack == NULL)
			continue;

		u32 unused = 0;
		while (thread->Stack[unused] == UNUSED_STACK) unused++;
		CHECK(unused != 0);
		const u32 used = thread->StackSize - unused * sizeof(u32);
		if (used > StackUse[index])
			StackUse[index] = used;
	}
	Oh1SetInterruptions(0);
	Oh1SetAllocationLimit(OH1_NO_LIMIT);
}

void Oh1SetInterruptions(u32 seed)
{
	InterruptionSeed = seed;
}

void Oh1SetAllocationLimit(u32 count)
{
	AllocationsLeft = count;
}

u32 Oh1GetBlockCount(void)
{
	return Heap.BlockCount;
}

bool Oh1WasFlushed(const void* address, u32 size)
{
	for (u32 index = 0; index < FlushCount; index++)
	{
		if ((u32)address >= Flushes[index].Start &&
		    (u32)address + size <= Flushes[index].Start + Flushes[index].Size)
			return true;
	}
	return false;
}

bool KernelIsAllocated(const void* address, u32 size)
{
	const u8* data = address;

	if (data >= INTERRUPT_TABLE && data + size <= INTERRUPT_TABLE + INTERRUPT_COUNT * sizeof(OhciEndpointDescriptor))
		return true;

	for (u32 index = 0; index < Heap.BlockCount; index++)
	{
		const TestHeapBlock* block = &Heap.Blocks[index];
		if (data >= block->Data && data + size <= block->Data + block->Size)
			return true;
	}
	return false;
}

// ---- requests

void Oh1Send(Oh1Request* request)
{
	CHECK(!request->IsPending);
	request->IsPending = true;
	PendingCount++;
	FlushCount = 0;
	while (!SendToQueue(DeviceQueueId, request)) Oh1RunFrames(1);
	Schedule();
}

s32 Oh1Wait(Oh1Request* request)
{
	for (u32 frame = 0; request->IsPending && frame < OH1_DEFAULT_FRAMES; frame++) Oh1RunFrames(1);

	CHECK(!request->IsPending);
	return request->Result;
}

s32 Oh1Open(const char* path)
{
	static Oh1Request request;

	request.Message.Request = (IpcRequest){ .Command = IOS_OPEN, .Message.Open = { (char*)path, NoAccess, 0, 0 } };
	Oh1Send(&request);
	return Oh1Wait(&request);
}

s32 Oh1Close(s32 handle)
{
	static Oh1Request request;

	request.Message.Request = (IpcRequest){ .Command = IOS_CLOSE, .FileDescriptor = handle };
	Oh1Send(&request);
	return Oh1Wait(&request);
}

s32 Oh1Ioctl(s32 handle, u32 command, void* output, u32 length)
{
	static Oh1Request request;

	request.Message.Request = (IpcRequest){ .Command = IOS_IOCTL,
		                                    .FileDescriptor = handle,
		                                    .Message.Ioctl = { command, NULL, 0, output, length } };
	Oh1Send(&request);
	return Oh1Wait(&request);
}

void Oh1PrepareIoctlv(Oh1Request* request, s32 handle, u32 command, u32 inputCount, u32 ioCount)
{
	request->Message.Request = (IpcRequest){ .Command = IOS_IOCTLV,
		                                     .FileDescriptor = handle,
		                                     .Message.Ioctlv = { command, inputCount, ioCount, request->Vectors } };
}

// ---- syscalls

s32 OSResourceReply(IpcMessage* message, s32 result)
{
	Oh1Request* request = (Oh1Request*)message;

	EnterKernel();
	CHECK(request != NULL && request->IsPending);
	request->IsPending = false;
	request->Result = result;
	PendingCount--;
	return IPC_SUCCESS;
}

s32 OSRegisterResourceManager(const char* path, const s32 queueId)
{
	EnterKernel();
	CHECK(strncmp(path, OHCI_TEST_PATH, 13) == 0);
	DeviceQueueId = queueId;
	return IPC_SUCCESS;
}

s32 OSCreateMessageQueue(void* messages, u32 size)
{
	EnterKernel();
	CHECK(QueueCount < MAX_QUEUES && size != 0);
	Queues[QueueCount] = (Queue){ .Messages = messages, .Size = size };
	return (s32)QueueCount++ + FIRST_QUEUE_ID;
}

s32 OSDestroyMessageQueue(s32 queueId)
{
	EnterKernel();
	Queues[queueId - FIRST_QUEUE_ID].Size = 0;
	return IPC_SUCCESS;
}

s32 OSSendMessage(s32 queueId, void* message, MessageQueueFlags flags)
{
	EnterKernel();
	CHECK_EQUAL(flags, None);
	Threads[CurrentThread].FullQueueId = queueId;
	Schedule();
	Threads[CurrentThread].FullQueueId = -1;
	CHECK(SendToQueue(queueId, message));
	Schedule();
	return IPC_SUCCESS;
}

s32 OSReceiveMessage(s32 queueId, void* message, MessageQueueFlags flags)
{
	Queue* queue = &Queues[queueId - FIRST_QUEUE_ID];
	Thread* thread = &Threads[CurrentThread];

	EnterKernel();
	CHECK_EQUAL(flags, None);
	for (u32 index = 0; index < THREAD_COUNT; index++)
		CHECK(index == CurrentThread || Threads[index].QueueId != queueId);

	thread->QueueId = queueId;
	Schedule();
	thread->QueueId = -1;
	if (message != NULL)
		*(void**)message = queue->Messages[queue->First];
	queue->First = (queue->First + 1) % queue->Size;
	queue->Used--;
	return IPC_SUCCESS;
}

s32 OSRegisterEventHandler(u8 device, s32 queueId, void* message)
{
	EnterKernel();
	CHECK_EQUAL(device, OHCI_TEST_IRQ);
	Event.QueueId = queueId;
	Event.Message = message;
	return IPC_SUCCESS;
}

s32 OSClearAndEnableEvent(u32 event)
{
	EnterKernel();
	CHECK_EQUAL(event, OHCI_TEST_IRQ);
	Event.IsEnabled = true;
	return IPC_SUCCESS;
}

s32 OSCreateTimer(u32 delay, u32 period, const s32 queueId, void* message)
{
	EnterKernel();
	CHECK(delay == 0 && period == 0);
	Timer.QueueId = queueId;
	Timer.Message = message;
	return TIMER_ID;
}

s32 OSRestartTimer(s32 timerId, u32 delay, u32 period)
{
	EnterKernel();
	CHECK(timerId == TIMER_ID && period == 0 && !Timer.IsRunning);
	// a timer without a delay never ends
	Timer.IsRunning = delay != 0;
	Timer.EndFrame = ControllerGetFrame() + (delay + FRAME_MICROSECONDS - 1) / FRAME_MICROSECONDS;
	return IPC_SUCCESS;
}

s32 OSStopTimer(s32 timerId)
{
	EnterKernel();
	CHECK_EQUAL(timerId, TIMER_ID);
	Timer.IsRunning = false;
	return IPC_SUCCESS;
}

s32 OSCreateHeap(void* memory, u32 size)
{
	EnterKernel();
	CHECK((u8*)memory + size == HCCA + USB_MEMORY_SIZE);
	TestHeapReset(&Heap, memory, size);
	return HEAP_ID;
}

s32 OSDestroyHeap(s32 heapId)
{
	CHECK_EQUAL(heapId, HEAP_ID);
	return IPC_SUCCESS;
}

void* OSAlignedAllocateMemory(s32 heapId, u32 size, u32 alignment)
{
	EnterKernel();
	CHECK_EQUAL(heapId, HEAP_ID);
	if (AllocationsLeft == 0)
		return NULL;

	AllocationsLeft -= AllocationsLeft != OH1_NO_LIMIT;
	return TestHeapAllocate(&Heap, size, alignment);
}

void* OSAllocateMemory(s32 heapId, u32 size)
{
	return OSAlignedAllocateMemory(heapId, size, 0x20);
}

s32 OSFreeMemory(s32 heapId, void* data)
{
	EnterKernel();
	CHECK_EQUAL(heapId, HEAP_ID);
	CHECK(TestHeapFree(&Heap, data));
	return IPC_SUCCESS;
}

s32 OSCreateThread(ThreadFunc function, void* argument, u32* stackTop, u32 stackSize, s32 priority, u32 detached)
{
	EnterKernel();
	CHECK(((u32)stackTop & 7) == 0);
	CHECK(priority <= MAIN_PRIORITY && detached == 1);
	PrepareThread(WorkerThread, function, argument, stackTop, stackSize, priority);
	return WorkerThread;
}

s32 OSStartThread(s32 threadId)
{
	CHECK_EQUAL(threadId, WorkerThread);
	Threads[threadId].IsStarted = true;
	EnterKernel();
	return IPC_SUCCESS;
}

s32 OSStopThread(s32 threadId, int result UNUSED)
{
	CHECK_EQUAL(threadId, 0);
	IsStopped = true;
	StopCurrentThread();
	return IPC_SUCCESS;
}

s32 OSGetThreadPriority(s32 threadId)
{
	CHECK_EQUAL(threadId, 0);
	return Threads[CurrentThread].Priority;
}

s32 OSSetThreadPriority(s32 threadId, s32 priority)
{
	CHECK_EQUAL(threadId, 0);
	// a thread can not get more than it started with
	if (priority > MAIN_PRIORITY)
		return IPC_EINVAL;

	Threads[CurrentThread].Priority = priority;
	EnterKernel();
	return IPC_SUCCESS;
}

void OSDCFlushRange(const void* start, u32 size)
{
	EnterKernel();
	if (FlushCount < MAX_FLUSHES)
	{
		Flushes[FlushCount].Start = (u32)start;
		Flushes[FlushCount++].Size = size;
	}
}

void OSDCInvalidateRange(const void* start UNUSED, u32 size UNUSED)
{
	EnterKernel();
}

void OSAhbFlushFrom(AHBDEV type UNUSED)
{
	EnterKernel();
}

void OSAhbFlushTo(AHBDEV type UNUSED)
{
	EnterKernel();
}

// printk is the real one, it needs a big part of the stack of a thread
u32 GetCurrentStatusRegister(void)
{
	return SPSR_USER_MODE;
}

void OSPrintk(const char* text UNUSED)
{
	EnterKernel();
}

u32 gecko_printf(const char* format UNUSED, ...)
{
	CHECK(!"the driver does not run in the kernel");
	return 0;
}
