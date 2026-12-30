/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	mock_nand - /dev/fs and the files of the nand, in memory

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <fs/errors.h>
#include <fs/ioctls.h>
#include <fs/types.h>
#include <ios/errno.h>
#include <ios/ipc.h>
#include <string.h>

#include "es/mock_nand.h"
#include "runtime/test.h"
#include "runtime/test_heap.h"

#define MAX_NODES    0x100
#define MAX_HANDLES  16
#define FIRST_HANDLE 0x40
#define FS_HANDLE    0x20
#define ROOT         0
#define NO_NODE      ((u32) - 1)

typedef struct
{
	bool IsUsed;
	bool IsDirectory;
	bool HasVersionControl;
	char Name[MAX_FILE_SIZE + 1];
	u32 Parent, FirstChild, Next;
	u32 UserId;
	u16 GroupId;
	u8 Permissions[3];
	u8* Data;
	u32 Size;
	u32 OpenCount;
} Node;

typedef struct
{
	u32 Node; // NO_NODE when it is not open
	u32 Mode;
	u32 Position;
} Handle;

// everything that stays when the console is turned off
typedef struct
{
	Node Nodes[MAX_NODES];
	TestHeap Heap;
	u8 Storage[0x60000] ALIGNED(0x40);
} NandState;

static NandState State, SavedState;
static Handle Handles[MAX_HANDLES];
static u32 FsOpenCount;
static u32 ChangeCount, ChangeLimit;

static s32 CreateNode(const FileOperationsParameter* parameters, bool isDirectory);
static s32 DeleteNode(const char* path);

void NandReset(void)
{
	memset(State.Nodes, 0, sizeof(State.Nodes));
	State.Nodes[ROOT] = (Node){ .IsUsed = true, .IsDirectory = true, .FirstChild = NO_NODE, .Next = NO_NODE };
	TestHeapReset(&State.Heap, State.Storage, sizeof(State.Storage));
	ChangeCount = 0;
	ChangeLimit = NAND_NO_LIMIT;
	NandRestart();
}

void NandSave(void)
{
	memcpy(&SavedState, &State, sizeof(State));
}

void NandRestore(void)
{
	memcpy(&State, &SavedState, sizeof(State));
	NandRestart();
}

void NandRestart(void)
{
	for (u32 index = 0; index < MAX_HANDLES; index++) Handles[index].Node = NO_NODE;
	for (u32 index = 0; index < MAX_NODES; index++) State.Nodes[index].OpenCount = 0;
	FsOpenCount = 0;
	DeleteNode("/tmp");
	CreateNode(&(FileOperationsParameter){ .Path = "/tmp", .OwnerPermissions = 3, .GroupPermissions = 3, .OtherPermissions = 3 },
	           true);
}

u32 NandGetOpenCount(void)
{
	u32 count = FsOpenCount;
	for (u32 index = 0; index < MAX_HANDLES; index++) count += Handles[index].Node != NO_NODE;

	return count;
}

void NandSetChangeLimit(u32 changes)
{
	ChangeLimit = changes == NAND_NO_LIMIT ? NAND_NO_LIMIT : ChangeCount + changes;
}

u32 NandGetChangeCount(void)
{
	return ChangeCount;
}

static bool IsPowerGone(void)
{
	return ChangeCount >= ChangeLimit;
}

// ---- the tree

static u32 FindChild(u32 parent, const char* name, u32 length)
{
	for (u32 node = State.Nodes[parent].FirstChild; node != NO_NODE; node = State.Nodes[node].Next)
	{
		if (strlen(State.Nodes[node].Name) == length && memcmp(State.Nodes[node].Name, name, length) == 0)
			return node;
	}

	return NO_NODE;
}

// name gets the last part of the path. The parent is FS_ENOENT when one of the directories does not exist
static s32 FindParent(const char* path, u32* parent, const char** name)
{
	const u32 length = strnlen(path, MAX_FILE_PATH);
	u32 depth = 0;

	if (length == MAX_FILE_PATH || path[0] != '/' || length < 2 || path[length - 1] == '/')
		return FS_EINVAL;

	*parent = ROOT;
	*name = path + 1;
	for (const char* separator = strchr(*name, '/'); separator != NULL; separator = strchr(*name, '/'))
	{
		*parent = FindChild(*parent, *name, (u32)(separator - *name));
		if (*parent == NO_NODE || !State.Nodes[*parent].IsDirectory)
			return FS_ENOENT;

		*name = separator + 1;
		if (++depth >= MAX_PATH_DEPTH)
			return FS_EINVAL;
	}

	return strlen(*name) > MAX_FILE_SIZE || **name == '\0' ? FS_EINVAL : IPC_SUCCESS;
}

