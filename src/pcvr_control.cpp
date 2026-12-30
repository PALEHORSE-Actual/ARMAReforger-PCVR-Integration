// =====================================================================================
// PCVR Control - PALEHORSE
//
// The window for PCVR Viewer and the VR mod: checks what is needed, starts everything, holds the settings.
// The headset picture itself is made by PCVR_Viewer.exe next to it, which runs as a separate program.
//
// It never touches the game's process or memory, sends nothing over the network, and changes a file or an OpenTrack
// setting only after asking. Windows' own choice of headset software is not changed.
// =====================================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <iphlpapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>
#include "pcvr_shared.h"
#include "pcvr_screen.h"

static const wchar_t* APP_TITLE = L"PCVR Control - PALEHORSE";
static const char* APP_VERSION = "0.7.1";
static const wchar_t* MOD_GUID = L"6A8D57771419BE60";
static const wchar_t* PROFILE_NAME = L"PALEHORSE VR.ini";
static const wchar_t* OT_KEY = L"Software\\opentrack-2.3\\OrganizationDefaults";

typedef std::vector<std::pair<std::string, std::string>> Values;

// -------------------------------------------------------------------------------------
// Text and files
// -------------------------------------------------------------------------------------
static std::wstring Widen(const std::string& s)
{
	if (s.empty()) return std::wstring();
	int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
	std::wstring w(n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
	return w;
}

static std::string Narrow(const std::wstring& w)
{
	if (w.empty()) return std::string();
	int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s(n, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
	return s;
}

static std::wstring Lower(std::wstring s) { for (auto& c : s) c = (wchar_t)towlower(c); return s; }
static bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static std::wstring Parent(const std::wstring& p) { size_t k = p.find_last_of(L"\\/"); return k == std::wstring::npos ? L"." : p.substr(0, k); }

static bool ReadAll(const std::wstring& path, std::string& out)
{
	HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (f == INVALID_HANDLE_VALUE) return false;
	LARGE_INTEGER size = {};
	GetFileSizeEx(f, &size);
	out.assign((size_t)std::min<LONGLONG>(size.QuadPart, 64 << 20), '\0');
	DWORD got = 0;
	BOOL ok = out.empty() || ReadFile(f, &out[0], (DWORD)out.size(), &got, nullptr);
	out.resize(got);
	CloseHandle(f);
	return ok != FALSE;
}

// Written to a second file first, so a power cut cannot leave half a settings file
static bool WriteAll(const std::wstring& path, const std::string& text)
{
	std::wstring tmp = path + L".new";
	HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f == INVALID_HANDLE_VALUE) return false;
	DWORD put = 0;
	BOOL ok = WriteFile(f, text.data(), (DWORD)text.size(), &put, nullptr) && put == text.size();
	CloseHandle(f);
	if (ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
	DeleteFileW(tmp.c_str());
	return false;
}

static std::string Trim(const std::string& s)
{
	size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
	return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// key=value files: the viewer's .ini, the VR mod's settings.cfg, headset.cfg and this program's own .ini
static Values ReadValues(const std::wstring& path)
{
	Values v;
	std::string text;
	if (!ReadAll(path, text)) return v;
	for (size_t at = 0; at < text.size();)
	{
		size_t end = text.find('\n', at);
		if (end == std::string::npos) end = text.size();
		std::string line = Trim(text.substr(at, end - at));
		at = end + 1;
		size_t eq = line.find('=');
		if (line.empty() || line[0] == '#' || line[0] == ';' || eq == std::string::npos) continue;
		v.push_back({Trim(line.substr(0, eq)), Trim(line.substr(eq + 1))});
	}
	return v;
}

static std::string Get(const Values& v, const char* key, const char* fallback = "")
{
	for (auto& p : v) if (p.first == key) return p.second;
	return fallback;
}
static double GetNum(const Values& v, const char* key, double fallback) { std::string s = Get(v, key); return s.empty() ? fallback : atof(s.c_str()); }

// Changes single lines and leaves everything else, comments included, as it was
static bool ChangeValues(const std::wstring& path, const Values& changes)
{
	std::string text;
	ReadAll(path, text);
	std::string nl = text.find("\r\n") != std::string::npos || text.empty() ? "\r\n" : "\n";
	for (auto& c : changes)
	{
		bool found = false;
		for (size_t at = 0; at < text.size() && !found;)
		{
			size_t end = text.find('\n', at);
			if (end == std::string::npos) end = text.size();
			size_t eq = text.find('=', at);
			if (eq < end && Trim(text.substr(at, eq - at)) == c.first)
			{
				size_t stop = end > at && text[end - 1] == '\r' ? end - 1 : end;
				text.replace(eq + 1, stop - eq - 1, c.second);
				found = true;
			}
			else at = end + 1;
		}
		if (!found)
		{
			if (!text.empty() && text.back() != '\n') text += nl;
			text += c.first + "=" + c.second + nl;
		}
	}
	return WriteAll(path, text);
}

static std::string RegText(HKEY root, const wchar_t* key, const wchar_t* name)
{
	const DWORD how = RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY;
	DWORD size = 0;
	if (RegGetValueW(root, key, name, how, nullptr, nullptr, &size) != ERROR_SUCCESS) return std::string();
	std::vector<wchar_t> buf(size / sizeof(wchar_t) + 2);
	size = (DWORD)(buf.size() * sizeof(wchar_t));
	if (RegGetValueW(root, key, name, how, nullptr, buf.data(), &size) != ERROR_SUCCESS) return std::string();
	return Narrow(buf.data());
}

static bool SetRegText(const wchar_t* key, const wchar_t* name, const std::wstring& value)
{
	return RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

static std::wstring KnownFolder(REFKNOWNFOLDERID id)
{
	PWSTR p = nullptr;
	std::wstring s;
	if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) s = p;
	if (p) CoTaskMemFree(p);
	return s;
}

static DWORD FindProcess(const wchar_t* exe)
{
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE) return 0;
	PROCESSENTRY32W e = {};
	e.dwSize = sizeof e;
	DWORD pid = 0;
	for (BOOL ok = Process32FirstW(snap, &e); ok && !pid; ok = Process32NextW(snap, &e))
		if (!_wcsicmp(e.szExeFile, exe)) pid = e.th32ProcessID;
	CloseHandle(snap);
	return pid;
}

// OpenTrack listens on this port only while it is tracking
static bool PortInUse(int port)
{
	DWORD size = 0;
	GetExtendedUdpTable(nullptr, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0);
	std::vector<char> buf(size + 4096);
	size = (DWORD)buf.size();
	if (GetExtendedUdpTable(buf.data(), &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) != NO_ERROR) return false;
	auto* t = (MIB_UDPTABLE_OWNER_PID*)buf.data();
	for (DWORD i = 0; i < t->dwNumEntries; ++i)
		if (ntohs((u_short)t->table[i].dwLocalPort) == port) return true;
	return false;
}

// -------------------------------------------------------------------------------------
// Where things are
// -------------------------------------------------------------------------------------
struct Places
{
	std::wstring dir, viewerExe, viewerIni, viewerLog, ownIni;
	std::wstring gameData;       // Documents\My Games\ArmaReforger
	std::wstring modDir;         // ...\profile\PalehorseVR
	std::wstring modCfg, headsetCfg;
	std::wstring gameExe, openTrackExe, openTrackDir;

	void Find(const Values& own, const Values& viewer)
	{
		wchar_t path[MAX_PATH * 2];
		GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
		dir = Parent(path);
		viewerExe = dir + L"\\PCVR_Viewer.exe"; viewerIni = dir + L"\\PCVR_Viewer.ini"; viewerLog = dir + L"\\PCVR_Viewer.log";
		ownIni = dir + L"\\PCVR_Control.ini";
		std::wstring docs = KnownFolder(FOLDERID_Documents);
		std::wstring profile = Widen(Get(viewer, "game_profile"));
		if (profile.empty()) profile = docs + L"\\My Games\\ArmaReforger\\profile";
		gameData = Parent(profile);
		modDir = profile + L"\\PalehorseVR";
		modCfg = modDir + L"\\settings.cfg"; headsetCfg = modDir + L"\\headset.cfg";
		openTrackDir = docs + L"\\opentrack-2.3";

		openTrackExe = Widen(Get(own, "opentrack_exe"));
		if (openTrackExe.empty())
			for (REFKNOWNFOLDERID id : {FOLDERID_ProgramFilesX86, FOLDERID_ProgramFiles})
			{
				std::wstring p = KnownFolder(id) + L"\\opentrack\\opentrack.exe";
				if (openTrackExe.empty() && Exists(p)) openTrackExe = p;
			}
		if (openTrackExe.empty())
		{
			// Installed somewhere else: OpenTrack's own entry in Windows' list of programs
			std::wstring p = Widen(RegText(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{63F53541-A29E-4B53-825A-9B6F876A2BD6}_is1", L"InstallLocation"));
			if (!p.empty() && Exists(p + L"opentrack.exe")) openTrackExe = p + L"opentrack.exe";
		}
		if (openTrackExe.empty())
			if (DWORD pid = FindProcess(L"opentrack.exe")) // unpacked into a folder of the player's own, but it is open
				if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
				{
					DWORD n = MAX_PATH * 2;
					if (QueryFullProcessImageNameW(h, 0, path, &n)) openTrackExe = path;
					CloseHandle(h);
				}

		gameExe = Widen(Get(own, "game_exe"));
		if (gameExe.empty()) gameExe = FindGame();
	}

private:
	static std::wstring FindGame()
	{
		std::wstring steam = Widen(RegText(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"));
		std::string text;
		if (steam.empty() || !ReadAll(steam + L"/steamapps/libraryfolders.vdf", text)) return L"";
		for (size_t at = 0; (at = text.find("\"path\"", at)) != std::string::npos;)
		{
			size_t a = text.find('"', at + 6), b = a == std::string::npos ? a : text.find('"', a + 1);
			if (b == std::string::npos) break;
			std::string p;
			for (size_t i = a + 1; i < b; ++i) { if (text[i] == '\\' && text[i + 1] == '\\') ++i; p += text[i]; }
			std::wstring exe = Widen(p) + L"\\steamapps\\common\\Arma Reforger\\ArmaReforgerSteam.exe";
			if (Exists(exe)) return exe;
			at = b;
		}
		return L"";
	}
};

// -------------------------------------------------------------------------------------
// The window
// -------------------------------------------------------------------------------------
enum
{
	ID_START = 100, ID_WITH_GAME, ID_WITH_OPENTRACK, ID_RUNTIME, ID_SCREEN_VR, ID_SCREEN_AFTER,
	ID_FIX = 120, // one per row of the checks
	ID_QUALITY = 140, ID_EDGES, ID_EDGE_SIZE, ID_HUD, ID_HUD_SIZE, ID_SCALE, ID_LIMIT,
	ID_SHARPEN = 160, ID_CONTRAST, ID_EYE_SIZE, ID_STREAM, ID_STREAM_WIDTH, ID_CALM,
	ID_CENTRE = 180, ID_TEST, ID_REPORT, ID_FOLDER,
	ID_TIMER = 1, ID_SAVE_TIMER = 2
};
enum Row { ROW_RUNTIME, ROW_HEADSET, ROW_OPENTRACK, ROW_MOD, ROW_WINDOW, ROW_MONITOR, ROWS };
enum Mark { MARK_NONE, MARK_OK, MARK_LOOK, MARK_BAD };
enum Fix { FIX_NONE, FIX_GET_OPENTRACK, FIX_SET_UP_OPENTRACK, FIX_OPEN_OPENTRACK, FIX_BORDERLESS };

struct Placed { HWND h; int x, y, w, hgt; bool big; };

static HWND g_wnd;
static HINSTANCE g_inst;
static std::vector<Placed> g_placed;
static HFONT g_font, g_bigFont;
static int g_dpi = 96;
static Places g_at;
static Values g_own, g_viewer, g_mod;
static CvrLink g_link;
static HWND g_title, g_status, g_start, g_withGame, g_withOpenTrack, g_runtime, g_modNote, g_streamButton, g_testButton;
static HWND g_markText[ROWS], g_rowText[ROWS], g_fixButton[ROWS];
static Mark g_mark[ROWS];
static Fix g_fix[ROWS];
static std::vector<HWND> g_modControls;
static std::vector<std::string> g_runtimes; // manifest paths, [0] = the one Windows is set to
static std::vector<std::string> g_runtimeNames;
static HANDLE g_viewerProcess;
static DWORD g_stopAt; // when STOP was pressed, 0 = it was not
static bool g_gameRunning, g_loading, g_modDirty, g_viewerDirty, g_backedUp;
static DWORD g_startGameAt; // START pressed: open the game as soon as the headset is there (0 = no)
static std::wstring g_lastError;

struct Slider { HWND bar, value; const wchar_t* unit; int id; };
static const int EYE_SIZE_AUTO = 39; // left end of the size slider: the viewer picks the size itself
static std::vector<Slider> g_sliders;
static std::vector<ScreenMode> g_screens; // what the game's monitor offers, in the order of the two lists

static int S(int v) { return MulDiv(v, g_dpi, 96); }

static HWND Make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id = 0, bool big = false)
{
	HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), g_wnd, (HMENU)(INT_PTR)id, g_inst, nullptr);
	g_placed.push_back({c, x, y, w, h, big});
	return c;
}
static HWND Label(const wchar_t* t, int x, int y, int w, int h = 18) { return Make(L"STATIC", t, SS_NOPREFIX, x, y, w, h); }
static HWND Button(const wchar_t* t, int x, int y, int w, int id, int h = 26) { return Make(L"BUTTON", t, BS_PUSHBUTTON | WS_TABSTOP, x, y, w, h, id); }
static HWND Check(const wchar_t* t, int x, int y, int w, int id) { return Make(L"BUTTON", t, BS_AUTOCHECKBOX | WS_TABSTOP, x, y, w, 20, id); }
static HWND Group(const wchar_t* t, int y, int h) { return Make(L"BUTTON", t, BS_GROUPBOX, 12, y, 596, h); }

static HWND Combo(int x, int y, int w, int id, std::initializer_list<const wchar_t*> items)
{
	HWND c = Make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, x, y, w, 260, id);
	for (auto* t : items) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)t);
	return c;
}

