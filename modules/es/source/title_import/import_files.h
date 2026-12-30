/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - the files of a title that is being imported

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

#include <types.h>

#include "es_types.h"

// A title is put together in /import and moves to /title when everything is there. When it is an update, the old contents
// are in /import too, together with their tmd. So whatever happens, a directory in /import with a tmd is a complete title

// Creates the directories. Contents that are already installed move to /import
s32 PrepareImport(const TitleMetadata* tmd);
// Moves the title to /title, without the files that are not in its tmd
s32 CommitImport(const TitleMetadata* tmd);
// Goes back to what was installed before
s32 RollbackImport(TitleID title);
// The same, for every title that was still being imported when the console was turned off
void FinishStaleImports(void);

// ES_EINVAL when a content that the title can not do without is not there
s32 CheckRequiredContents(const TitleMetadata* tmd);
