/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	Copyright (C) 2021	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include "types.h"
#include "ios/sha.h"

typedef struct
{
	ShaContext ShaContext;
	u8 Unknown[0x44];
} IOSCHashContext;
CHECK_SIZE(IOSCHashContext, 0x60);
CHECK_OFFSET(IOSCHashContext, 0x00, ShaContext);

// A wii disc has clusters of 0x8000 bytes: hashes and data, both encrypted. 8 clusters are a subgroup and 8 subgroups a group.
// Every table is the same in all the clusters it is about
#define DISC_CLUSTER_DATA_SIZE 0x7C00
#define DISC_CLUSTER_BLOCKS    31
#define DISC_BLOCK_SIZE        0x400
#define DISC_HASHES_PER_LEVEL  8

typedef struct
{
	FinalShaHash H0[DISC_CLUSTER_BLOCKS]; // the blocks of the data of this cluster
	u8 H0Padding[0x14];
	FinalShaHash H1[DISC_HASHES_PER_LEVEL]; // the H0 tables of the subgroup
	u8 H1Padding[0x20];
	FinalShaHash H2[DISC_HASHES_PER_LEVEL]; // the H1 tables of the group
	u8 H2Padding[0x20];
} DiscClusterHashes;
CHECK_SIZE(DiscClusterHashes, 0x400);
CHECK_OFFSET(DiscClusterHashes, 0x000, H0);
CHECK_OFFSET(DiscClusterHashes, 0x280, H1);
CHECK_OFFSET(DiscClusterHashes, 0x340, H2);