static HWND Slide(int x, int y, int w, int id, int lo, int hi, const wchar_t* unit)
{
	HWND c = Make(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, x, y - 4, w, 26, id);
	SendMessageW(c, TBM_SETRANGE, FALSE, MAKELPARAM(lo, hi));
	SendMessageW(c, TBM_SETPAGESIZE, 0, 5);
	g_sliders.push_back({c, Label(L"", x + w + 6, y, 52), unit, id});
	return c;
}

static HWND Item(int id) { return GetDlgItem(g_wnd, id); }
static bool Checked(int id) { return SendMessageW(Item(id), BM_GETCHECK, 0, 0) == BST_CHECKED; }
static void SetCheck(int id, bool on) { SendMessageW(Item(id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
static int Pos(int id) { return (int)SendMessageW(Item(id), TBM_GETPOS, 0, 0); }
static int Pick(int id) { return (int)SendMessageW(Item(id), CB_GETCURSEL, 0, 0); }

static void SetText(HWND h, const std::wstring& t)
{
	wchar_t old[1024];
	GetWindowTextW(h, old, 1024);
	if (t != old) SetWindowTextW(h, t.c_str());
}

static void ShowSliderValues()
{
	for (auto& s : g_sliders)
	{
		int at = (int)SendMessageW(s.bar, TBM_GETPOS, 0, 0);
		SetText(s.value, s.id == ID_EYE_SIZE && at <= EYE_SIZE_AUTO ? L"Auto" : std::to_wstring(at) + s.unit);
	}
}

static void SetSlider(int id, double v) { SendMessageW(Item(id), TBM_SETPOS, TRUE, (LPARAM)std::lround(v)); }

static bool Ask(const std::wstring& text) { return MessageBoxW(g_wnd, text.c_str(), APP_TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES; }
static void Tell(const std::wstring& text) { MessageBoxW(g_wnd, text.c_str(), APP_TITLE, MB_OK | MB_ICONINFORMATION); }

static void ApplyFonts()
{
	NONCLIENTMETRICSW m = {};
	m.cbSize = sizeof m;
	SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0);
	LOGFONTW f = m.lfMessageFont;
	f.lfHeight = -S(12);
	if (g_font) DeleteObject(g_font);
	if (g_bigFont) DeleteObject(g_bigFont);
	g_font = CreateFontIndirectW(&f);
	f.lfHeight = -S(18); f.lfWeight = FW_SEMIBOLD;
	g_bigFont = CreateFontIndirectW(&f);
	for (auto& p : g_placed)
	{
		SendMessageW(p.h, WM_SETFONT, (WPARAM)(p.big ? g_bigFont : g_font), TRUE);
		SetWindowPos(p.h, nullptr, S(p.x), S(p.y), S(p.w), S(p.hgt), SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

static std::string RuntimeName(const std::string& manifest)
{
	std::wstring l = Lower(Widen(manifest));
	if (l.find(L"pimax") != std::wstring::npos) return "Pimax";
	if (l.find(L"steamvr") != std::wstring::npos) return "SteamVR";
	if (l.find(L"oculus") != std::wstring::npos) return "Meta Quest Link";
	if (l.find(L"virtual desktop") != std::wstring::npos || l.find(L"virtualdesktop") != std::wstring::npos) return "Virtual Desktop";
	if (l.find(L"varjo") != std::wstring::npos) return "Varjo";
	if (l.find(L"mixedreality") != std::wstring::npos) return "Windows Mixed Reality";
	if (l.find(L"vive") != std::wstring::npos) return "Vive";
	std::string text;
	if (ReadAll(Widen(manifest), text))
	{
		size_t k = text.find("\"name\""), a = k == std::string::npos ? k : text.find('"', text.find(':', k));
		size_t b = a == std::string::npos ? a : text.find('"', a + 1);
		if (b != std::string::npos) return text.substr(a + 1, b - a - 1);
	}
	return Narrow(Widen(manifest).substr(Parent(Widen(manifest)).size() + 1));
}

static void ListRuntimes()
{
	const wchar_t* key = L"SOFTWARE\\Khronos\\OpenXR\\1";
	std::string active = RegText(HKEY_LOCAL_MACHINE, key, L"ActiveRuntime");
	g_runtimes.assign(1, active);
	g_runtimeNames.assign(1, active.empty() ? "none set" : RuntimeName(active));
	HKEY h;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1\\AvailableRuntimes", 0, KEY_READ | KEY_WOW64_64KEY, &h) == ERROR_SUCCESS)
	{
		for (DWORD i = 0;; ++i)
		{
			wchar_t name[2048];
			DWORD n = 2048, off = 0, size = sizeof off, type = 0;
			if (RegEnumValueW(h, i, name, &n, nullptr, &type, (BYTE*)&off, &size) != ERROR_SUCCESS) break;
			if (type == REG_DWORD && off != 0) continue;
			if (!Exists(name)) continue;
			g_runtimes.push_back(Narrow(name));
			g_runtimeNames.push_back(RuntimeName(Narrow(name)));
		}
		RegCloseKey(h);
	}
	SendMessageW(g_runtime, CB_RESETCONTENT, 0, 0);
	SendMessageW(g_runtime, CB_ADDSTRING, 0, (LPARAM)(L"As set in Windows (" + Widen(g_runtimeNames[0]) + L")").c_str());
	std::string chosen = Get(g_viewer, "runtime");
	int pick = 0;
	for (size_t i = 1; i < g_runtimes.size(); ++i)
	{
		SendMessageW(g_runtime, CB_ADDSTRING, 0, (LPARAM)Widen(g_runtimeNames[i]).c_str());
		if (!chosen.empty() && Lower(Widen(chosen)) == Lower(Widen(g_runtimes[i]))) pick = (int)i;
	}
	SendMessageW(g_runtime, CB_SETCURSEL, pick, 0);
}

static void Build()
{
	g_title = Make(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS, 16, 14, 400, 26, 0, true);
	g_status = Label(L"", 16, 44, 408, 36);
	g_start = Make(L"BUTTON", L"START", BS_DEFPUSHBUTTON | WS_TABSTOP, 440, 14, 168, 60, ID_START, true);
	g_withGame = Check(L"Open the game too", 16, 86, 180, ID_WITH_GAME);
	g_withOpenTrack = Check(L"Open OpenTrack too", 200, 86, 200, ID_WITH_OPENTRACK);

	Group(L"Checks", 112, 238);
	for (int i = 0; i < ROWS; ++i)
	{
		int y = 134 + i * 30;
		g_markText[i] = Make(L"STATIC", L"", SS_CENTER, 22, y + 3, 30, 18);
		g_rowText[i] = Make(L"STATIC", L"", SS_NOPREFIX, 58, y + 3, i == ROW_RUNTIME ? 118 : 420, i == ROW_MOD ? 18 : 18);
		if (i != ROW_RUNTIME) g_fixButton[i] = Button(L"", 488, y - 1, 108, ID_FIX + i, 25);
	}
	SetWindowTextW(g_rowText[ROW_RUNTIME], L"Headset software");
	g_runtime = Combo(180, 133, 416, ID_RUNTIME, {});
	Label(L"Monitor during VR", 58, 317, 118);
	Combo(180, 313, 172, ID_SCREEN_VR, {});
	Label(L"after VR", 366, 317, 54);
	Combo(424, 313, 172, ID_SCREEN_AFTER, {});

	Group(L"Picture in the game (VR mod)", 358, 190);
	g_modNote = Label(L"", 24, 380, 572);
	auto mod = [](HWND h) { g_modControls.push_back(h); return h; };
	Label(L"Quality", 24, 409, 130);
	mod(Combo(160, 405, 200, ID_QUALITY, {L"Performance", L"Balanced", L"Your own video settings"}));
	Label(L"Frame limit", 376, 409, 80);
	mod(Combo(460, 405, 136, ID_LIMIT, {L"Your own", L"30", L"36", L"40", L"45", L"60"}));
	mod(Check(L"Soft edges", 24, 437, 130, ID_EDGES));
	mod(Slide(154, 438, 380, ID_EDGE_SIZE, 5, 60, L" %"));
	mod(Check(L"HUD", 24, 465, 130, ID_HUD));
	mod(Slide(154, 466, 380, ID_HUD_SIZE, 50, 200, L" %"));
	Label(L"Render scale", 24, 494, 130);
	mod(Slide(154, 494, 380, ID_SCALE, 50, 150, L" %"));
	Label(L"Smaller soft edges cover more but look less sharp. A lower render scale is easier on the graphics card.", 24, 522, 572);

	Group(L"Picture in the headset, and stream", 556, 134);
	Label(L"Sharpening", 24, 580, 130);
	Slide(154, 580, 128, ID_SHARPEN, 0, 100, L" %");
	Label(L"Contrast", 344, 580, 60);
	Slide(406, 580, 128, ID_CONTRAST, 0, 100, L" %");
	Label(L"Size (next start)", 24, 608, 130);
	Slide(154, 608, 380, ID_EYE_SIZE, EYE_SIZE_AUTO, 120, L" %");
	g_streamButton = Button(L"Open stream view", 24, 634, 136, ID_STREAM);
	Combo(168, 635, 116, ID_STREAM_WIDTH, {L"1280 x 720", L"1600 x 900", L"1920 x 1080"});
	Label(L"Calm head movement", 300, 639, 136);
	Slide(436, 639, 98, ID_CALM, 0, 100, L" %");
	Label(L"In OBS or Discord: capture the window \"PCVR Pilot View\". Do not minimise it.", 24, 666, 572);

	Button(L"Centre view", 12, 700, 140, ID_CENTRE);
	g_testButton = Button(L"Test picture", 164, 700, 140, ID_TEST);
	Button(L"Save report", 316, 700, 140, ID_REPORT);
	Button(L"Open folder", 468, 700, 140, ID_FOLDER);
}

// -------------------------------------------------------------------------------------
// Settings <-> controls
// -------------------------------------------------------------------------------------
// The monitor the viewer reads: number "monitor" on the headset's graphics card, which is taken to be the largest one
static std::wstring GameMonitor()
{
	std::wstring name;
	SIZE_T most = 0;
	IDXGIFactory1* f = nullptr;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f))) return name;
	IDXGIAdapter1* a;
	for (UINT i = 0; f->EnumAdapters1(i, &a) == S_OK; ++i)
	{
		DXGI_ADAPTER_DESC1 d;
		IDXGIOutput* o;
		if (SUCCEEDED(a->GetDesc1(&d)) && SUCCEEDED(a->EnumOutputs((UINT)std::max(0, (int)GetNum(g_viewer, "monitor", 0)), &o)))
		{
			DXGI_OUTPUT_DESC od;
			if (SUCCEEDED(o->GetDesc(&od)) && (name.empty() || d.DedicatedVideoMemory > most)) { name = od.DeviceName; most = d.DedicatedVideoMemory; }
			o->Release();
		}
		a->Release();
	}
	f->Release();
	return name;
}

// Fills both lists with what the monitor offers. A choice it does not offer right now stays in the list, so it is not lost
static void ListScreens()
{
	g_screens.clear();
	for (const ScreenMode& m : ScreenSwitch::Offered(GameMonitor())) if (m.w >= 1280 && m.h >= 720) g_screens.push_back(m);
	const ScreenMode chosen[] = {ScreenMode::Parse(Get(g_viewer, "screen_vr")), ScreenMode::Parse(Get(g_viewer, "screen_after"))};
	for (const ScreenMode& m : chosen) if (m.Set() && std::find(g_screens.begin(), g_screens.end(), m) == g_screens.end()) g_screens.push_back(m);
	for (int i = 0; i < 2; ++i)
	{
		HWND c = Item(i ? ID_SCREEN_AFTER : ID_SCREEN_VR);
		SendMessageW(c, CB_RESETCONTENT, 0, 0);
		SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)(i ? L"What it was before" : L"Do not change"));
		for (const ScreenMode& m : g_screens) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)Widen(ScreenSwitch::Say(m)).c_str());
		size_t at = std::find(g_screens.begin(), g_screens.end(), chosen[i]) - g_screens.begin();
		SendMessageW(c, CB_SETCURSEL, at < g_screens.size() ? at + 1 : 0, 0);
	}
}

