/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - opening /dev/es and receiving its commands

	Copyright (C) 2022-2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <ios/errno.h>
#include <ios/ipc.h>
#include <ios/printk.h>
#include <ios/syscalls.h>
#include <string.h>

#include "content/content.h"
#include "es.h"
#include "filesystem/fs.h"
#include "ioctlv.h"
#include "launch/startup.h"
#include "ticket/limits.h"

#define MAX_CONTEXTS  3
#define TIMER_MESSAGE ((IpcMessage*)0xDEADDEAD)

static ESContext Contexts[MAX_CONTEXTS];

// The handle of /dev/es is the address of its context
static ESContext* FindContext(s32 handle)
{
	for (u32 index = 0; index < MAX_CONTEXTS; index++)
	{
		if ((s32)&Contexts[index] == handle && Contexts[index].IsOpen)
			return &Contexts[index];
	}

	return NULL;
}

static s32 HandleOpen(const OpenMessage* message)
{
	if (strncmp(message->Filepath, ES_DEVICE_NAME, ES_DEVICE_NAME_SIZE) != 0)
		return IPC_ENOENT;

	for (u32 index = 0; index < MAX_CONTEXTS; index++)
	{
		ESContext* context = &Contexts[index];
		if (context->IsOpen)
			continue;

		InitTitleTransfer(&context->Transfer);
		context->UserId = message->UID;
		context->IsOpen = true;
		return (s32)context;
	}

	return ES_FD_EXHAUSTED;
}

static s32 HandleClose(ESContext* context)
{
	if (context == NULL)
		return ES_EINVAL;

	// an import that is not finished stays on the nand, the next import of the title or the next start of IOS removes it
	ResetTitleTransfer(&context->Transfer);
	context->IsOpen = false;
	return IPC_SUCCESS;
}

static s32 HandleRequest(const IpcRequest* request)
{
	ESContext* context;

	switch (request->Command)
	{
		case IOS_OPEN:
			return HandleOpen(&request->Message.Open);
		case IOS_CLOSE:
			return HandleClose(FindContext(request->FileDescriptor));
		case IOS_IOCTLV:
			context = FindContext(request->FileDescriptor);
			return context == NULL ? ES_EINVAL : HandleIoctlv(context, &request->Message.Ioctlv);
		default:
			return IPC_EINVAL;
	}
}

static void HandleMessages(s32 queueId)
{
	while (true)
	{
		IpcMessage* message;
		if (OSReceiveMessage(queueId, &message, None) != IPC_SUCCESS)
			continue;

		if (message == TIMER_MESSAGE)
			UpdatePlaytime();
		else
			OSResourceReply(message, HandleRequest(&message->Request));
	}
}

int main(void)
{
	static void* messages[1] ALIGNED(0x20);

	OSSetThreadPriority(0, 0x50);
	OSSetThreadPriority(0, 0x79);
	printk("$IOSVersion:  ES: %s %s 64M $", __DATE__, __TIME__);

	const s32 queueId = OSCreateMessageQueue(messages, ARRAY_LENGTH(messages));
	if (queueId < 0)
	{
		printk("ES: unable to create the message queue: %d\n", queueId);
		return queueId;
	}

	s32 ret = OSRegisterResourceManager(ES_DEVICE_NAME, queueId);
	if (ret != IPC_SUCCESS)
	{
		printk("ES: unable to register " ES_DEVICE_NAME ": %d\n", ret);
		return ret;
	}

	// it only starts when a title with a time limit does
	SetPlaytimeTimer(OSCreateTimer(0, 0, queueId, TIMER_MESSAGE));

	const u32 processId = (u32)OSGetProcessId();
	OSSetUID(processId, ES_USER_ID);
	OSSetGID(processId, ES_GROUP_ID);
	InitContentHandles();
#ifdef NO_CHAINLOAD
	StartSystem();
#endif

	HandleMessages(queueId);
	return 0;
}
