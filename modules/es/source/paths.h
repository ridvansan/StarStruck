/*
	StarStruck - a Free Software reimplementation for the Nintendo/BroadOn IOS.
	ES Module - where everything is on the nand

	Copyright (C) 2026	DacoTaco

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#pragma once

// these have a directory for every type of title, with a directory or a file for every title
#define TITLE_ROOT               "/title"
#define TICKET_ROOT              "/ticket"
#define IMPORT_ROOT              "/import"

// a type and an id of a title are always 2 numbers with 8 digits
#define TITLE_DIRECTORY          TITLE_ROOT "/%08x/%08x"
#define TITLE_DATA_DIRECTORY     TITLE_DIRECTORY "/data"
#define TITLE_CONTENT_DIRECTORY  TITLE_DIRECTORY "/content"
#define TITLE_CONTENT_PATH       TITLE_CONTENT_DIRECTORY "/%08x.app"
#define TITLE_TMD_PATH           TITLE_CONTENT_DIRECTORY "/title.tmd"

// titles that are being installed, or updated
#define IMPORT_DIRECTORY         IMPORT_ROOT "/%08x/%08x"
#define IMPORT_CONTENT_DIRECTORY IMPORT_DIRECTORY "/content"
#define IMPORT_CONTENT_PATH      IMPORT_CONTENT_DIRECTORY "/%08x.app"
#define IMPORT_TMD_PATH          IMPORT_CONTENT_DIRECTORY "/title.tmd"
#define TEMPORARY_CONTENT_PATH   "/tmp/%08x.app"
#define TEMPORARY_TMD_PATH       "/tmp/title.tmd"

// a file with version 1 tickets is only used by titles that have no other ticket
#define TICKET_PATH              TICKET_ROOT "/%08x/%08x.tik"
#define TICKET_V1_PATH           TICKET_ROOT "/%08x/%08x.tv1"

// contents that more than one title can use. The names are numbers with 8 digits
#define SHARED_CONTENT_MAP       "/shared1/content.map"
#define SHARED_CONTENT_PATH      "/shared1/%.8s.app"