static ScreenMode PickedScreen(int id)
{
	int pick = Pick(id);
	return pick > 0 && pick <= (int)g_screens.size() ? g_screens[pick - 1] : ScreenMode();
}

static void LoadViewerControls()
{
	g_viewer = ReadValues(g_at.viewerIni);
	SetSlider(ID_SHARPEN, GetNum(g_viewer, "sharpen", 0.5) * 100);
	SetSlider(ID_CONTRAST, GetNum(g_viewer, "contrast", 0.4) * 100);
	double size = GetNum(g_viewer, "render_scale", 0);
	if (size <= 0 || (Get(g_viewer, "contrast").empty() && std::fabs(size - 0.7) < 0.001)) size = EYE_SIZE_AUTO * 0.01; // 0.70 was the old fixed size
	SetSlider(ID_EYE_SIZE, size * 100);
	SetSlider(ID_CALM, GetNum(g_viewer, "stream_smooth", 0.5) * 100);
	int w = (int)GetNum(g_viewer, "stream_width", 1280);
	SendMessageW(Item(ID_STREAM_WIDTH), CB_SETCURSEL, w >= 1800 ? 2 : w >= 1500 ? 1 : 0, 0);
	ListScreens();
}

static void LoadModControls()
{
	g_mod = ReadValues(g_at.modCfg);
	SendMessageW(Item(ID_QUALITY), CB_SETCURSEL, std::max(0, std::min(2, (int)GetNum(g_mod, "vr_quality", 1))), 0);
	SetCheck(ID_EDGES, GetNum(g_mod, "sharp_centre", 1) != 0);
	// The mod stores it as degrees on a headset that shows 116 and fits it to the real one
	SetSlider(ID_EDGE_SIZE, (1.0 - GetNum(g_mod, "centre_fov", 87) / 116.0) * 100.0);
	SetCheck(ID_HUD, GetNum(g_mod, "hud", 1) != 0);
	SetSlider(ID_HUD_SIZE, GetNum(g_mod, "hud_size", 100));
	SetSlider(ID_SCALE, GetNum(g_mod, "render_scale", 100));
	int limit = (int)GetNum(g_mod, "frame_limit", 0), pick = 0, n = 1;
	for (int v : {30, 36, 40, 45, 60}) { if (v == limit) pick = n; ++n; }
	HWND c = Item(ID_LIMIT);
	while (SendMessageW(c, CB_GETCOUNT, 0, 0) > 6) SendMessageW(c, CB_DELETESTRING, 6, 0);
	if (limit != 0 && pick == 0) pick = (int)SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)std::to_wstring(limit).c_str());
	SendMessageW(c, CB_SETCURSEL, pick, 0);
}

