// Shared by PCVR Viewer (the program that draws into the headset) and PCVR Control (the window).
// A small block of memory with a name: the viewer writes its state, the window writes commands. Nothing leaves this PC.
#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

#define PCVR_SHARED_NAME L"Local\\PALEHORSE_PCVR_Viewer_1"
#define PCVR_SHARED_MAGIC 0x31525643u // "PCVR1"

enum CvrState { PCVR_STARTING = 1, PCVR_WAITING = 2, PCVR_RUNNING = 3, PCVR_FAILED = 4, PCVR_CLOSED = 5 };
enum CvrTagState { PCVR_TAG_NONE = 0, PCVR_TAG_3D = 1, PCVR_TAG_MENU = 2 };
enum CvrCommand
{
	PCVR_CMD_CENTRE = 1,
	PCVR_CMD_STREAM = 2,     // pilot view window on / off
	PCVR_CMD_RELOAD = 4,     // read PCVR_Viewer.ini again
	PCVR_CMD_QUIT = 8,
	PCVR_CMD_TEST_ON = 16,   // built-in test picture
	PCVR_CMD_TEST_OFF = 32
};

struct CvrShared
{
	uint32_t magic;
	uint32_t size;
	volatile LONG command;     // CvrCommand bits, taken out by the viewer
	volatile LONG alive;       // GetTickCount of the viewer's last sign of life
	LONG pid;
	LONG state;                // CvrState
	LONG tag;                  // CvrTagState
	LONG streaming, testPicture, posePaused;
	LONG monitor, monitorW, monitorH, eyeW, eyeH;
	float refresh, headsetFps, pictureFps, delayMs;
	float outward, inward, height, ipdMm, panelTurn; // degrees and millimetres, 0 = not known yet
	char version[16];
	char runtime[128], headset[128], card[128];
	char message[256];         // last thing worth showing to the player
};

class CvrLink
{
public:
	CvrShared* d = nullptr;

	// create = the viewer's side
	bool Open(bool create)
	{
		if (d) return true;
		map = create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(CvrShared), PCVR_SHARED_NAME)
		             : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, PCVR_SHARED_NAME);
		if (!map) return false;
		existed = create && GetLastError() == ERROR_ALREADY_EXISTS;
		d = (CvrShared*)MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CvrShared));
		if (d && !create && (d->magic != PCVR_SHARED_MAGIC || d->size != sizeof(CvrShared))) Close();
		if (!d && map) { CloseHandle(map); map = nullptr; }
		return d != nullptr;
	}

	void Close()
	{
		if (d) UnmapViewOfFile(d);
		if (map) CloseHandle(map);
		d = nullptr; map = nullptr;
	}

	// A viewer that crashed leaves nothing behind once the window lets go; one that hangs stops moving "alive"
	bool Alive() const { return d && d->state != PCVR_CLOSED && d->state != PCVR_FAILED && GetTickCount() - (DWORD)d->alive < 5000; }
	bool existed = false;

private:
	HANDLE map = nullptr;
};