static s32 FindNode(const char* path, u32* node)
{
	const char* name;
	u32 parent;

	const s32 ret = FindParent(path, &parent, &name);
	if (ret != IPC_SUCCESS)
		return ret;

	*node = FindChild(parent, name, strlen(name));
	return *node == NO_NODE ? FS_ENOENT : IPC_SUCCESS;
}

static void InsertNode(u32 node, u32 parent)
{
	State.Nodes[node].Parent = parent;
	State.Nodes[node].Next = State.Nodes[parent].FirstChild;
	State.Nodes[parent].FirstChild = node;
}

static void UnlinkNode(u32 node)
{
	u32* link = &State.Nodes[State.Nodes[node].Parent].FirstChild;
	while (*link != node) link = &State.Nodes[*link].Next;

	*link = State.Nodes[node].Next;
}

static bool HasOpenFile(u32 node)
{
	bool isOpen = State.Nodes[node].OpenCount != 0;
	for (u32 child = State.Nodes[node].IsDirectory ? State.Nodes[node].FirstChild : NO_NODE; child != NO_NODE;
	     child = State.Nodes[child].Next)
		isOpen |= HasOpenFile(child);

	return isOpen;
}

static void RemoveNode(u32 node)
{
	UnlinkNode(node);
	while (State.Nodes[node].IsDirectory && State.Nodes[node].FirstChild != NO_NODE)
		RemoveNode(State.Nodes[node].FirstChild);
	if (State.Nodes[node].Data != NULL)
		CHECK(TestHeapFree(&State.Heap, State.Nodes[node].Data));

	memset(&State.Nodes[node], 0, sizeof(Node));
}

static s32 CreateNode(const FileOperationsParameter* parameters, bool isDirectory)
{
	const char* name;
	u32 parent, node = 0;

	const s32 ret = FindParent(parameters->Path, &parent, &name);
	if (ret != IPC_SUCCESS)
		return ret;
	if (FindChild(parent, name, strlen(name)) != NO_NODE)
		return FS_EEXIST;

	while (node < MAX_NODES && State.Nodes[node].IsUsed) node++;
	if (node == MAX_NODES)
		return FS_NO_INODES;

	State.Nodes[node] = (Node){ .IsUsed = true, .IsDirectory = isDirectory, .FirstChild = NO_NODE };
	strlcpy(State.Nodes[node].Name, name, sizeof(State.Nodes[node].Name));
	memcpy(State.Nodes[node].Permissions, &parameters->OwnerPermissions, sizeof(State.Nodes[node].Permissions));
	InsertNode(node, parent);
	return IPC_SUCCESS;
}

static s32 DeleteNode(const char* path)
{
	u32 node;
	const s32 ret = FindNode(path, &node);
	if (ret != IPC_SUCCESS)
		return ret;
	if (HasOpenFile(node))
		return FS_EFDOPEN;

	RemoveNode(node);
	return IPC_SUCCESS;
}

static s32 MoveNode(const FileRenameParameter* parameters)
{
	const char* name;
	u32 node, parent;

	s32 ret = FindNode(parameters->Source, &node);
	if (ret == IPC_SUCCESS)
		ret = FindParent(parameters->Destination, &parent, &name);
	if (ret != IPC_SUCCESS)
		return ret;

	// a file keeps its name when it moves
	if (!State.Nodes[node].IsDirectory && strcmp(State.Nodes[node].Name, name) != 0)
		return FS_EINVAL;
	if (HasOpenFile(node))
		return FS_EFDOPEN;

	const u32 existing = FindChild(parent, name, strlen(name));
	if (existing != NO_NODE)
	{
		if (existing == node || State.Nodes[existing].IsDirectory != State.Nodes[node].IsDirectory)
			return FS_EINVAL;
		if (HasOpenFile(existing))
			return FS_EFDOPEN;
		RemoveNode(existing);
	}

	UnlinkNode(node);
	strlcpy(State.Nodes[node].Name, name, sizeof(State.Nodes[node].Name));
	InsertNode(node, parent);
	return IPC_SUCCESS;
}

static s32 SetNodeAttributes(const FileOperationsParameter* parameters)
{
	u32 node;
	const s32 ret = FindNode(parameters->Path, &node);
	if (ret != IPC_SUCCESS)
		return ret;

	State.Nodes[node].UserId = parameters->UserId;
	State.Nodes[node].GroupId = parameters->GroupId;
	memcpy(State.Nodes[node].Permissions, &parameters->OwnerPermissions, sizeof(State.Nodes[node].Permissions));
	return IPC_SUCCESS;
}

static s32 SetNodeVersionControl(const char* path)
{
	u32 node;
	const s32 ret = FindNode(path, &node);
	if (ret != IPC_SUCCESS)
		return ret;
	if (State.Nodes[node].IsDirectory || State.Nodes[node].Size != 0)
		return FS_EINVAL;

	State.Nodes[node].HasVersionControl = true;
	return IPC_SUCCESS;
}