static std::string Num(double v, int digits)
{
	char b[32];
	snprintf(b, sizeof b, "%.*f", digits, v);
	return b;
}

static void SaveModControls()
{
	g_modDirty = false;
	if (g_gameRunning || !Exists(g_at.modCfg)) return;
	if (!g_backedUp)
	{
		CopyFileW(g_at.modCfg.c_str(), (g_at.modCfg + L".bak-pcvr-control").c_str(), FALSE);
		g_backedUp = true;
	}
	wchar_t limit[16] = L"";
	int pick = Pick(ID_LIMIT);
	if (pick > 0) SendMessageW(Item(ID_LIMIT), CB_GETLBTEXT, pick, (LPARAM)limit);
	Values v = {
		{"vr_quality", std::to_string(Pick(ID_QUALITY))}, {"sharp_centre", Checked(ID_EDGES) ? "1" : "0"},
		{"hud", Checked(ID_HUD) ? "1" : "0"}, {"hud_size", std::to_string(Pos(ID_HUD_SIZE))},
		{"render_scale", std::to_string(Pos(ID_SCALE))}, {"frame_limit", std::to_string(_wtoi(limit))}};
	// Only if the slider was moved: the stored angle is finer than whole percent
	double was = (1.0 - GetNum(g_mod, "centre_fov", 87) / 116.0) * 100.0;
	if (std::lround(was) != Pos(ID_EDGE_SIZE)) v.push_back({"centre_fov", Num(116.0 * (1.0 - Pos(ID_EDGE_SIZE) * 0.01), 1)});
	if (!ChangeValues(g_at.modCfg, v)) g_lastError = L"The VR mod's settings could not be saved.";
	g_mod = ReadValues(g_at.modCfg);
}

static void SaveViewerControls()
{
	g_viewerDirty = false;
	const int widths[] = {1280, 1600, 1920};
	int run = Pick(ID_RUNTIME);
	Values v = {
		{"sharpen", Num(Pos(ID_SHARPEN) * 0.01, 2)}, {"contrast", Num(Pos(ID_CONTRAST) * 0.01, 2)}, {"render_scale", Pos(ID_EYE_SIZE) <= EYE_SIZE_AUTO ? "0" : Num(Pos(ID_EYE_SIZE) * 0.01, 2)},
		{"stream_smooth", Num(Pos(ID_CALM) * 0.01, 2)}, {"stream_width", std::to_string(widths[std::max(0, Pick(ID_STREAM_WIDTH))])},
		{"runtime", run > 0 && run < (int)g_runtimes.size() ? g_runtimes[run] : ""},
		{"screen_vr", PickedScreen(ID_SCREEN_VR).Key()}, {"screen_after", PickedScreen(ID_SCREEN_AFTER).Key()}};
	if (!ChangeValues(g_at.viewerIni, v)) g_lastError = L"The viewer's settings could not be saved. Is the folder write-protected?";
	g_viewer = ReadValues(g_at.viewerIni);
	if (g_link.Alive()) InterlockedOr(&g_link.d->command, PCVR_CMD_RELOAD);
}

static void SaveOwn()
{
	ChangeValues(g_at.ownIni, {{"start_game", Checked(ID_WITH_GAME) ? "1" : "0"}, {"start_opentrack", Checked(ID_WITH_OPENTRACK) ? "1" : "0"}});
}

// -------------------------------------------------------------------------------------
// OpenTrack
// -------------------------------------------------------------------------------------
enum OpenTrackState { OT_MISSING, OT_WRONG_PROFILE, OT_CLOSED, OT_IDLE, OT_TRACKING };

// Does this profile take its input from the network, where the viewer sends the head movement?
static bool TakesOurInput(const std::wstring& profile)
{
	std::string text;
	return !profile.empty() && ReadAll(g_at.openTrackDir + L"\\" + profile, text) && text.find("tracker-dll=udp") != std::string::npos;
}

// OpenTrack's own list of games: <RS> program <US> profile, once for each game.
// Takes our game out of the list and says which profile it had
static std::wstring TakeGameOut(std::wstring& list)
{
	const wchar_t RS = 0x1e, US = 0x1f;
	std::wstring rest, profile;
	for (size_t at = 0; at < list.size();)
	{
		size_t end = list.find(RS, at);
		if (end == std::wstring::npos) end = list.size();
		std::wstring entry = list.substr(at, end - at);
		at = end + 1;
		size_t us = entry.find(US);
		if (Lower(entry.substr(0, us)) == L"armareforgersteam.exe") profile = us == std::wstring::npos ? L"" : entry.substr(us + 1);
		else if (!entry.empty()) rest += RS + entry;
	}
	list = rest;
	return profile;
}

static bool StartsWithGame()
{
	std::wstring list = Widen(RegText(HKEY_CURRENT_USER, OT_KEY, L"executable-list"));
	return RegText(HKEY_CURRENT_USER, OT_KEY, L"executable-detector-enabled") == "true" && TakesOurInput(TakeGameOut(list));
}

static std::wstring SelectedProfile()
{
	std::string name = RegText(HKEY_CURRENT_USER, OT_KEY, L"settings-filename");
	return name.empty() ? L"default.ini" : Widen(name);
}

static OpenTrackState LookAtOpenTrack()
{
	if (g_at.openTrackExe.empty()) return OT_MISSING;
	bool open = FindProcess(L"opentrack.exe") != 0;
	int port = (int)GetNum(g_viewer, "opentrack_port", 4242);
	if (open && PortInUse(port)) return OT_TRACKING;
	if (!StartsWithGame() && !TakesOurInput(SelectedProfile())) return OT_WRONG_PROFILE;
	return open ? OT_IDLE : OT_CLOSED;
}

static void OpenOpenTrack()
{
	if (!g_at.openTrackExe.empty() && !FindProcess(L"opentrack.exe"))
		ShellExecuteW(g_wnd, L"open", g_at.openTrackExe.c_str(), nullptr, Parent(g_at.openTrackExe).c_str(), SW_SHOWMINNOACTIVE);
}

// The game looks for head tracking only while it starts. OpenTrack writes down where to find it when it tracks for the
// first time, which can be too late for the first game. So the same entries are made here, unless there are any already.
static void LetTheGameFindOpenTrack()
{
	std::wstring dir = Parent(g_at.openTrackExe) + L"\\modules\\";
	if (!Exists(dir + L"NPClient64.dll")) return;
	for (auto& c : dir) if (c == L'\\') c = L'/';
	const wchar_t* keys[] = {L"Software\\NaturalPoint\\NATURALPOINT\\NPClient Location", L"Software\\Freetrack\\FreetrackClient"};
	for (const wchar_t* key : keys)
		if (RegText(HKEY_CURRENT_USER, key, L"Path").empty()) SetRegText(key, L"Path", dir);
}

