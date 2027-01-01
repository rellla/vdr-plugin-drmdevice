/**
 * @file test_stubs.cpp
 * Stub implementations for unit testing
 *
 * This file provides stub implementations of external dependencies
 * that are needed for linking the unit tests but are not directly
 * tested. These include global variables and classes from VDR.
 */

// Global variable from VDR - stub for testing
int SysLogLevel = 3; // Default to INFO level for tests

#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <vdr/tools.h>

// the VDR classes aren't part of the documentation
/// @cond

// logging of VDR (used by cVector)
void syslog_with_tid([[maybe_unused]] int priority, [[maybe_unused]] const char *format, ...)
{
}

// cSafeFile from VDR (without the symlink resolution and the logging)
cSafeFile::cSafeFile(const char *FileName)
{
	f = nullptr;
	fileName = strdup(FileName);
	tempName = static_cast<char *>(malloc(strlen(FileName) + 5));
	strcat(strcpy(tempName, FileName), ".$$$");
}

cSafeFile::~cSafeFile()
{
	if (f)
		fclose(f);
	unlink(tempName);
	free(fileName);
	free(tempName);
}

bool cSafeFile::Open(void)
{
	if (!f)
		f = fopen(tempName, "w");
	return f != nullptr;
}

bool cSafeFile::Close(void)
{
	if (!f)
		return false;

	bool result = ferror(f) == 0;
	fflush(f);
	fsync(fileno(f));
	if (fclose(f) < 0)
		result = false;
	f = nullptr;

	return result && rename(tempName, fileName) == 0;
}

// cFileNameList from VDR (reading a folder isn't needed by the tests)
cStringList::~cStringList()
{
	Clear();
}

void cStringList::Clear(void)
{
	for (int i = 0; i < Size(); i++)
		free(At(i));
	cVector<char *>::Clear();
}

cFileNameList::cFileNameList(const char *Directory, bool DirsOnly)
{
	Load(Directory, DirsOnly);
}

bool cFileNameList::Load([[maybe_unused]] const char *Directory, [[maybe_unused]] bool DirsOnly)
{
	Clear();
	return false;
}

/// @endcond