static s32 ResizeFile(Node* node, u32 size)
{
	u8* data = TestHeapAllocate(&State.Heap, size, 4);
	if (data == NULL)
		return FS_EFBIG;

	if (node->Data != NULL)
	{
		memcpy(data, node->Data, node->Size);
		TestHeapFree(&State.Heap, node->Data);
	}
	node->Data = data;
	node->Size = size;
	return IPC_SUCCESS;
}

// ---- for the tests

void NandCreateDirectory(const char* path)
{
	FileOperationsParameter parameters = { .OwnerPermissions = ReadWrite, .GroupPermissions = ReadWrite };

	for (const char* separator = strchr(path + 1, '/'); separator != NULL; separator = strchr(separator + 1, '/'))
	{
		memset(parameters.Path, 0, sizeof(parameters.Path));
		memcpy(parameters.Path, path, (u32)(separator - path));
		CreateNode(&parameters, true);
	}
	strlcpy(parameters.Path, path, sizeof(parameters.Path));
	CreateNode(&parameters, true);
}

void NandWriteFile(const char* path, const void* data, u32 size)
{
	FileOperationsParameter parameters = { .OwnerPermissions = ReadWrite, .GroupPermissions = ReadWrite };
	u32 node;

	strlcpy(parameters.Path, path, sizeof(parameters.Path));
	*strrchr(parameters.Path, '/') = '\0';
	NandCreateDirectory(parameters.Path);
	strlcpy(parameters.Path, path, sizeof(parameters.Path));
	DeleteNode(path);
	CHECK_EQUAL(CreateNode(&parameters, false), IPC_SUCCESS);
	CHECK_EQUAL(FindNode(path, &node), IPC_SUCCESS);
	CHECK_EQUAL(ResizeFile(&State.Nodes[node], size), IPC_SUCCESS);
	memcpy(State.Nodes[node].Data, data, size);
}

void NandDelete(const char* path)
{
	CHECK_EQUAL(DeleteNode(path), IPC_SUCCESS);
}

const void* NandGetFile(const char* path, u32* size)
{
	static const u8 emptyFile[1] = { 0 };
	u32 node;

	*size = 0;
	if (FindNode(path, &node) != IPC_SUCCESS || State.Nodes[node].IsDirectory)
		return NULL;

	*size = State.Nodes[node].Size;
	return State.Nodes[node].Data == NULL ? emptyFile : State.Nodes[node].Data;
}

bool NandExists(const char* path)
{
	u32 node;
	return FindNode(path, &node) == IPC_SUCCESS;
}

void NandCheckAttributes(const char* path, u32 userId, u16 groupId, u8 owner, u8 group, u8 other)
{
	const u8 permissions[] = { owner, group, other };
	u32 node;

	CHECK_EQUAL(FindNode(path, &node), IPC_SUCCESS);
	if (node == NO_NODE)
		return;

	CHECK_EQUAL(State.Nodes[node].UserId, userId);
	CHECK_EQUAL(State.Nodes[node].GroupId, groupId);
	CHECK_BYTES(State.Nodes[node].Permissions, permissions, sizeof(permissions));
}

static void PrintNode(u32 node, u32 depth)
{
	TestPrint("%*s%s%s %u\n", (int)(depth * 2), "", State.Nodes[node].Name,
	          State.Nodes[node].IsDirectory ? "/" : "", State.Nodes[node].Size);
	for (u32 child = State.Nodes[node].IsDirectory ? State.Nodes[node].FirstChild : NO_NODE; child != NO_NODE;
	     child = State.Nodes[child].Next)
		PrintNode(child, depth + 1);
}

void NandPrint(void)
{
	PrintNode(ROOT, 0);
}

// ---- the syscalls

bool NandIsHandle(s32 fd)
{
	return fd == FS_HANDLE || (fd >= FIRST_HANDLE && fd < FIRST_HANDLE + MAX_HANDLES);
}

static Handle* GetHandle(s32 fd)
{
	Handle* handle = &Handles[fd - FIRST_HANDLE];
	return handle->Node == NO_NODE ? NULL : handle;
}

s32 NandOpen(const char* path, s32 mode)
{
	u32 index = 0, node;

	if (strcmp(path, "/dev/fs") == 0)
	{
		FsOpenCount++;
		return FS_HANDLE;
	}

	const s32 ret = FindNode(path, &node);
	if (ret != IPC_SUCCESS)
		return ret;
	if (State.Nodes[node].IsDirectory)
		return FS_EINVAL;

	while (index < MAX_HANDLES && Handles[index].Node != NO_NODE) index++;
	if (index == MAX_HANDLES)
		return FS_EFDEXHAUSTED;

	Handles[index] = (Handle){ .Node = node, .Mode = (u32)mode };
	State.Nodes[node].OpenCount++;
	return FIRST_HANDLE + (s32)index;
}