// Also the exit codes for the installer
enum SetUpResult { SET_UP_OK, SET_UP_FAILED, SET_UP_OPENTRACK_OPEN, SET_UP_NO_OPENTRACK, SET_UP_OWN_PROFILE };

// The profile the player has chosen for our game, if it takes its input from something else, such as a webcam
static std::wstring OwnGameProfile()
{
	std::wstring list = Widen(RegText(HKEY_CURRENT_USER, OT_KEY, L"executable-list")), profile = TakeGameOut(list);
	return profile == PROFILE_NAME || TakesOurInput(profile) ? L"" : profile;
}

// replace = the player agreed that our game no longer uses the profile they chose for it
static SetUpResult DoSetUpOpenTrack(bool replace)
{
	if (g_at.openTrackExe.empty()) return SET_UP_NO_OPENTRACK;
	if (FindProcess(L"opentrack.exe")) return SET_UP_OPENTRACK_OPEN; // it would write its old settings back
	if (!replace && !OwnGameProfile().empty()) return SET_UP_OWN_PROFILE;
	// A profile that already takes its input from the network is kept: first the game's own, then the selected one
	std::wstring list = Widen(RegText(HKEY_CURRENT_USER, OT_KEY, L"executable-list")), profile = TakeGameOut(list);
	if (!TakesOurInput(profile)) profile = SelectedProfile();
	if (!TakesOurInput(profile)) profile = PROFILE_NAME;
	bool ours = profile == PROFILE_NAME;
	if (ours)
	{
		CreateDirectoryW(g_at.openTrackDir.c_str(), nullptr);
		std::wstring file = g_at.openTrackDir + L"\\" + PROFILE_NAME;
		if (!Exists(file) && !WriteAll(file, "[modules]\r\ntracker-dll=udp\r\nfilter-dll=\r\nprotocol-dll=freetrack\r\n\r\n"
			"[opentrack-ui]\r\ncenter-at-startup=false\r\nkeycode-center=\r\nkeycode-zero=\r\n")) return SET_UP_FAILED;
	}
	list += std::wstring(1, (wchar_t)0x1e) + L"ArmaReforgerSteam.exe" + std::wstring(1, (wchar_t)0x1f) + profile;
	if (!SetRegText(OT_KEY, L"executable-list", list) || !SetRegText(OT_KEY, L"executable-detector-enabled", L"true")) return SET_UP_FAILED;
	// OpenTrack changes to the game's profile by itself. The selected one is only set if OpenTrack was never used before
	if (RegText(HKEY_CURRENT_USER, OT_KEY, L"settings-filename").empty() && !Exists(g_at.openTrackDir + L"\\default.ini") &&
		!SetRegText(OT_KEY, L"settings-filename", profile)) return SET_UP_FAILED;
	LetTheGameFindOpenTrack();
	// Our profile passes the head angles on as they are, so the mod must not turn one round
	if (ours && !FindProcess(L"ArmaReforgerSteam.exe") && Exists(g_at.modCfg))
		ChangeValues(g_at.modCfg, {{"head_yaw_sign", "1"}, {"head_pitch_sign", "1"}, {"head_roll_sign", "1"}});
	return SET_UP_OK;
}

static void SetUpOpenTrack()
{
	if (FindProcess(L"opentrack.exe")) { Tell(L"Close OpenTrack first, then press Set up again."); return; }
	std::wstring own = OwnGameProfile(), text = L"This tells OpenTrack to take your head movement from the headset and to start tracking by itself when "
		L"Arma Reforger runs. If needed it adds a profile called \"PALEHORSE VR\".\n\n";
	if (!own.empty()) text += L"Arma Reforger uses your profile \"" + own + L"\" now and will use the other one instead. You can choose yours again in OpenTrack.\n\n";
	if (!Ask((text + L"Your own OpenTrack profiles are not changed. Go ahead?").c_str())) return;
	Tell(DoSetUpOpenTrack(true) == SET_UP_OK ? L"Done. OpenTrack now starts tracking when the game runs." : L"OpenTrack's settings could not be changed.");
}

// -------------------------------------------------------------------------------------
// The game's window mode
// -------------------------------------------------------------------------------------
static std::wstring EngineSettings()
{
	std::wstring base = Parent(g_at.modDir) + L"\\.save\\", best;
	FILETIME newest = {};
	WIN32_FIND_DATAW d;
	HANDLE h = FindFirstFileW((base + L"app1874880_user*").c_str(), &d);
	if (h == INVALID_HANDLE_VALUE) return best;
	do
	{
		std::wstring p = base + d.cFileName + L"\\settings\\ReforgerEngineSettings.conf";
		WIN32_FILE_ATTRIBUTE_DATA a;
		if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a) && CompareFileTime(&a.ftLastWriteTime, &newest) > 0) { newest = a.ftLastWriteTime; best = p; }
	} while (FindNextFileW(h, &d));
	FindClose(h);
	return best;
}

static bool WordAfter(const std::string& text, const char* key, size_t& from, size_t& to)
{
	size_t k = text.find(key);
	if (k == std::string::npos) return false;
	from = text.find_first_not_of(" \t", k + strlen(key));
	to = text.find_first_of(" \t\r\n", from);
	return from != std::string::npos && to != std::string::npos;
}

static std::string WindowMode()
{
	std::string text;
	size_t a, b;
	std::wstring p = EngineSettings();
	return !p.empty() && ReadAll(p, text) && WordAfter(text, "WindowMode ", a, b) ? text.substr(a, b - a) : std::string();
}

static void MakeBorderless()
{
	if (g_gameRunning) { Tell(L"Set Window mode to Borderless in the game's video settings, or close the game and press Fix again."); return; }
	std::wstring p = EngineSettings();
	std::string text;
	size_t a, b;
	if (p.empty() || !ReadAll(p, text) || !WordAfter(text, "WindowMode ", a, b)) return;
	if (!Ask(L"This changes the game's window mode to Borderless in its settings file. A copy of the old file is kept next to it.\n\nGo ahead?")) return;
	text.replace(a, b - a, "BORDERLESS");
	if (!CopyFileW(p.c_str(), (p + L".bak-pcvr-control").c_str(), FALSE) || !WriteAll(p, text)) Tell(L"The game's settings file could not be changed.");
}

// -------------------------------------------------------------------------------------
// Start and stop
// -------------------------------------------------------------------------------------
static bool ViewerRunning()
{
	if (g_link.Alive()) return true;
	return g_viewerProcess && WaitForSingleObject(g_viewerProcess, 0) == WAIT_TIMEOUT;
}

static const DWORD STOP_MS = 10000; // longer than the headset software ever takes to let go

// The viewer puts the monitor back before it ends. Windows tells every window about the new resolution and waits for the
// answers, so this one has to keep answering meanwhile. Clicks and the timer wait until afterwards.
// A viewer stuck in headset software that hangs is ended
static void WaitForViewer()
{
	if (!g_viewerProcess) return;
	for (ULONGLONG end = GetTickCount64() + STOP_MS, now; (now = GetTickCount64()) < end;)
	{
		if (MsgWaitForMultipleObjects(1, &g_viewerProcess, FALSE, (DWORD)(end - now), QS_SENDMESSAGE) == WAIT_OBJECT_0) return;
		MSG m;
		PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
	}
	TerminateProcess(g_viewerProcess, 1);
	WaitForSingleObject(g_viewerProcess, 2000);
}

// The same while this window stays open
static void EndStuckViewer()
{
	if (!ViewerRunning()) g_stopAt = 0;
	else if (g_stopAt && g_viewerProcess && GetTickCount() - g_stopAt > STOP_MS) TerminateProcess(g_viewerProcess, 1);
}

static bool StartViewer(const wchar_t* mode)
{
	g_lastError.clear();
	g_stopAt = 0;
	if (!Exists(g_at.viewerExe)) { g_lastError = L"PCVR_Viewer.exe is missing. It has to be in the same folder as this program."; return false; }
	if (g_viewerDirty) SaveViewerControls();
	if (g_viewerProcess) { CloseHandle(g_viewerProcess); g_viewerProcess = nullptr; }
	// Hold the shared memory from here on, or the reason is lost when the viewer gives up at once
	g_link.Close();
	if (g_link.Open(true)) { memset((void*)g_link.d, 0, sizeof *g_link.d); g_link.d->magic = PCVR_SHARED_MAGIC; g_link.d->size = sizeof *g_link.d; }
	std::wstring cmd = L"\"" + g_at.viewerExe + L"\" --window --mode " + mode;
	STARTUPINFOW si = {};
	si.cb = sizeof si;
	PROCESS_INFORMATION pi = {};
	if (!CreateProcessW(g_at.viewerExe.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, g_at.dir.c_str(), &si, &pi))
	{
		g_lastError = L"PCVR_Viewer.exe could not be started (Windows error " + std::to_wstring(GetLastError()) + L"). An antivirus program may have blocked it.";
		return false;
	}
	CloseHandle(pi.hThread);
	g_viewerProcess = pi.hProcess;
	return true;
}

// The viewer puts the monitor back itself. This is for one that crashed or was ended, now or before the PC was last used
static void MonitorBack()
{
	static bool tried;
	ScreenSwitch s(g_at.dir);
	if (!s.Pending()) { tried = false; return; }
	if (tried || FindProcess(L"PCVR_Viewer.exe")) return;
	tried = !s.Back("The viewer ended without doing it");
	if (tried) g_lastError = L"The monitor could not be set back. Do it in Windows: Settings > System > Display.";
}

static void OpenGame()
{
	if (FindProcess(L"ArmaReforgerSteam.exe")) return;
	std::wstring args = Widen(Get(g_own, "game_args"));
	if (args.empty()) { ShellExecuteW(g_wnd, L"open", L"steam://rungameid/1874880", nullptr, nullptr, SW_SHOWNORMAL); return; }
	if (g_at.gameExe.empty()) { g_lastError = L"Arma Reforger was not found. Start it yourself."; return; }
	std::wstring cmd = L"\"" + g_at.gameExe + L"\" " + args;
	STARTUPINFOW si = {};
	si.cb = sizeof si;
	PROCESS_INFORMATION pi = {};
	if (CreateProcessW(g_at.gameExe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, Parent(g_at.gameExe).c_str(), &si, &pi))
	{
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
	}
	else g_lastError = L"The game could not be started (Windows error " + std::to_wstring(GetLastError()) + L").";
}

static void Stop()
{
	g_startGameAt = 0;
	if (!g_stopAt) g_stopAt = GetTickCount() | 1;
	if (g_link.Alive()) InterlockedOr(&g_link.d->command, PCVR_CMD_QUIT);
	// Still waiting for headset software that does not answer: end our own viewer, nothing is lost
	else if (g_viewerProcess && WaitForSingleObject(g_viewerProcess, 0) == WAIT_TIMEOUT) TerminateProcess(g_viewerProcess, 1);
}

static void Start()
{
	if (g_modDirty) SaveModControls();
	SaveOwn();
	if (Checked(ID_WITH_OPENTRACK)) OpenOpenTrack();
	if (!StartViewer(L"sbs")) return;
	if (Checked(ID_WITH_GAME)) g_startGameAt = GetTickCount() | 1;
}

static void UseOpenTrack(const std::wstring& exe)
{
	g_at.openTrackExe = exe;
	if (!ChangeValues(g_at.ownIni, {{"opentrack_exe", Narrow(exe)}})) g_lastError = L"The place of OpenTrack could not be saved. Is the folder write-protected?";
}

// Not found: it may be in a folder of the player's own
static void GetOpenTrack()
{
	int answer = MessageBoxW(g_wnd, L"Do you already have OpenTrack on this PC?\n\nYes: show where opentrack.exe is.\nNo: open its download page.",
		L"PCVR Control", MB_YESNOCANCEL | MB_ICONQUESTION);
	if (answer == IDNO) ShellExecuteW(g_wnd, L"open", L"https://github.com/opentrack/opentrack/releases", nullptr, nullptr, SW_SHOWNORMAL);
	if (answer != IDYES) return;
	wchar_t file[MAX_PATH * 2] = L"";
	OPENFILENAMEW o = {};
	o.lStructSize = sizeof o;
	o.hwndOwner = g_wnd;
	o.lpstrFilter = L"opentrack.exe\0opentrack.exe\0";
	o.lpstrFile = file; o.nMaxFile = MAX_PATH * 2;
	o.lpstrTitle = L"Where is opentrack.exe?";
	o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
	if (GetOpenFileNameW(&o)) UseOpenTrack(file);
}

// -------------------------------------------------------------------------------------
// Report: everything needed to find a fault, nothing about the player or his servers
// -------------------------------------------------------------------------------------
static std::string Clean(std::string s)
{
	auto cut = [&](const std::wstring& what, const char* with) {
		std::string w = Narrow(what);
		if (w.size() < 3) return;
		std::string low = Narrow(Lower(Widen(s))), lw = Narrow(Lower(what));
		if (low.size() != s.size()) return;
		for (size_t at = 0; (at = low.find(lw, at)) != std::string::npos; at += strlen(with)) { s.replace(at, lw.size(), with); low.replace(at, lw.size(), with); }
	};
	std::wstring home = KnownFolder(FOLDERID_Profile);
	std::wstring slashed = home;
	for (auto& c : slashed) if (c == L'\\') c = L'/';
	cut(home, "<home>");
	cut(slashed, "<home>");
	cut(home.substr(Parent(home).size() + 1), "<user>");
	return s;
}

static std::vector<std::string> Lines(const std::string& text)
{
	std::vector<std::string> v;
	for (size_t at = 0; at < text.size();)
	{
		size_t end = text.find('\n', at);
		if (end == std::string::npos) end = text.size();
		v.push_back(Trim(text.substr(at, end - at)));
		at = end + 1;
	}
	return v;
}

static std::string Tail(const std::vector<std::string>& v, size_t n)
{
	std::string s;
	for (size_t i = v.size() > n ? v.size() - n : 0; i < v.size(); ++i) s += v[i] + "\r\n";
	return s;
}

static std::wstring NewestGameLog()
{
	std::wstring best;
	WIN32_FIND_DATAW d;
	HANDLE h = FindFirstFileW((g_at.gameData + L"\\logs\\logs_*").c_str(), &d);
	if (h == INVALID_HANDLE_VALUE) return best;
	do if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) best = std::max(best, std::wstring(d.cFileName)); while (FindNextFileW(h, &d));
	FindClose(h);
	return best.empty() ? best : g_at.gameData + L"\\logs\\" + best;
}