s32 NandClose(s32 fd)
{
	if (fd == FS_HANDLE)
	{
		CHECK(FsOpenCount == 1);
		FsOpenCount = 0;
		return IPC_SUCCESS;
	}

	Handle* handle = GetHandle(fd);
	if (handle == NULL)
		return IPC_EINVAL;

	State.Nodes[handle->Node].OpenCount--;
	handle->Node = NO_NODE;
	return IsPowerGone() ? FS_EIO : IPC_SUCCESS;
}

s32 NandRead(s32 fd, void* data, u32 size)
{
	Handle* handle = GetHandle(fd);
	if (handle == NULL)
		return IPC_EINVAL;
	if ((handle->Mode & Read) == 0)
		return FS_EACCESS;

	const Node* node = &State.Nodes[handle->Node];
	const u32 readSize = size < node->Size - handle->Position ? size : node->Size - handle->Position;
	memcpy(data, node->Data + handle->Position, readSize);
	handle->Position += readSize;
	return (s32)readSize;
}

s32 NandWrite(s32 fd, const void* data, u32 size)
{
	Handle* handle = GetHandle(fd);
	if (handle == NULL || data == NULL)
		return IPC_EINVAL;
	if ((handle->Mode & Write) == 0)
		return FS_EACCESS;
	if (IsPowerGone())
		return FS_EIO;

	Node* node = &State.Nodes[handle->Node];
	if (handle->Position + size > node->Size)
	{
		const s32 ret = ResizeFile(node, handle->Position + size);
		if (ret != IPC_SUCCESS)
			return ret;
	}

	ChangeCount++;
	memcpy(node->Data + handle->Position, data, size);
	handle->Position += size;
	return (s32)size;
}

s32 NandSeek(s32 fd, s32 offset, s32 mode)
{
	Handle* handle = GetHandle(fd);
	if (handle == NULL)
		return IPC_EINVAL;

	const u32 size = State.Nodes[handle->Node].Size;
	const u32 start = mode == SeekSet ? 0 : mode == SeekCur ? handle->Position : size;
	if (mode < SeekSet || mode > SeekEnd || start + (u32)offset > size)
		return FS_EINVAL;

	handle->Position = start + (u32)offset;
	return (s32)handle->Position;
}

static s32 ExecuteChange(u32 command, const void* input)
{
	if (IsPowerGone())
		return FS_EIO;

	s32 ret = FS_EINVAL;
	switch (command)
	{
		case IOCTL_CREATEDIR:
		case IOCTL_CREATEFILE:
			ret = CreateNode(input, command == IOCTL_CREATEDIR);
			break;
		case IOCTL_SETATTR:
			ret = SetNodeAttributes(input);
			break;
		case IOCTL_DELETE:
			ret = DeleteNode(input);
			break;
		case IOCTL_RENAME:
			ret = MoveNode(input);
			break;
		case IOCTL_SETFILEVERCTRL:
			ret = SetNodeVersionControl(((const FileOperationsParameter*)input)->Path);
			break;
		default:
			CHECK(!"ES should not use this command of FS");
			break;
	}

	if (ret == IPC_SUCCESS)
		ChangeCount++;
	return ret;
}

s32 NandIoctl(s32 fd, u32 command, void* input, u32 inputLength, void* output, u32 outputLength)
{
	if (command == IOCTL_GETFILESTATS)
	{
		const Handle* handle = GetHandle(fd);
		CHECK_EQUAL(outputLength, sizeof(FileStatistics));
		if (handle == NULL)
			return IPC_EINVAL;

		*(FileStatistics*)output = (FileStatistics){ State.Nodes[handle->Node].Size, handle->Position };
		return IPC_SUCCESS;
	}

	CHECK_EQUAL(fd, FS_HANDLE);
	if (command == IOCTL_GETSTATS)
	{
		memset(output, 0, outputLength);
		return IPC_SUCCESS;
	}

	CHECK(inputLength != 0);
	return ExecuteChange(command, input);
}

s32 NandReadDirectory(const char* path, char* names, u32* count)
{
	u32 directory, entries = 0;

	const s32 ret = FindNode(path, &directory);
	if (ret != IPC_SUCCESS)
		return ret;
	if (!State.Nodes[directory].IsDirectory)
		return FS_EINVAL;

	for (u32 node = State.Nodes[directory].FirstChild; node != NO_NODE; node = State.Nodes[node].Next, entries++)
	{
		if (names == NULL)
			continue;
		if (entries == *count)
			break;

		strlcpy(names, State.Nodes[node].Name, MAX_FILE_SIZE + 1);
		names += strlen(names) + 1;
	}

	*count = entries;
	return IPC_SUCCESS;
}