static void SaveReport()
{
	std::string out = "PCVR report\r\nPCVR Control " + std::string(APP_VERSION) + "\r\n", text;
	SYSTEMTIME t;
	GetLocalTime(&t);
	char line[512];
	snprintf(line, sizeof line, "%04d-%02d-%02d %02d:%02d\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
	out += line;
	out += "Windows build " + RegText(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber") + "\r\n\r\n[Checks]\r\n";
	const char* marks[] = {"--", "OK", "!!", "XX"};
	for (int i = 0; i < ROWS; ++i)
	{
		wchar_t w[512];
		GetWindowTextW(i == ROW_RUNTIME ? g_runtime : g_rowText[i], w, 512);
		out += std::string(marks[g_mark[i]]) + "  " + Narrow(w) + "\r\n";
	}
	wchar_t w[512];
	GetWindowTextW(g_status, w, 512);
	out += "Status: " + Narrow(w) + "\r\n\r\n[Headset software found]\r\n";
	for (size_t i = 0; i < g_runtimes.size(); ++i) out += (i == 0 ? "active: " : "") + g_runtimeNames[i] + "  " + g_runtimes[i] + "\r\n";

	out += "\r\n[Graphics cards and monitors]\r\n";
	IDXGIFactory1* f = nullptr;
	if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)))
	{
		IDXGIAdapter1* a;
		for (UINT i = 0; f->EnumAdapters1(i, &a) == S_OK; ++i)
		{
			DXGI_ADAPTER_DESC1 d;
			a->GetDesc1(&d);
			LARGE_INTEGER ver = {};
			a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &ver);
			snprintf(line, sizeof line, "%s, %llu MB, driver %u.%u.%u.%u\r\n", Narrow(d.Description).c_str(), (unsigned long long)(d.DedicatedVideoMemory >> 20),
				HIWORD(ver.HighPart), LOWORD(ver.HighPart), HIWORD(ver.LowPart), LOWORD(ver.LowPart));
			out += line;
			IDXGIOutput* o;
			for (UINT k = 0; a->EnumOutputs(k, &o) == S_OK; ++k)
			{
				DXGI_OUTPUT_DESC od;
				o->GetDesc(&od);
				snprintf(line, sizeof line, "  monitor %u: %ld x %ld\r\n", k, od.DesktopCoordinates.right - od.DesktopCoordinates.left, od.DesktopCoordinates.bottom - od.DesktopCoordinates.top);
				out += line;
				o->Release();
			}
			a->Release();
		}
		f->Release();
	}

	auto add = [&](const char* title, const std::wstring& path) {
		out += std::string("\r\n[") + title + "]\r\n";
		if (!ReadAll(path, text)) { out += "(not found)\r\n"; return; }
		for (auto& l : Lines(text)) if (!l.empty() && l[0] != '#' && l.rfind("enabled_server", 0) != 0) out += l + "\r\n";
	};
	add("headset.cfg", g_at.headsetCfg);
	add("VR mod settings.cfg", g_at.modCfg);
	add("PCVR_Viewer.ini", g_at.viewerIni);
	add("PCVR_Control.ini", g_at.ownIni);
	out += "\r\n[Monitor log, end]\r\n" + (ReadAll(g_at.dir + L"\\PCVR_Screen.log", text) ? Tail(Lines(text), 40) : "(not found)\r\n");

	out += "\r\n[Viewer log, start and end]\r\n";
	if (ReadAll(g_at.viewerLog, text))
	{
		auto v = Lines(text);
		for (size_t i = 0; i < v.size() && i < 60; ++i) out += v[i] + "\r\n";
		out += "...\r\n" + Tail(v, 200);
	}

	// From the game's log only the VR mod's own lines and script errors: the rest can hold player names and server addresses
	std::wstring log = NewestGameLog();
	out += "\r\n[Game log: VR mod and script errors]\r\n";
	if (!log.empty() && ReadAll(log + L"\\console.log", text))
	{
		std::vector<std::string> keep, errors;
		for (auto& l : Lines(text))
		{
			if (l.find("[PCVR]") != std::string::npos) { if (l.find("server key") == std::string::npos) keep.push_back(l); }
			else if (l.find("SCRIPT") != std::string::npos && l.find("(E)") != std::string::npos && errors.size() < 40) errors.push_back(l);
		}
		out += Tail(errors, 40) + Tail(keep, 200);
	}
	out += "\r\n[Crash]\r\n";
	if (!log.empty() && ReadAll(log + L"\\crash.log", text))
	{
		for (auto& l : Lines(text)) if (l.find("Reason") != std::string::npos || l.find("addr:") != std::string::npos) out += l + "\r\n";
	}
	else out += "none in the last game\r\n";

	std::wstring dir = g_at.dir + L"\\Reports";
	CreateDirectoryW(dir.c_str(), nullptr);
	wchar_t name[128];
	swprintf(name, 128, L"\\PCVR report %04d-%02d-%02d %02d%02d%02d.txt", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
	if (!WriteAll(dir + name, Clean(out))) { Tell(L"The report could not be written to " + dir); return; }
	std::wstring arg = L"/select,\"" + dir + name + L"\"";
	ShellExecuteW(g_wnd, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
}

// -------------------------------------------------------------------------------------
// Once per second
// -------------------------------------------------------------------------------------
static void SetRow(Row r, Mark m, const std::wstring& text, Fix fix = FIX_NONE, const wchar_t* button = L"")
{
	const wchar_t* marks[] = {L"\u2013", L"OK", L"!", L"X"};
	if (g_mark[r] != m) { g_mark[r] = m; InvalidateRect(g_markText[r], nullptr, TRUE); }
	SetText(g_markText[r], marks[m]);
	if (r != ROW_RUNTIME) SetText(g_rowText[r], text);
	g_fix[r] = fix;
	if (g_fixButton[r])
	{
		if (fix != FIX_NONE) SetText(g_fixButton[r], button);
		ShowWindow(g_fixButton[r], fix != FIX_NONE ? SW_SHOW : SW_HIDE);
	}
}

static std::wstring FindMod()
{
	std::wstring args = Widen(Get(g_own, "game_args"));
	if (args.find(MOD_GUID) != std::wstring::npos) return L"VR mod: from the folder given in PCVR_Control.ini";
	WIN32_FIND_DATAW d;
	HANDLE h = FindFirstFileW((g_at.gameData + L"\\addons\\*_" + MOD_GUID).c_str(), &d);
	if (h == INVALID_HANDLE_VALUE) return L"";
	FindClose(h);
	return L"VR mod: installed. It also has to be on the server you join";
}

static void Refresh()
{
	bool was = g_gameRunning;
	g_gameRunning = FindProcess(L"ArmaReforgerSteam.exe") != 0;
	if (!g_link.d) g_link.Open(false);
	bool alive = g_link.Alive(), running = ViewerRunning();
	const CvrShared* d = g_link.d;
	EndStuckViewer();
	MonitorBack();
	if (was && !g_gameRunning) { g_loading = true; LoadModControls(); g_loading = false; ShowSliderValues(); }

	// Headline
	std::wstring name = d && d->headset[0] ? Widen(d->headset) : Widen(Get(ReadValues(g_at.headsetCfg), "headset"));
	SetText(g_title, name.empty() ? L"No headset seen yet" : name);
	std::wstring status;
	wchar_t b[512];
	if (alive && d->state == PCVR_RUNNING)
	{
		if (d->testPicture) swprintf(b, 512, L"Test picture. Headset %.0f fps.", d->headsetFps);
		else swprintf(b, 512, L"Headset %.0f fps, game %.0f pictures per second. %ls", d->headsetFps, d->pictureFps,
			d->tag == PCVR_TAG_3D ? L"3D is on." : d->tag == PCVR_TAG_MENU ? L"Flat screen: a menu is open or 3D is off (F6)." : L"Waiting for the VR mod's picture.");
		status = b;
		if (d->headsetFps > 0 && d->headsetFps < 20) status += L" The headset looks asleep: pick it up.";
	}
	else if (alive || running) status = L"Starting. If the headset's own software opens, wait for it.";
	else if (d && d->state == PCVR_FAILED && d->message[0]) status = Widen(d->message);
	else status = g_gameRunning ? L"The game is running. Press START for the headset picture." : L"Ready. Put the headset next to you and press START.";
	static std::string lastMessage;
	static DWORD messageAt;
	std::string message = alive ? d->message : "";
	if (message != lastMessage) { lastMessage = message; messageAt = GetTickCount(); }
	if (!message.empty() && GetTickCount() - messageAt < 10000) status = Widen(message);
	if (!g_lastError.empty()) status = g_lastError;
	SetText(g_status, status);
	SetText(g_start, running ? L"STOP" : L"START");
	SetText(g_streamButton, alive && d->streaming ? L"Close stream view" : L"Open stream view");
	EnableWindow(g_streamButton, alive);
	EnableWindow(Item(ID_CENTRE), alive);
	SetText(g_testButton, alive && d->testPicture ? L"Back to the game" : L"Test picture");
	EnableWindow(g_runtime, !running);
	for (int id : {ID_SCREEN_VR, ID_SCREEN_AFTER}) if ((IsWindowEnabled(Item(id)) != 0) == running) EnableWindow(Item(id), !running);

	// The game follows once the headset is there
	if (g_startGameAt)
	{
		if (alive && (d->state == PCVR_WAITING || d->state == PCVR_RUNNING)) { g_startGameAt = 0; OpenGame(); }
		else if (!running) g_startGameAt = 0;
	}

	// Checks
	int run = Pick(ID_RUNTIME);
	SetRow(ROW_RUNTIME, run > 0 || !g_runtimes[0].empty() ? MARK_OK : MARK_BAD, L"");
	Values h = ReadValues(g_at.headsetCfg);
	if (alive && d->outward > 0)
		swprintf(b, 512, L"Headset: %.0f\u00B0 wide, %.0f\u00B0 high, eyes %.1f mm, %.0f Hz", d->outward * 2, d->height * 2, d->ipdMm, d->refresh);
	else if (!h.empty())
		swprintf(b, 512, L"Headset: %.0f\u00B0 wide, %.0f\u00B0 high (measured last time)", GetNum(h, "outward", 0) * 2, GetNum(h, "height", 0) * 2);
	else swprintf(b, 512, L"Headset: measured when you press START");
	SetRow(ROW_HEADSET, d && d->state == PCVR_FAILED && !running ? MARK_BAD : (alive && d->outward > 0) || !h.empty() ? MARK_OK : MARK_NONE, b);

	switch (LookAtOpenTrack())
	{
	case OT_MISSING: SetRow(ROW_OPENTRACK, MARK_BAD, L"OpenTrack is not installed. It passes your head movement to the game", FIX_GET_OPENTRACK, L"Get it"); break;
	case OT_WRONG_PROFILE: SetRow(ROW_OPENTRACK, MARK_LOOK, L"OpenTrack is not set up for this yet", FIX_SET_UP_OPENTRACK, L"Set up"); break;
	case OT_CLOSED: SetRow(ROW_OPENTRACK, Checked(ID_WITH_OPENTRACK) ? MARK_OK : MARK_LOOK, Checked(ID_WITH_OPENTRACK) ? L"OpenTrack: START opens it" : L"OpenTrack is closed", FIX_OPEN_OPENTRACK, L"Open"); break;
	case OT_IDLE:
		if (StartsWithGame() && !g_gameRunning) SetRow(ROW_OPENTRACK, MARK_OK, L"OpenTrack is open. Tracking starts with the game");
		else SetRow(ROW_OPENTRACK, MARK_LOOK, L"OpenTrack is open but not tracking: press Start in it");
		break;
	case OT_TRACKING: SetRow(ROW_OPENTRACK, MARK_OK, L"OpenTrack is tracking"); break;
	}

	std::wstring mod = FindMod();
	if (alive && d->tag != PCVR_TAG_NONE) SetRow(ROW_MOD, MARK_OK, L"VR mod: its picture is being read");
	else SetRow(ROW_MOD, mod.empty() ? MARK_LOOK : MARK_OK, mod.empty() ? L"VR mod: not found in the game's addons folder" : mod);

	std::string mode = WindowMode();
	if (mode.empty()) SetRow(ROW_WINDOW, MARK_NONE, L"Game window: not known yet, start the game once");
	else if (mode == "BORDERLESS") SetRow(ROW_WINDOW, MARK_OK, L"Game window: borderless");
	else SetRow(ROW_WINDOW, MARK_LOOK, L"Game window: " + Lower(Widen(mode)) + L". It has to be borderless", FIX_BORDERLESS, L"Fix");

	DEVMODEW dm = {};
	dm.dmSize = sizeof dm;
	EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm);
	int mw = alive && d->monitorW ? d->monitorW : (int)dm.dmPelsWidth, mh = alive && d->monitorH ? d->monitorH : (int)dm.dmPelsHeight;
	ScreenMode vr = PickedScreen(ID_SCREEN_VR);
	if (!running && vr.Set() && (vr.w != dm.dmPelsWidth || vr.h != dm.dmPelsHeight))
		swprintf(b, 512, L"Monitor: %d x %d. START switches it to %lu x %lu", mw, mh, vr.w, vr.h);
	else swprintf(b, 512, L"Monitor: %d x %d. %ls", mw, mh, mh >= 2160 ? L"Good" : mh >= 1440 ? L"Works. 3840 x 2160 is sharper" : L"Works, but the picture is coarse");
	SetRow(ROW_MONITOR, mh >= 1440 ? MARK_OK : MARK_LOOK, b);

	// The mod writes the same file while the game runs
	bool can = !g_gameRunning && !g_mod.empty();
	SetText(g_modNote, g_gameRunning ? L"The game is running: change these there, under Settings > VR." :
		g_mod.empty() ? L"These appear after the VR mod has run once." : L"Saved at once, used the next time the game starts.");
	for (HWND c : g_modControls)
	{
		// Each one only once, switching it off and on again would make it flicker
		bool on = can;
		if (c == Item(ID_EDGE_SIZE)) on = can && Checked(ID_EDGES);
		if (c == Item(ID_HUD_SIZE)) on = can && Checked(ID_HUD);
		if ((IsWindowEnabled(c) != 0) != on) EnableWindow(c, on);
	}
	if (!g_gameRunning && g_mod.empty() && Exists(g_at.modCfg)) { g_loading = true; LoadModControls(); g_loading = false; ShowSliderValues(); }

	// Let go of a finished viewer's memory, after its last message has been read
	if (d && !alive && !running && d->state == PCVR_CLOSED) g_link.Close();
}

static void Changed(int id)
{
	if (g_loading) return;
	bool mod = id >= ID_QUALITY && id <= ID_LIMIT, viewer = id == ID_RUNTIME || id == ID_SCREEN_VR || id == ID_SCREEN_AFTER || (id >= ID_SHARPEN && id <= ID_CALM && id != ID_STREAM);
	g_modDirty |= mod;
	g_viewerDirty |= viewer;
	ShowSliderValues();
	if (mod || viewer) SetTimer(g_wnd, ID_SAVE_TIMER, 400, nullptr); // a slider being dragged is written once, at the end
}

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
	switch (m)
	{
	case WM_TIMER:
		if (w == ID_SAVE_TIMER)
		{
			KillTimer(h, ID_SAVE_TIMER);
			if (g_modDirty) SaveModControls();
			if (g_viewerDirty) SaveViewerControls();
		}
		Refresh();
		return 0;

	case WM_HSCROLL:
		if (l) Changed(GetDlgCtrlID((HWND)l));
		return 0;

	case WM_COMMAND:
	{
		int id = LOWORD(w), code = HIWORD(w);
		if (code == CBN_SELCHANGE) { Changed(id); return 0; }
		if (code != BN_CLICKED) return 0;
		if (id >= ID_FIX && id < ID_FIX + ROWS)
		{
			switch (g_fix[id - ID_FIX])
			{
			case FIX_GET_OPENTRACK: GetOpenTrack(); break;
			case FIX_SET_UP_OPENTRACK: SetUpOpenTrack(); break;
			case FIX_OPEN_OPENTRACK: OpenOpenTrack(); break;
			case FIX_BORDERLESS: MakeBorderless(); break;
			default: break;
			}
		}
		else switch (id)
		{
		case ID_START: if (ViewerRunning()) Stop(); else Start(); break;
		case ID_WITH_GAME: case ID_WITH_OPENTRACK: SaveOwn(); break;
		case ID_EDGES: case ID_HUD: Changed(id); break;
		case ID_STREAM: if (g_link.Alive()) InterlockedOr(&g_link.d->command, PCVR_CMD_STREAM); break;
		case ID_CENTRE: if (g_link.Alive()) InterlockedOr(&g_link.d->command, PCVR_CMD_CENTRE); break;
		case ID_TEST:
			if (g_link.Alive()) InterlockedOr(&g_link.d->command, g_link.d->testPicture ? PCVR_CMD_TEST_OFF : PCVR_CMD_TEST_ON);
			else if (!ViewerRunning()) StartViewer(L"test");
			break;
		case ID_REPORT: SaveReport(); break;
		case ID_FOLDER: ShellExecuteW(h, L"open", g_at.dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
		}
		Refresh();
		return 0;
	}

	case WM_CTLCOLORSTATIC:
	{
		LRESULT r = DefWindowProcW(h, m, w, l);
		for (int i = 0; i < ROWS; ++i)
			if ((HWND)l == g_markText[i])
				SetTextColor((HDC)w, g_mark[i] == MARK_OK ? RGB(16, 124, 16) : g_mark[i] == MARK_NONE ? RGB(110, 110, 110) : g_mark[i] == MARK_LOOK ? RGB(176, 92, 0) : RGB(196, 30, 30));
		return r;
	}

	case WM_DPICHANGED:
	{
		g_dpi = HIWORD(w);
		const RECT* r = (const RECT*)l;
		SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
		ApplyFonts();
		return 0;
	}

	case WM_CLOSE:
		if (ViewerRunning())
		{
			if (!Ask(L"The headset picture stops when this window closes. The game keeps running.\n\nClose?")) return 0;
			Stop();
			WaitForViewer();
		}
		MonitorBack();
		if (g_modDirty) SaveModControls();
		if (g_viewerDirty) SaveViewerControls();
		DestroyWindow(h);
		return 0;

	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR args, int)
{
	g_inst = inst;
	// For the installer: no window, no questions, the result is the exit code
	const wchar_t* at = args ? wcsstr(args, L"--opentrack=") : nullptr;
	bool setUp = args && wcsstr(args, L"--set-up-opentrack");
	if (at || setUp)
	{
		g_at.Find(Values(), Values());
		if (at) // "--opentrack=C:\\folder\\opentrack.exe": the player's own copy
		{
			std::wstring exe = at + 12;
			UseOpenTrack(exe.substr(0, exe.find(L'"')));
			if (!setUp) return g_lastError.empty() ? 0 : 1;
		}
		g_own = ReadValues(g_at.ownIni);
		g_viewer = ReadValues(g_at.viewerIni);
		g_at.Find(g_own, g_viewer);
		return DoSetUpOpenTrack(wcsstr(args, L"--replace") != nullptr);
	}
	HANDLE once = CreateMutexW(nullptr, FALSE, L"Local\\PALEHORSE_PCVR_Control");
	if (once && GetLastError() == ERROR_ALREADY_EXISTS)
	{
		HWND other = FindWindowW(L"PCVR_Control", nullptr);
		if (other) { ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
		return 0;
	}
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
	InitCommonControlsEx(&ic);

	WNDCLASSEXW c = {};
	c.cbSize = sizeof c;
	c.lpfnWndProc = Proc; c.hInstance = inst; c.lpszClassName = L"PCVR_Control";
	c.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
	c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
	c.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
	RegisterClassExW(&c);

	const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
	g_wnd = CreateWindowExW(WS_EX_CONTROLPARENT, L"PCVR_Control", APP_TITLE, style, CW_USEDEFAULT, CW_USEDEFAULT, 640, 760, nullptr, nullptr, inst, nullptr);
	if (!g_wnd) return 1;
	typedef UINT(WINAPI * PFN_Dpi)(HWND);
	auto dpiOf = (PFN_Dpi)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
	if (dpiOf) g_dpi = (int)dpiOf(g_wnd);
	if (g_dpi < 72) g_dpi = 96;

	g_loading = true;
	g_at.Find(Values(), Values());
	g_own = ReadValues(g_at.ownIni);
	g_viewer = ReadValues(g_at.viewerIni);
	g_at.Find(g_own, g_viewer);
	Build();
	ApplyFonts();
	SetCheck(ID_WITH_GAME, Get(g_own, "start_game", "1") != "0");
	SetCheck(ID_WITH_OPENTRACK, Get(g_own, "start_opentrack", "1") != "0");
	ListRuntimes();
	LoadViewerControls();
	LoadModControls();
	ShowSliderValues();
	g_loading = false;

	RECT r = {0, 0, S(620), S(738)};
	AdjustWindowRect(&r, style, FALSE);
	SetWindowPos(g_wnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
	Refresh();
	ShowWindow(g_wnd, SW_SHOWNORMAL);
	SetTimer(g_wnd, ID_TIMER, 1000, nullptr);

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0)
	{
		if (IsDialogMessageW(g_wnd, &msg)) continue;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return 0;
}
