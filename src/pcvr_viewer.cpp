// =====================================================================================
// PCVR Viewer - PALEHORSE
//
// Shows the Arma Reforger screen in any headset with OpenXR on Windows (Pimax, SteamVR, Meta, Virtual Desktop, Varjo ...) and
// sends head pose to OpenTrack's "UDP over network" input. OpenTrack then feeds the game
// through its TrackIR (freetrack 2.0 Enhanced) output.
//
// Nothing here touches the game process. The picture is read with the Windows Desktop
// Duplication API (the same method as OBS "Display Capture"), and the pose goes out as a
// 48-byte UDP packet to 127.0.0.1:4242.
//
// Modes
//   test : built-in side-by-side test image (L in the left eye only, R in the right eye only, depth markers)
//   flat : the whole monitor as one head-locked flat screen. No mod needed.
//   sbs  : the monitor split in half, left half to the left eye, right half to the right eye
//          (needs the VR mod drawing the two eye views)
//
// Each eye's picture is drawn by the viewer itself into that eye's own image and submitted as an
// OpenXR projection layer. Quad layers limited to one eye (eyeVisibility) are not used: on Pimax
// OpenXR 0.1.0 with an 8K X both eyes showed the right-eye quad.
// =====================================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <shellapi.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <shlobj.h>
#include "pcvr_shared.h"
#include "pcvr_screen.h"

static const char* PCVR_VERSION = "0.7.4";

// -------------------------------------------------------------------------------------
// Logging
// -------------------------------------------------------------------------------------
static FILE* g_log = nullptr;
static CvrLink g_link; // state for the window (PCVR Control), if it is open

static void SetText(char* to, size_t size, const char* text)
{
	strncpy(to, text, size - 1);
	to[size - 1] = 0;
}

static void Log(const char* fmt, ...)
{
	char buf[2048];
	va_list a;
	va_start(a, fmt);
	vsnprintf(buf, sizeof buf, fmt, a);
	va_end(a);
	printf("%s\n", buf);
	fflush(stdout);
	if (g_link.d && (!strncmp(buf, "ERROR", 5) || !strncmp(buf, "PLEASE", 6)))
		SetText(g_link.d->message, sizeof g_link.d->message, buf + (buf[0] == 'E' ? 7 : 8));
	if (g_log)
	{
		SYSTEMTIME t;
		GetLocalTime(&t);
		fprintf(g_log, "%02d:%02d:%02d.%03d  %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, buf);
		fflush(g_log);
	}
}

template <class T> static void SafeRelease(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

static std::wstring Widen(const std::string& s)
{
	if (s.empty())
		return std::wstring();
	int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
	std::wstring w(n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
	return w;
}

static std::string Narrow(const std::wstring& w)
{
	if (w.empty())
		return std::string();
	int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s(n, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
	return s;
}

static std::wstring ExeDir()
{
	wchar_t path[MAX_PATH * 2];
	DWORD n = GetModuleFileNameW(nullptr, path, (DWORD)(sizeof path / sizeof path[0]));
	std::wstring p(path, n);
	size_t slash = p.find_last_of(L"\\/");
	return slash == std::wstring::npos ? L"." : p.substr(0, slash);
}

// -------------------------------------------------------------------------------------
// Config (PCVR_Viewer.ini next to the exe)
// -------------------------------------------------------------------------------------
enum Mode { MODE_TEST = 0, MODE_FLAT = 1, MODE_SBS = 2 };
static const char* ModeName(int m) { return m == MODE_TEST ? "test" : (m == MODE_SBS ? "sbs" : "flat"); }

struct Config
{
	int mode = MODE_FLAT;
	int monitor = 0;
	int crop_x = 0, crop_y = 0, crop_w = 0, crop_h = 0;
	int sbs_half = 0;          // 0 = full SBS (each half keeps its own shape, the VR mod's layout), 1 = half SBS (each half stretched to full width)
	int swap_eyes = 0;
	float vfov_deg = 74.0f;    // vertical angle the picture covers in the headset
	float distance_m = 3.0f;   // distance of the virtual screen
	int send_pose = 1;
	std::string opentrack_host = "127.0.0.1";
	int opentrack_port = 4242;
	float translation_scale = 40.0f; // OpenTrack units per metre. The game reads up to 20 units, so 40 = half a metre each way
	int use_khronos_loader = 0;
	float render_scale = 0;    // eye image size as a fraction of the headset's recommended size, 0 = as sharp as the game's picture
	int layer_space = 0;       // 0 = local (runtime corrects for late head movement), 1 = view (locked to the head)
	int steady = 1;            // hold the world still between game pictures (needs the VR mod's frame tag)
	float sharpen = 0.5f;      // 0 = off, 1 = strongest
	int controllers = 1;       // pass the hand controllers on to the VR mod
	float contrast = 0.4f;     // lifts things out of haze and flat light, 0 = off, 1 = strongest
	float menu_vfov = 60.0f;   // vertical angle of the flat screen shown while the mod is in a menu
	int stream = 0;            // 1 = open the pilot view window (a normal flat picture for OBS) at start
	int stream_width = 1280;   // its size when it opens, always 16:9
	float stream_hfov = 85.0f; // its horizontal angle
	float stream_smooth = 0.5f; // calms down head movement in it, 0 = off, 1 = most
	int stream_level = 1;      // 1 = leave out head tilt
	std::string runtime;       // OpenXR runtime manifest (.json) to use, empty = the one Windows is set to
	std::string game_profile;  // the game's profile folder, empty = Documents\My Games\ArmaReforger\profile
	std::string screen_vr;     // the monitor's resolution while the viewer runs, such as 3840x2160@180, empty = do not change it
	std::string screen_after;  // and afterwards, empty = what it was before
};

static std::string Trim(const std::string& s)
{
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos)
		return std::string();
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static int ParseMode(const std::string& v, int fallback)
{
	std::string s = v;
	for (auto& c : s) c = (char)tolower((unsigned char)c);
	if (s == "test") return MODE_TEST;
	if (s == "flat") return MODE_FLAT;
	if (s == "sbs") return MODE_SBS;
	return fallback;
}

static void ApplyKey(Config& c, std::string key, const std::string& v)
{
	for (auto& ch : key) ch = (char)tolower((unsigned char)ch);
	if (key == "mode") c.mode = ParseMode(v, c.mode);
	else if (key == "monitor") c.monitor = atoi(v.c_str());
	else if (key == "crop_x") c.crop_x = atoi(v.c_str());
	else if (key == "crop_y") c.crop_y = atoi(v.c_str());
	else if (key == "crop_w") c.crop_w = atoi(v.c_str());
	else if (key == "crop_h") c.crop_h = atoi(v.c_str());
	else if (key == "sbs_half") c.sbs_half = atoi(v.c_str()) != 0;
	else if (key == "swap_eyes") c.swap_eyes = atoi(v.c_str()) != 0;
	else if (key == "vfov_deg") c.vfov_deg = (float)atof(v.c_str());
	else if (key == "distance_m") c.distance_m = (float)atof(v.c_str());
	else if (key == "send_pose") c.send_pose = atoi(v.c_str()) != 0;
	else if (key == "opentrack_host") c.opentrack_host = v;
	else if (key == "opentrack_port") c.opentrack_port = atoi(v.c_str());
	else if (key == "translation_scale") c.translation_scale = (float)atof(v.c_str());
	else if (key == "use_khronos_loader") c.use_khronos_loader = atoi(v.c_str()) != 0;
	else if (key == "render_scale") c.render_scale = (float)atof(v.c_str());
	else if (key == "layer_space") c.layer_space = (v == "view" || v == "1") ? 1 : 0;
	else if (key == "steady") c.steady = atoi(v.c_str()) != 0;
	else if (key == "sharpen") c.sharpen = (float)atof(v.c_str());
	else if (key == "controllers") c.controllers = atoi(v.c_str()) != 0;
	else if (key == "contrast") c.contrast = (float)atof(v.c_str());
	else if (key == "menu_vfov") c.menu_vfov = (float)atof(v.c_str());
	else if (key == "stream") c.stream = atoi(v.c_str()) != 0;
	else if (key == "stream_width") c.stream_width = atoi(v.c_str());
	else if (key == "stream_hfov") c.stream_hfov = (float)atof(v.c_str());
	else if (key == "stream_smooth") c.stream_smooth = (float)atof(v.c_str());
	else if (key == "stream_level") c.stream_level = atoi(v.c_str()) != 0;
	else if (key == "runtime") c.runtime = v;
	else if (key == "game_profile") c.game_profile = v;
	else if (key == "screen_vr") c.screen_vr = ScreenMode::Parse(v).Key();
	else if (key == "screen_after") c.screen_after = ScreenMode::Parse(v).Key();
	else if (key == "projection_layer") { } // v0.1.0 setting, no longer needed
	else Log("Config: unknown key '%s' ignored", key.c_str());
}

static void Sanitize(Config& c)
{
	c.vfov_deg = std::min(150.0f, std::max(10.0f, c.vfov_deg));
	c.distance_m = std::min(50.0f, std::max(0.3f, c.distance_m));
	if (c.opentrack_port <= 0 || c.opentrack_port > 65535) c.opentrack_port = 4242;
	c.render_scale = c.render_scale <= 0.0f ? 0.0f : std::min(1.5f, std::max(0.25f, c.render_scale));
	c.sharpen = std::min(1.0f, std::max(0.0f, c.sharpen));
	c.contrast = std::min(1.0f, std::max(0.0f, c.contrast));
	c.translation_scale = std::min(1000.0f, std::max(1.0f, c.translation_scale));
	c.menu_vfov = std::min(110.0f, std::max(20.0f, c.menu_vfov));
	c.stream_width = std::min(3840, std::max(320, c.stream_width));
	c.stream_hfov = std::min(110.0f, std::max(40.0f, c.stream_hfov));
	c.stream_smooth = std::min(1.0f, std::max(0.0f, c.stream_smooth));
	if (c.monitor < 0) c.monitor = 0;
	if (c.crop_w < 0) c.crop_w = 0;
	if (c.crop_h < 0) c.crop_h = 0;
}

static bool LoadIni(Config& c, const std::wstring& path, bool& upToDate)
{
	FILE* f = _wfopen(path.c_str(), L"rb");
	if (!f)
		return false;
	upToDate = false; // false if the file comes from a version without the newer settings
	char line[1024];
	while (fgets(line, sizeof line, f))
	{
		std::string s = Trim(line);
		if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
			s = s.substr(3);
		if (s.empty() || s[0] == '#' || s[0] == ';' || s[0] == '[')
			continue;
		size_t eq = s.find('=');
		if (eq == std::string::npos)
			continue;
		std::string key = Trim(s.substr(0, eq));
		if (key == "contrast") upToDate = true;
		ApplyKey(c, key, Trim(s.substr(eq + 1)));
	}
	fclose(f);
	// The value of all versions before 0.7.0, when the VR mod did not use head movement yet. The game would stop at 20 cm
	if (c.translation_scale == 100.0f) c.translation_scale = 40.0f;
	// The old fixed size. It was less sharp than a game picture of 3840x2160 and larger than one of 2560x1440 needs
	if (!upToDate && std::fabs(c.render_scale - 0.7f) < 0.001f) c.render_scale = 0.0f;
	return true;
}

static bool SaveIni(const Config& c, const std::wstring& path)
{
	FILE* f = _wfopen(path.c_str(), L"wb");
	if (!f)
		return false;
	fprintf(f,
		"# PCVR Viewer settings (PALEHORSE). One key=value per line, # starts a comment.\r\n"
		"# The viewer rewrites this file on exit if you changed a value with the hotkeys.\r\n"
		"\r\n"
		"# Mode at start: test, flat or sbs (the .bat files override this)\r\n"
		"mode=%s\r\n"
		"\r\n"
		"# Monitor to capture (number from the list printed at start, 0 = first)\r\n"
		"monitor=%d\r\n"
		"# Optional capture rectangle in pixels (0 = whole monitor)\r\n"
		"crop_x=%d\r\ncrop_y=%d\r\ncrop_w=%d\r\ncrop_h=%d\r\n"
		"\r\n"
		"# 0 = full SBS (each half keeps its shape - the VR mod's layout), 1 = half SBS (each half stretched)\r\n"
		"sbs_half=%d\r\n"
		"swap_eyes=%d\r\n"
		"\r\n"
		"# Vertical angle the picture covers in the headset, in degrees.\r\n"
		"# Set it to the game's vertical field of view so the world is shown at its real size (with the VR mod this is automatic).\r\n"
		"vfov_deg=%.1f\r\n"
		"# Distance of the virtual screen in metres\r\n"
		"distance_m=%.2f\r\n"
		"\r\n"
		"# Head pose to OpenTrack (Input: UDP over network)\r\n"
		"send_pose=%d\r\n"
		"opentrack_host=%s\r\n"
		"opentrack_port=%d\r\n"
		"# OpenTrack units per metre of head movement. The game reads up to 20 units, so 40 covers half a metre each way.\r\n"
		"# The VR mod is told about it and moves the camera by the real distance.\r\n"
		"translation_scale=%.2f\r\n"
		"\r\n"
		"# Troubleshooting only\r\n"
		"# 1 = use openxr_loader.dll placed next to the exe instead of the built-in runtime loader\r\n"
		"use_khronos_loader=%d\r\n"
		"\r\n"
		"# Eye image size as a fraction of the headset's recommended size (0.25 - 1.5). Lower = lighter on the graphics card\r\n"
		"# 0 = automatic: just large enough to keep the sharpness of the game's picture\r\n"
		"render_scale=%.2f\r\n"
		"# local or view. If the picture shakes when you turn your head, try the other one (Ctrl+Alt+V)\r\n"
		"layer_space=%s\r\n"
		"\r\n"
		"# The next settings need the VR mod (it tells the viewer which head position each picture was drawn for).\r\n"
		"# 1 = hold the world still while your head moves between two game pictures, 0 = off (Ctrl+Alt+T)\r\n"
		"steady=%d\r\n"
		"# Vertical angle of the flat screen shown while a menu is open\r\n"
		"menu_vfov=%.0f\r\n"
		"\r\n"
		"# Sharpening, 0 (off) to 1\r\n"
		"sharpen=%.2f\r\n"
		"# Contrast, 0 (off) to 1: lifts shapes out of haze and flat light, in the whole picture\r\n"
		"contrast=%.2f\r\n"
		"# 1 = pass the headset's hand controllers on to the VR mod (hands.cfg in the game's profile folder), from the next start\r\n"
		"controllers=%d\r\n"
		"\r\n"
		"# Pilot view: a normal flat window for streaming, on a monitor the game is not on. 1 = open it at start (Ctrl+Alt+O)\r\n"
		"# In OBS: add a Window Capture of \"PCVR Pilot View\". It may sit behind other windows, but do not minimise it.\r\n"
		"stream=%d\r\n"
		"# Width in pixels when it opens (always 16:9) and horizontal angle in degrees\r\n"
		"stream_width=%d\r\n"
		"stream_hfov=%.0f\r\n"
		"# Calms down head movement for the viewers, 0 (off) to 1. stream_level 1 = leave out head tilt\r\n"
		"stream_smooth=%.2f\r\n"
		"stream_level=%d\r\n"
		"\r\n"
		"# Headset software (OpenXR runtime): path of its .json file. Empty = the one Windows is set to\r\n"
		"runtime=%s\r\n"
		"# The game's profile folder, for headset.cfg (tells the VR mod what this headset shows). Empty = the usual place\r\n"
		"game_profile=%s\r\n"
		"\r\n"
		"# Resolution of the game's monitor while the viewer runs, such as 3840x2160@180. Empty = do not change it\r\n"
		"screen_vr=%s\r\n"
		"# Resolution afterwards. Empty = what it was before\r\n"
		"screen_after=%s\r\n",
		ModeName(c.mode), c.monitor, c.crop_x, c.crop_y, c.crop_w, c.crop_h, c.sbs_half, c.swap_eyes,
		c.vfov_deg, c.distance_m, c.send_pose, c.opentrack_host.c_str(), c.opentrack_port, c.translation_scale,
		c.use_khronos_loader, c.render_scale, c.layer_space ? "view" : "local",
		c.steady, c.menu_vfov, c.sharpen, c.contrast, c.controllers,
		c.stream, c.stream_width, c.stream_hfov, c.stream_smooth, c.stream_level,
		c.runtime.c_str(), c.game_profile.c_str(), c.screen_vr.c_str(), c.screen_after.c_str());
	fclose(f);
	return true;
}

// -------------------------------------------------------------------------------------
// OpenXR function table (loaded at run time, no openxr_loader.lib needed)
// -------------------------------------------------------------------------------------
#define PCVR_XR_FUNCS(X)                       \
	X(xrGetInstanceProperties)                \
	X(xrGetSystem)                            \
	X(xrGetSystemProperties)                  \
	X(xrEnumerateViewConfigurationViews)      \
	X(xrEnumerateEnvironmentBlendModes)       \
	X(xrCreateSession)                        \
	X(xrDestroySession)                       \
	X(xrBeginSession)                         \
	X(xrEndSession)                           \
	X(xrRequestExitSession)                   \
	X(xrPollEvent)                            \
	X(xrCreateReferenceSpace)                 \
	X(xrDestroySpace)                         \
	X(xrLocateSpace)                          \
	X(xrLocateViews)                          \
	X(xrEnumerateSwapchainFormats)            \
	X(xrCreateSwapchain)                      \
	X(xrDestroySwapchain)                     \
	X(xrEnumerateSwapchainImages)             \
	X(xrAcquireSwapchainImage)                \
	X(xrWaitSwapchainImage)                   \
	X(xrReleaseSwapchainImage)                \
	X(xrWaitFrame)                            \
	X(xrBeginFrame)                           \
	X(xrEndFrame)                             \
	X(xrResultToString)                       \
	X(xrStringToPath)                         \
	X(xrPathToString)                         \
	X(xrCreateActionSet)                      \
	X(xrCreateAction)                         \
	X(xrSuggestInteractionProfileBindings)    \
	X(xrAttachSessionActionSets)              \
	X(xrGetCurrentInteractionProfile)         \
	X(xrCreateActionSpace)                    \
	X(xrSyncActions)                          \
	X(xrGetActionStateBoolean)                \
	X(xrGetActionStateFloat)                  \
	X(xrGetActionStateVector2f)               \
	X(xrGetActionStatePose)                   \
	X(xrDestroyInstance)                      \
	X(xrGetD3D11GraphicsRequirementsKHR)

static PFN_xrGetInstanceProcAddr xrGetInstanceProcAddr = nullptr;
static PFN_xrEnumerateInstanceExtensionProperties xrEnumerateInstanceExtensionProperties = nullptr;
static PFN_xrCreateInstance xrCreateInstance = nullptr;
#define PCVR_DECL(n) static PFN_##n n = nullptr;
PCVR_XR_FUNCS(PCVR_DECL)
#undef PCVR_DECL

static XrInstance g_instance = XR_NULL_HANDLE;

static std::string XrStr(XrResult r)
{
	char buf[XR_MAX_RESULT_STRING_SIZE] = {};
	if (xrResultToString && g_instance != XR_NULL_HANDLE && XR_SUCCEEDED(xrResultToString(g_instance, r, buf)))
		return std::string(buf) + " (" + std::to_string((int)r) + ")";
	return "XrResult " + std::to_string((int)r);
}

#define XR_CHECK(call)                                                        \
	do                                                                        \
	{                                                                         \
		XrResult _r = (call);                                                 \
		if (XR_FAILED(_r))                                                    \
		{                                                                     \
			Log("ERROR: %s failed: %s", #call, XrStr(_r).c_str());            \
			return false;                                                     \
		}                                                                     \
	} while (0)

// Reads the active runtime manifest (HKLM\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime or the
// XR_RUNTIME_JSON variable), loads the runtime DLL and negotiates with it directly - the same
// handshake the official loader performs.
static bool LoadRuntimeDirect(std::string& runtimeDesc, const std::string& chosen)
{
	std::wstring manifest;
	wchar_t envBuf[2048];
	DWORD envLen = GetEnvironmentVariableW(L"XR_RUNTIME_JSON", envBuf, 2048);
	if (envLen > 0 && envLen < 2048)
	{
		manifest.assign(envBuf, envLen);
		Log("Runtime manifest from XR_RUNTIME_JSON: %s", Narrow(manifest).c_str());
	}
	else if (!chosen.empty())
	{
		manifest = Widen(chosen);
		Log("Runtime manifest from PCVR_Viewer.ini: %s", chosen.c_str());
	}
	else
	{
		wchar_t buf[2048];
		DWORD size = sizeof buf;
		LSTATUS st = RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", L"ActiveRuntime",
			RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buf, &size);
		if (st != ERROR_SUCCESS)
		{
			Log("ERROR: No headset software is set as OpenXR runtime. Set it in Pimax Play, SteamVR, Meta Quest Link or Virtual Desktop, or choose one in PCVR Control.");
			return false;
		}
		manifest = buf;
		Log("Active runtime manifest: %s", Narrow(manifest).c_str());
	}

	FILE* f = _wfopen(manifest.c_str(), L"rb");
	if (!f)
	{
		Log("ERROR: The chosen headset software was not found. Is it still installed?");
		return false;
	}
	std::string json;
	char chunk[4096];
	size_t n;
	while ((n = fread(chunk, 1, sizeof chunk, f)) > 0)
		json.append(chunk, n);
	fclose(f);

	auto findString = [&](const char* key) -> std::string {
		size_t k = json.find(std::string("\"") + key + "\"");
		if (k == std::string::npos) return std::string();
		size_t colon = json.find(':', k);
		if (colon == std::string::npos) return std::string();
		size_t q = json.find('"', colon);
		if (q == std::string::npos) return std::string();
		std::string out;
		for (size_t i = q + 1; i < json.size(); ++i)
		{
			char c = json[i];
			if (c == '\\' && i + 1 < json.size())
			{
				char e = json[++i];
				if (e == 'n') out += '\n';
				else if (e == 't') out += '\t';
				else out += e; // \\ \/ \"
			}
			else if (c == '"')
				break;
			else
				out += c;
		}
		return out;
	};

	std::string lib = findString("library_path");
	std::string name = findString("name");
	if (lib.empty())
	{
		Log("ERROR: the runtime manifest has no library_path.");
		return false;
	}
	std::wstring libW = Widen(lib);
	for (auto& c : libW) if (c == L'/') c = L'\\';
	bool absolute = (libW.size() > 2 && libW[1] == L':') || (libW.size() > 1 && libW[0] == L'\\' && libW[1] == L'\\');
	if (!absolute)
	{
		size_t slash = manifest.find_last_of(L"\\/");
		std::wstring dir = slash == std::wstring::npos ? L"." : manifest.substr(0, slash);
		if (libW.rfind(L".\\", 0) == 0) libW = libW.substr(2);
		libW = dir + L"\\" + libW;
	}
	runtimeDesc = (name.empty() ? std::string("(unnamed)") : name) + " - " + Narrow(libW);
	Log("Runtime library: %s", runtimeDesc.c_str());

	HMODULE mod = LoadLibraryExW(libW.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!mod)
	{
		Log("ERROR: LoadLibrary failed for the runtime DLL (Windows error %lu).", GetLastError());
		return false;
	}
	auto negotiate = (PFN_xrNegotiateLoaderRuntimeInterface)GetProcAddress(mod, "xrNegotiateLoaderRuntimeInterface");
	if (!negotiate)
	{
		Log("ERROR: the runtime DLL has no xrNegotiateLoaderRuntimeInterface export.");
		return false;
	}
	XrNegotiateLoaderInfo li = {};
	li.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
	li.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
	li.structSize = sizeof(XrNegotiateLoaderInfo);
	li.minInterfaceVersion = 1;
	li.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
	li.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
	li.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
	XrNegotiateRuntimeRequest rr = {};
	rr.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
	rr.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
	rr.structSize = sizeof(XrNegotiateRuntimeRequest);
	XrResult r = negotiate(&li, &rr);
	if (XR_FAILED(r) || !rr.getInstanceProcAddr)
	{
		Log("ERROR: runtime negotiation failed (XrResult %d).", (int)r);
		return false;
	}
	Log("Runtime negotiated: interface %u, API %u.%u.%u", rr.runtimeInterfaceVersion,
		(unsigned)XR_VERSION_MAJOR(rr.runtimeApiVersion), (unsigned)XR_VERSION_MINOR(rr.runtimeApiVersion),
		(unsigned)XR_VERSION_PATCH(rr.runtimeApiVersion));
	xrGetInstanceProcAddr = rr.getInstanceProcAddr;
	return true;
}

static bool LoadKhronosLoader()
{
	std::wstring path = ExeDir() + L"\\openxr_loader.dll";
	HMODULE mod = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!mod)
	{
		Log("ERROR: use_khronos_loader=1 but openxr_loader.dll is not next to the exe.");
		return false;
	}
	xrGetInstanceProcAddr = (PFN_xrGetInstanceProcAddr)GetProcAddress(mod, "xrGetInstanceProcAddr");
	if (!xrGetInstanceProcAddr)
	{
		Log("ERROR: openxr_loader.dll has no xrGetInstanceProcAddr export.");
		return false;
	}
	Log("Using openxr_loader.dll next to the exe.");
	return true;
}

static bool LoadGlobalFunctions()
{
	XR_CHECK(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", (PFN_xrVoidFunction*)&xrEnumerateInstanceExtensionProperties));
	XR_CHECK(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction*)&xrCreateInstance));
	return true;
}

static bool LoadInstanceFunctions(XrInstance inst)
{
#define PCVR_LOAD(n) XR_CHECK(xrGetInstanceProcAddr(inst, #n, (PFN_xrVoidFunction*)&n));
	PCVR_XR_FUNCS(PCVR_LOAD)
#undef PCVR_LOAD
	return true;
}

// -------------------------------------------------------------------------------------
// Maths
// -------------------------------------------------------------------------------------
struct Quat { double x = 0, y = 0, z = 0, w = 1; };
struct Vec3 { double x = 0, y = 0, z = 0; };

static Quat QMul(const Quat& a, const Quat& b)
{
	Quat r;
	r.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
	r.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
	r.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
	r.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
	return r;
}

static Quat QConj(const Quat& q) { Quat r; r.x = -q.x; r.y = -q.y; r.z = -q.z; r.w = q.w; return r; }

static Vec3 QRotate(const Quat& q, const Vec3& v)
{
	Quat p; p.x = v.x; p.y = v.y; p.z = v.z; p.w = 0;
	Quat r = QMul(QMul(q, p), QConj(q));
	Vec3 o; o.x = r.x; o.y = r.y; o.z = r.z;
	return o;
}

// Where the flat menu screen stands: ahead of the player and level, at the heading they had when the menu opened. It stays
// there, so all of it can be looked at, and comes to the front again when they have turned away from it. "Straight ahead" of
// the last recentre is no help: the headset may still have been on the desk then, and the menu ends up behind the player.
struct MenuPlace
{
	bool open = false;
	double heading = 0.0;

	// Turn of the screen as the head sees it. head = the head's turn since the last recentre
	Quat Turn(const Quat& head)
	{
		Vec3 f; f.z = -1.0;
		f = QRotate(head, f);
		double level = f.x * f.x + f.z * f.z;
		double now = std::atan2(-f.x, -f.z);
		double away = std::fabs(std::remainder(now - heading, 6.283185307179586));
		// Looking almost straight up or down says nothing about the heading
		if (!open || (level > 0.1 && away > 1.05)) // 60 degrees, the screen reaches about 46 to each side
			heading = level > 0.02 ? now : 0.0;
		open = true;
		Quat place; place.y = std::sin(heading * 0.5); place.w = std::cos(heading * 0.5);
		return QMul(QConj(head), place);
	}
};

// Rotation matrix (column-vector convention, m[row][col]) from a unit quaternion
static void QToMatrix(const Quat& q, double m[3][3])
{
	double x = q.x, y = q.y, z = q.z, w = q.w;
	m[0][0] = 1 - 2 * (y * y + z * z); m[0][1] = 2 * (x * y - w * z);     m[0][2] = 2 * (x * z + w * y);
	m[1][0] = 2 * (x * y + w * z);     m[1][1] = 1 - 2 * (x * x + z * z); m[1][2] = 2 * (y * z - w * x);
	m[2][0] = 2 * (x * z - w * y);     m[2][1] = 2 * (y * z + w * x);     m[2][2] = 1 - 2 * (x * x + y * y);
}

// Head turn from the angles sent to OpenTrack (yaw right +, pitch up +, roll left +), order yaw, roll, pitch
static Quat AnglesToQuat(double yawDeg, double pitchDeg, double rollDeg)
{
	const double h = 3.14159265358979 / 360.0;
	Quat y, r, p;
	y.y = std::sin(-yawDeg * h); y.w = std::cos(-yawDeg * h);
	r.z = std::sin(rollDeg * h); r.w = std::cos(rollDeg * h);
	p.x = std::sin(pitchDeg * h); p.w = std::cos(pitchDeg * h);
	return QMul(QMul(y, r), p);
}

// -------------------------------------------------------------------------------------
// OpenTrack UDP sender: double[6] = X, Y, Z, Yaw, Pitch, Roll (OpenTrack's axis order)
// -------------------------------------------------------------------------------------
struct PoseSender
{
	SOCKET sock = INVALID_SOCKET;
	sockaddr_in addr = {};
	bool ok = false;

	bool Init(const std::string& host, int port)
	{
		WSADATA wsa;
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
			return false;
		sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (sock == INVALID_SOCKET)
			return false;
		addr.sin_family = AF_INET;
		addr.sin_port = htons((u_short)port);
		if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1)
		{
			Log("ERROR: opentrack_host '%s' is not an IPv4 address.", host.c_str());
			return false;
		}
		ok = true;
		return true;
	}

	void Send(const double v[6])
	{
		if (ok)
			sendto(sock, (const char*)v, (int)(sizeof(double) * 6), 0, (const sockaddr*)&addr, sizeof addr);
	}

	void Shutdown()
	{
		if (sock != INVALID_SOCKET) closesocket(sock);
		sock = INVALID_SOCKET;
		WSACleanup();
	}
};

// -------------------------------------------------------------------------------------
// Test image (CPU drawn, BGRA)
// -------------------------------------------------------------------------------------
static inline uint32_t Px(int r, int g, int b) { return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b; }

static void FillRect(std::vector<uint32_t>& p, int W, int H, int x0, int y0, int w, int h, uint32_t c)
{
	int x1 = std::min(W, x0 + w), y1 = std::min(H, y0 + h);
	x0 = std::max(0, x0); y0 = std::max(0, y0);
	for (int y = y0; y < y1; ++y)
		for (int x = x0; x < x1; ++x)
			p[(size_t)y * W + x] = c;
}

struct Glyph { char c; uint8_t rows[7]; };
static const Glyph kFont[] = {
	{'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
	{'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
	{'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
	{'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
	{'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
	{'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
	{'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
	{'3', {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
};

// Text drawn with its left edge at x (top at y), each font pixel s x s screen pixels
static void DrawText(std::vector<uint32_t>& p, int W, int H, int x, int y, int s, const char* text, uint32_t c)
{
	for (const char* t = text; *t; ++t, x += 6 * s)
	{
		const Glyph* g = nullptr;
		for (const auto& gl : kFont) if (gl.c == *t) g = &gl;
		if (!g) continue;
		for (int row = 0; row < 7; ++row)
			for (int col = 0; col < 5; ++col)
				if (g->rows[row] & (0x10 >> col))
					FillRect(p, W, H, x + col * s, y + row * s, s, s, c);
	}
}

static int TextWidth(const char* text, int s) { int n = (int)strlen(text); return n > 0 ? (n * 6 - 1) * s : 0; }

// Side-by-side image: left half for the left eye, right half for the right eye.
// Grid, frame and crosshair have no disparity (appear at infinity). The three squares are
// drawn with the disparity of 1 m, 3 m and infinity for the given per-eye horizontal FOV and IPD.
static void MakeTestImage(std::vector<uint32_t>& p, int W, int H, double eyeHFovRad, double ipd)
{
	p.assign((size_t)W * H, Px(0, 0, 0));
	int We = W / 2;
	double tanHalf = std::tan(eyeHFovRad * 0.5);
	for (int e = 0; e < 2; ++e)
	{
		int ox = e * We;
		uint32_t bg = Px(38, 40, 44); // same in both eyes, so the two pictures fuse
		FillRect(p, W, H, ox, 0, We, H, bg);
		uint32_t grid = Px(85, 88, 94);
		for (int i = 1; i < 8; ++i)
		{
			FillRect(p, W, H, ox + i * We / 8 - 1, 0, 2, H, grid);
			FillRect(p, W, H, ox, i * H / 8 - 1, We, 2, grid);
		}
		uint32_t white = Px(255, 255, 255);
		int b = std::max(4, H / 240);
		FillRect(p, W, H, ox, 0, We, b, white);
		FillRect(p, W, H, ox, H - b, We, b, white);
		FillRect(p, W, H, ox, 0, b, H, white);
		FillRect(p, W, H, ox + We - b, 0, b, H, white);
		int cx = ox + We / 2, cy = H / 2;
		FillRect(p, W, H, cx - H / 20, cy - 2, H / 10, 4, white);
		FillRect(p, W, H, cx - 2, cy - H / 20, 4, H / 10, white);

		// L exists only in the left eye's picture, R only in the right eye's, side by side:
		// with both eyes open both letters are visible, with one eye closed one of them disappears.
		const char* eyeLetter = e == 0 ? "L" : "R";
		uint32_t eyeCol = e == 0 ? Px(255, 70, 60) : Px(80, 160, 255);
		int s = std::max(4, H / 45);
		int lx = ox + (int)(We * (e == 0 ? 0.35 : 0.65));
		DrawText(p, W, H, lx - TextWidth(eyeLetter, s) / 2, H / 7, s, eyeLetter, eyeCol);

		struct Marker { double dist; const char* label; uint32_t col; double lateral; };
		Marker marks[3] = {
			{0.0, "INF", Px(255, 255, 255), -0.25},
			{3.0, "3M", Px(255, 220, 40), 0.0},
			{1.0, "1M", Px(60, 255, 90), 0.25},
		};
		int sq = We / 10;
		int my = (int)(H * 0.62);
		for (const auto& m : marks)
		{
			double shift = 0.0;
			if (m.dist > 0.0)
				shift = (We * 0.5) * ((ipd * 0.5) / m.dist) / tanHalf; // pixels, inward for each eye
			int sx = (int)std::lround(cx + m.lateral * We + (e == 0 ? shift : -shift));
			FillRect(p, W, H, sx - sq / 2, my - sq / 2, sq, sq, m.col);
			int ls = std::max(2, sq / 12);
			DrawText(p, W, H, sx - TextWidth(m.label, ls) / 2, my + sq / 2 + ls * 3, ls, m.label, m.col);
		}
	}
}

// -------------------------------------------------------------------------------------
// D3D11 helpers
// -------------------------------------------------------------------------------------
static const char* kScreenHlsl =
	"cbuffer C : register(b0) { float4 pos[4]; float4 uv[4]; float4 lim; float4 fx; float4 fe; };\n"
	"Texture2D<float4> src : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"float3 At(float2 c) { return src.SampleLevel(smp, clamp(c, lim.xy, lim.zw), 0.0f).rgb; }\n"
	"void vs(uint id : SV_VertexID, out float4 p : SV_Position, out float4 t : TEXCOORD0) { int i = (int)id; p = pos[i]; t = uv[i]; }\n"
	// Sharpening and contrast, point for point, once per game picture
	"float4 finish(float4 p : SV_Position, float4 t : TEXCOORD0) : SV_Target {\n"
	"  float2 c = clamp(t.xy, lim.xy, lim.zw);\n"
	"  float3 s = At(c);\n"
	"  if (fx.z > 0.0f) {\n"
	"    float3 a = At(c - float2(fx.x, 0.0f)), b = At(c + float2(fx.x, 0.0f)), d = At(c - float2(0.0f, fx.y)), e = At(c + float2(0.0f, fx.y));\n"
	"    float3 lo = min(s, min(min(a, b), min(d, e)));\n"
	"    float3 hi = max(s, max(max(a, b), max(d, e)));\n"
	"    float3 k = sqrt(saturate(min(lo, 1.0f - hi) / max(hi, 0.0001f))) * (-1.0f / lerp(8.0f, 5.0f, fx.z));\n"
	"    s = saturate((s + (a + b + d + e) * k) / (1.0f + 4.0f * k));\n"
	"  }\n"
	// Contrast: each point is moved away from the average of its surroundings (about a degree), and a little away from the
	// average of the whole picture. Worked out on brightness close to how eyes see it, colours keep their hue
	"  if (fx.w > 0.0f) {\n"
	"    float2 r = fx.xy * 14.0f;\n"
	"    float4 q = float4(max(c - r, lim.xy), min(c + r, lim.zw));\n"
	"    float3 m = src.SampleLevel(smp, q.xy, 4.0f).rgb + src.SampleLevel(smp, q.zy, 4.0f).rgb + src.SampleLevel(smp, q.xw, 4.0f).rgb +\n"
	"      src.SampleLevel(smp, q.zw, 4.0f).rgb + src.SampleLevel(smp, c, 4.0f).rgb;\n"
	"    float3 w = float3(0.2126f, 0.7152f, 0.0722f);\n"
	"    float l = sqrt(dot(s, w)), n = sqrt(dot(m, w) * 0.2f), all = sqrt(dot(src.SampleLevel(smp, float2(0.5f, 0.5f), 20.0f).rgb, w));\n"
	"    float o = l + fx.w * ((l - n) / (1.0f + 4.0f * abs(l - n)) + 0.3f * (l - all));\n"
	"    o = clamp(o, l * 0.4f, l * 1.6f);\n"
	"    s = saturate(s * (o * o) / max(l * l, 0.00001f));\n"
	"  }\n"
	"  return float4(s, 1.0f);\n"
	"}\n"
	// The picture in space. Shown at about its own size or larger: a smooth curve through the neighbouring points (Catmull-Rom),
	// which keeps small shapes that plain blending would wash out. Shown much smaller: the average of four places, against flicker
	"float4 ps(float4 p : SV_Position, float4 t : TEXCOORD0) : SV_Target {\n"
	"  float2 dx = ddx(t.xy) / fx.xy, dy = ddy(t.xy) / fx.xy, wide = sqrt(dx * dx + dy * dy);\n"
	"  float small = saturate((max(wide.x, wide.y) - 1.1f) / 0.4f);\n"
	"  float2 c = clamp(t.xy, lim.xy, lim.zw);\n"
	"  float3 s = float3(0.0f, 0.0f, 0.0f);\n"
	"  if (small < 1.0f) {\n"
	"    float2 at = c / fx.xy, m = floor(at - 0.5f) + 0.5f, f = at - m;\n"
	"    float2 a = f * (-0.5f + f * (1.0f - 0.5f * f)), b = 1.0f + f * f * (-2.5f + 1.5f * f), d = f * (0.5f + f * (2.0f - 1.5f * f)), e = f * f * (-0.5f + 0.5f * f);\n"
	"    float2 h = b + d, lo = (m - 1.0f) * fx.xy, mid = (m + d / h) * fx.xy, hi = (m + 2.0f) * fx.xy;\n"
	"    s = At(float2(mid.x, lo.y)) * (h.x * a.y) + At(float2(lo.x, mid.y)) * (a.x * h.y) + At(mid) * (h.x * h.y) +\n"
	"      At(float2(hi.x, mid.y)) * (e.x * h.y) + At(float2(mid.x, hi.y)) * (h.x * e.y);\n"
	"    s = saturate(s / (h.x * a.y + a.x * h.y + h.x * h.y + e.x * h.y + h.x * e.y));\n"
	"  }\n"
	"  if (small > 0.0f) {\n"
	"    float2 u = ddx(t.xy) * 0.25f, v = ddy(t.xy) * 0.25f;\n"
	"    s = lerp(s, (At(c + u + v) + At(c + u - v) + At(c - u + v) + At(c - u - v)) * 0.25f, small);\n"
	"  }\n"
	// Mouse pointer in a menu: a white arrow with a black edge, its tip at fe.zw - 1. The unit is the arrow's length
	"  if (fe.z > 0.0f) {\n"
	"    float2 o = (t.xy - fe.zw + 1.0f) / fx.xy * (fx.y / 0.03f);\n"
	"    float along = dot(o, float2(0.3827f, 0.9239f)), side = abs(dot(o, float2(0.9239f, -0.3827f)));\n"
	"    float edge = max((side - 0.4142f * along) * 0.9239f, (along - 0.74f - 0.48f * side) * 0.9015f), soft = max(length(ddx(o)), length(ddy(o)));\n"
	"    s = lerp(s, saturate(-(edge + 0.07f) / soft + 0.5f).xxx, saturate(0.5f - edge / soft));\n"
	"  }\n"
	"  float2 g = float2(1.0f, 1.0f);\n"
	"  if (fe.x > 0.0f) g = smoothstep(0.0f, 1.0f, saturate(min(t.zw, 1.0f - t.zw) / fe.xy));\n"
	"  return float4(s, g.x * g.y);\n"
	"}\n";

struct ScreenConstants
{
	float pos[4][4]; // clip-space corners: top left, top right, bottom left, bottom right
	float uv[4][4];
	float lim[4];    // u min, v min, u max, v max (keeps the filter inside this eye's half)
	float fx[4];     // one texel across, one texel down, sharpening strength, contrast (the last two only in the finishing pass)
	float fe[4];     // width of the soft edge as a fraction of the tile: across, down (0 = hard edge). Then the mouse pointer + 1 (0 = none)
};

// Part of the captured picture, in pixels
struct Tile { double x0 = 0, y0 = 0, x1 = 0, y1 = 0; };

// Projects the flat screen (head space, centred at c, facing the viewer) into one eye.
// eyeQ / eyeP = pose of the eye in head space, fov = the eye's asymmetric field of view.
// turn = rotation of the screen about the eye in head space (identity = locked to the head).
// topRows = rows at the top of the picture that hold the frame tag and must not be shown.
// stretch = draws the screen this much larger, the extra part filled with the picture's own edge.
//   Shown for a moment at the side when the head turns faster than the game can follow, instead of black.
static void BuildScreen(ScreenConstants& k, const Vec3& c, double width, double height, const Quat& eyeQ, const Vec3& eyeP,
	const XrFovf& fov, const Tile& tile, int texW, int texH, const Quat& turn, int topRows, double softEdge, double stretch = 1.0)
{
	const float u0 = (float)(tile.x0 / texW), u1 = (float)(tile.x1 / texW), v0 = (float)(tile.y0 / texH), v1 = (float)(tile.y1 / texH);
	double tl = std::tan(fov.angleLeft), tr = std::tan(fov.angleRight), tu = std::tan(fov.angleUp), td = std::tan(fov.angleDown);
	for (int i = 0; i < 4; ++i)
	{
		double sx = ((i & 1) ? 0.5 : -0.5) * stretch, sy = ((i & 2) ? -0.5 : 0.5) * stretch;
		Vec3 d;
		d.x = c.x + sx * width - eyeP.x;
		d.y = c.y + sy * height - eyeP.y;
		d.z = c.z - eyeP.z;
		Vec3 v = QRotate(QConj(eyeQ), QRotate(turn, d)); // eye space, -Z forward
		double w = -v.z;
		k.pos[i][0] = (float)((2.0 * v.x - (tr + tl) * w) / (tr - tl));
		k.pos[i][1] = (float)((2.0 * v.y - (tu + td) * w) / (tu - td));
		k.pos[i][2] = (float)(0.5 * w);
		k.pos[i][3] = (float)w;
		k.uv[i][0] = (float)((u0 + u1) * 0.5 + (u1 - u0) * sx);
		k.uv[i][1] = (float)((v0 + v1) * 0.5 - (v1 - v0) * sy);
		k.uv[i][2] = (i & 1) ? 1.0f : 0.0f;
		k.uv[i][3] = (i & 2) ? 1.0f : 0.0f;
	}
	k.lim[0] = u0 + 0.5f / (float)texW;
	k.lim[1] = std::max(v0, (float)topRows / (float)texH) + 0.5f / (float)texH;
	k.lim[2] = u1 - 0.5f / (float)texW;
	k.lim[3] = v1 - 0.5f / (float)texH;
	k.fx[0] = 1.0f / (float)texW;
	k.fx[1] = 1.0f / (float)texH;
	k.fx[2] = k.fx[3] = 0.0f;
	k.fe[0] = (float)(softEdge / width); // softEdge in metres on the screen
	k.fe[1] = (float)(softEdge / height);
	k.fe[2] = k.fe[3] = 0.0f;
}

struct ScreenRenderer
{
	ID3D11VertexShader* vs = nullptr;
	ID3D11PixelShader* ps = nullptr;
	ID3D11PixelShader* fin = nullptr;
	ID3D11Buffer* cb = nullptr;
	ID3D11SamplerState* smp = nullptr;
	ID3D11RasterizerState* rs = nullptr;
	ID3D11BlendState* bs = nullptr;

	bool Init(ID3D11Device* dev)
	{
		HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
		auto compile = dll ? (pD3DCompile)GetProcAddress(dll, "D3DCompile") : nullptr;
		if (!compile)
		{
			Log("ERROR: d3dcompiler_47.dll (part of Windows) could not be loaded.");
			return false;
		}
		ID3DBlob* vsb = nullptr; ID3DBlob* psb = nullptr; ID3DBlob* fib = nullptr; ID3DBlob* err = nullptr;
		size_t len = strlen(kScreenHlsl);
		if (FAILED(compile(kScreenHlsl, len, "screen", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vsb, &err)) ||
			FAILED(compile(kScreenHlsl, len, "screen", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &psb, &err)) ||
			FAILED(compile(kScreenHlsl, len, "screen", nullptr, nullptr, "finish", "ps_5_0", 0, 0, &fib, &err)))
		{
			Log("ERROR: shader compile failed: %s", err ? (const char*)err->GetBufferPointer() : "(no message)");
			SafeRelease(err); SafeRelease(vsb); SafeRelease(psb); SafeRelease(fib);
			return false;
		}
		bool good = SUCCEEDED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs)) &&
			SUCCEEDED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps)) &&
			SUCCEEDED(dev->CreatePixelShader(fib->GetBufferPointer(), fib->GetBufferSize(), nullptr, &fin));
		SafeRelease(err); SafeRelease(vsb); SafeRelease(psb); SafeRelease(fib);

		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = sizeof(ScreenConstants);
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		D3D11_SAMPLER_DESC sd = {};
		sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		sd.MaxLOD = D3D11_FLOAT32_MAX;
		D3D11_RASTERIZER_DESC rd = {};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;
		rd.DepthClipEnable = TRUE;
		D3D11_BLEND_DESC ld = {};
		ld.RenderTarget[0].BlendEnable = TRUE;
		ld.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
		ld.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		ld.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		ld.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
		ld.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
		ld.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		ld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		return good && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb)) && SUCCEEDED(dev->CreateSamplerState(&sd, &smp)) &&
			SUCCEEDED(dev->CreateRasterizerState(&rd, &rs)) && SUCCEEDED(dev->CreateBlendState(&ld, &bs));
	}

	// first = clear the eye image before drawing, otherwise draw on top of what is there. finish = the finishing pass
	void Draw(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv, int w, int h, ID3D11ShaderResourceView* srv, const ScreenConstants& k, bool first, bool finish = false)
	{
		const float black[4] = {0, 0, 0, 1};
		if (first)
			ctx->ClearRenderTargetView(rtv, black);
		ctx->UpdateSubresource(cb, 0, nullptr, &k, 0, 0);
		D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->RSSetViewports(1, &vp);
		ctx->RSSetState(rs);
		ctx->OMSetBlendState(bs, nullptr, 0xFFFFFFFF);
		ctx->IASetInputLayout(nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		ctx->VSSetShader(vs, nullptr, 0);
		ctx->VSSetConstantBuffers(0, 1, &cb);
		ctx->PSSetShader(finish ? fin : ps, nullptr, 0);
		ctx->PSSetConstantBuffers(0, 1, &cb);
		ctx->PSSetSamplers(0, 1, &smp);
		ctx->PSSetShaderResources(0, 1, &srv);
		ctx->Draw(4, 0);
		ID3D11ShaderResourceView* none = nullptr;
		ctx->PSSetShaderResources(0, 1, &none);
		ID3D11RenderTargetView* noRtv = nullptr;
		ctx->OMSetRenderTargets(1, &noRtv, nullptr);
	}

	void Release() { SafeRelease(bs); SafeRelease(rs); SafeRelease(smp); SafeRelease(cb); SafeRelease(vs); SafeRelease(ps); SafeRelease(fin); }
};

// A BGRA texture the desktop frame is copied into and the screen shader reads
struct SourceTex
{
	ID3D11Texture2D* tex = nullptr;
	ID3D11ShaderResourceView* srv = nullptr;
	int w = 0, h = 0;

	bool small = false;    // the smaller copies belong to this picture
	bool finished = false; // the finished copy was made from this picture

	bool Create(ID3D11Device* dev, int width, int height, const void* init)
	{
		w = width; h = height;
		D3D11_TEXTURE2D_DESC d = {};
		d.Width = width; d.Height = height; d.MipLevels = 0; d.ArraySize = 1;
		d.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;
		d.SampleDesc.Count = 1;
		d.Usage = D3D11_USAGE_DEFAULT;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; // the second one for the smaller copies
		d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
		if (FAILED(dev->CreateTexture2D(&d, nullptr, &tex)))
			return false;
		if (init)
		{
			ID3D11DeviceContext* ctx = nullptr;
			dev->GetImmediateContext(&ctx);
			ctx->UpdateSubresource(tex, 0, nullptr, init, (UINT)(width * 4), 0);
			ctx->Release();
		}
		D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
		sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; // the desktop holds sRGB-encoded values
		sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sv.Texture2D.MipLevels = (UINT)-1;
		return SUCCEEDED(dev->CreateShaderResourceView(tex, &sv, &srv));
	}

	// Averages for the contrast setting, once per picture
	void MakeSmall(ID3D11DeviceContext* ctx)
	{
		if (small) return;
		ctx->GenerateMips(srv);
		small = true;
	}


	void Release() { SafeRelease(srv); SafeRelease(tex); }
};

// -------------------------------------------------------------------------------------
// Frame tag: a row of 8x8 pixel squares in the top left corner, drawn by the VR mod. 3 bits per square (red, green, blue).
// First version, 32 squares: magic 12 (0xC98), yaw 16, pitch 16, roll 16, fov 12, flags 8, sequence 8, checksum 8.
// Second version, 42 squares: magic 12 (0xC99), yaw 16, pitch 16, roll 16, fov 12, wide fov 12, outward turn 8,
//   wide share 8, flags 8, sequence 8, checksum 8, 2 unused.
// Third version, 54 squares: magic 12 (0xC9A), then as the second up to the sequence, turned yaw 12, turned pitch 12,
//   turned roll 12, checksum 8, 2 unused. The mod redraws only one wide view per picture. Flags 2 / 4 = the left / right wide
//   view is from an earlier picture, and "turned" is how far the camera was turned then, seen from this picture's camera.
//   Flags from 8 on (since 0.7.0): eighths by which the sharp middle views are magnified (focus button), 0 = as they are.
// Wide share 0 = left and right halves, each turned outwards by the cant. Otherwise the picture holds four tiles:
//   wide views in a column on the left (left eye above right eye), sharp middle views (left eye, right eye) beside it.
// -------------------------------------------------------------------------------------
static const int TAG_CELLS = 54, TAG_CELL = 8, TAG_W = TAG_CELLS * TAG_CELL, TAG_H = TAG_CELL;

struct FrameTag
{
	bool valid = false;
	double yaw = 0, pitch = 0, roll = 0; // degrees, same convention as the pose sent to OpenTrack
	double vfov = 0;
	bool headLook = false;
	int seq = -1;
	bool layered = false;      // four tiles instead of two halves
	double wideFov = 0;        // vertical angle of the wide views
	double cant = 0;           // degrees the views that reach the edge are turned outwards
	double wideShare = 0;      // width of the wide column as a fraction of the picture
	bool older[2] = {};        // this eye's wide view is from an earlier picture
	double zoom = 1;           // how much the sharp middle is magnified
	double turned[3] = {};     // yaw, pitch, roll of the older wide view's camera, seen from this picture's camera
};

static int TagSum(int yaw, int pit, int rol, int fov, int wide, int cant, int share, int flags, int seq, const int turned[3])
{
	return (yaw + (yaw >> 8) + pit * 3 + (pit >> 8) + rol * 5 + (rol >> 8) + fov * 7 + flags * 11 + seq * 13 +
		wide * 19 + cant * 23 + share * 29 +
		turned[0] * 31 + (turned[0] >> 8) + turned[1] * 37 + (turned[1] >> 8) + turned[2] * 41 + (turned[2] >> 8)) & 0xFF;
}

static FrameTag DecodeTag(const uint8_t* bgra, size_t pitch)
{
	FrameTag t;
	uint8_t bits[TAG_CELLS * 3];
	const uint8_t* row = bgra + pitch * (TAG_CELL / 2);
	int clean = 0; // squares in a row with clean on/off values
	for (int i = 0; i < TAG_CELLS && clean == i; ++i)
	{
		const uint8_t* px = row + (size_t)(i * TAG_CELL + TAG_CELL / 2) * 4;
		bool ok = true;
		for (int k = 0; k < 3; ++k)
		{
			int v = px[2 - k]; // B, G, R in memory
			ok = ok && (v <= 64 || v >= 192);
			bits[i * 3 + k] = v >= 128;
		}
		if (ok) ++clean;
	}
	int at = 0;
	auto take = [&](int n) { int v = 0; while (n-- > 0) v = (v << 1) | bits[at++]; return v; };
	if (clean < 32)
		return t;
	int magic = take(12);
	int version = magic == 0xC98 ? 1 : magic == 0xC99 ? 2 : magic == 0xC9A ? 3 : 0;
	const int cells[4] = {0, 32, 42, 54};
	if (version == 0 || clean < cells[version])
		return t;
	int yaw = take(16), pit = take(16), rol = take(16), fov = take(12), wide = 0, cant = 0, share = 0;
	if (version >= 2) { wide = take(12); cant = take(8); share = take(8); }
	int flags = take(8), seq = take(8), turned[3] = {};
	if (version >= 3) for (int& v : turned) v = take(12);
	int sum = take(8);
	if (sum != TagSum(yaw, pit, rol, fov, wide, cant, share, flags, seq, turned))
		return t;
	t.valid = true;
	t.yaw = yaw / 65535.0 * 360.0 - 180.0;
	t.pitch = pit / 65535.0 * 360.0 - 180.0;
	t.roll = rol / 65535.0 * 360.0 - 180.0;
	t.vfov = fov / 10.0;
	t.headLook = (flags & 1) != 0;
	t.seq = seq;
	t.layered = share > 0 && wide > 0;
	t.wideFov = wide / 10.0;
	t.cant = cant / 5.0;
	t.wideShare = share / 256.0;
	if (version >= 3)
	{
		t.older[0] = (flags & 2) != 0;
		t.older[1] = (flags & 4) != 0;
		t.zoom = 1.0 + (flags >> 3) / 8.0;
		for (int i = 0; i < 3; ++i) t.turned[i] = turned[i] / 4094.0 * 90.0 - 45.0;
	}
	return t;
}

// The same turn, but this many times as far. Tilting the head tilts a magnified picture no further than any other
static Quat Magnify(const Quat& q, double times)
{
	double s = q.w < 0 ? -1.0 : 1.0, len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
	if (times <= 1.0 || len < 1e-9) return q;
	double angle = 2.0 * std::atan2(len, q.w * s) * s / len;
	double x = q.x * angle * times, y = q.y * angle * times, z = q.z * angle;
	double full = std::sqrt(x * x + y * y + z * z), k = std::sin(full * 0.5) / full;
	Quat r; r.x = x * k; r.y = y * k; r.z = z * k; r.w = std::cos(full * 0.5);
	return r;
}

// OpenTrack has a centre of its own that can be set by accident. It would push the game's view to one side by the same
// angle wherever the player looks. A picture that has stopped following the head (a menu was open, the game has just
// started) is off by a different angle each time, so an offset only counts once it was measured in two directions.
struct CentreCheck
{
	double off[3] = {}, head[3] = {};
	bool have = false;

	static double Wrap(double d) { return d > 180.0 ? d - 360.0 : d < -180.0 ? d + 360.0 : d; }

	// Head and picture have both been still for a moment. True = the picture is off by "off" everywhere
	bool Add(const double headNow[3], const double picture[3])
	{
		if (std::fabs(picture[0]) + std::fabs(picture[1]) + std::fabs(picture[2]) < 0.02) return false; // no head angles in it
		double now[3], worst = 0, apart = 0, moved = 0;
		for (int i = 0; i < 3; ++i)
		{
			now[i] = Wrap(picture[i] - headNow[i]);
			worst = std::max(worst, std::fabs(now[i]));
			apart = std::max(apart, std::fabs(Wrap(now[i] - off[i])));
			if (i < 2) moved = std::max(moved, std::fabs(Wrap(headNow[i] - head[i])));
		}
		if (worst <= 1.0) { have = false; return false; }
		if (have && apart <= 1.0 && moved >= 8.0) { have = false; return true; }
		if (!have || apart > 1.0)
			for (int i = 0; i < 3; ++i) { off[i] = now[i]; head[i] = headNow[i]; }
		have = true;
		return false;
	}
};

// Tiles of a layered picture: wide = column on the left, sharp = beside it
static Tile WideTile(const FrameTag& t, int eye, int w, int h)
{
	Tile r; r.x0 = 0; r.x1 = t.wideShare * w; r.y0 = eye * 0.5 * h; r.y1 = r.y0 + 0.5 * h; return r;
}
static Tile SharpTile(const FrameTag& t, int eye, int w, int h)
{
	double x = t.wideShare * w, each = (w - x) * 0.5;
	Tile r; r.x0 = x + eye * each; r.x1 = r.x0 + each; r.y0 = 0; r.y1 = h; return r;
}

// The game's picture with sharpening and contrast worked in, at the size the game drew it. Made once per game picture instead of
// for each eye in each headset frame, which is less work for the graphics card and leaves the small shapes intact
struct FinishedTex
{
	ID3D11Texture2D* tex = nullptr;
	ID3D11ShaderResourceView* srv = nullptr;
	ID3D11RenderTargetView* rtv = nullptr;
	int w = 0, h = 0;
	bool failed = false;
	const SourceTex* of = nullptr;
	float sharpen = 0, contrast = 0;
	int parts = 0;

	bool Create(ID3D11Device* dev, int width, int height)
	{
		Release();
		w = width; h = height;
		D3D11_TEXTURE2D_DESC d = {};
		d.Width = width; d.Height = height; d.MipLevels = 1; d.ArraySize = 1;
		d.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
		d.SampleDesc.Count = 1;
		d.Usage = D3D11_USAGE_DEFAULT;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
		return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &tex)) && SUCCEEDED(dev->CreateShaderResourceView(tex, nullptr, &srv)) &&
			SUCCEEDED(dev->CreateRenderTargetView(tex, nullptr, &rtv));
	}

	// tag = the mod's 3D picture (tiles must not mix at their borders), nullptr = one flat picture. halves = side by side without the mod
	ID3D11ShaderResourceView* Of(ID3D11Device* dev, ID3D11DeviceContext* ctx, ScreenRenderer& screen, SourceTex& src, const FrameTag* tag, bool halves, float sharp, float lift)
	{
		if ((sharp <= 0.0f && lift <= 0.0f) || failed) return src.srv;
		int now = tag && tag->layered ? 4 : tag || halves ? 2 : 1;
		if (src.finished && of == &src && sharp == sharpen && lift == contrast && now == parts) return srv;
		if ((!tex || w != src.w || h != src.h) && !Create(dev, src.w, src.h))
		{
			Log("WARNING: no graphics memory for the finished picture. Sharpening and contrast are off.");
			Release();
			failed = true;
			return src.srv;
		}
		if (lift > 0.0f) src.MakeSmall(ctx);
		for (int i = 0; i < now; ++i)
		{
			Tile t; t.x1 = w; t.y1 = h;
			if (now == 4) t = i < 2 ? WideTile(*tag, i, w, h) : SharpTile(*tag, i - 2, w, h);
			else if (now == 2) { t.x0 = i * 0.5 * w; t.x1 = t.x0 + 0.5 * w; }
			ScreenConstants k = {};
			for (int c = 0; c < 4; ++c)
			{
				double x = (c & 1 ? t.x1 : t.x0) / w, y = (c & 2 ? t.y1 : t.y0) / h;
				k.pos[c][0] = (float)(x * 2.0 - 1.0); k.pos[c][1] = (float)(1.0 - y * 2.0); k.pos[c][2] = 0.5f; k.pos[c][3] = 1.0f;
				k.uv[c][0] = (float)x; k.uv[c][1] = (float)y;
			}
			k.lim[0] = (float)((t.x0 + 0.5) / w); k.lim[1] = (float)((t.y0 + 0.5) / h);
			k.lim[2] = (float)((t.x1 - 0.5) / w); k.lim[3] = (float)((t.y1 - 0.5) / h);
			k.fx[0] = 1.0f / (float)w; k.fx[1] = 1.0f / (float)h; k.fx[2] = sharp; k.fx[3] = lift;
			screen.Draw(ctx, rtv, w, h, src.srv, k, i == 0, true);
		}
		src.finished = true;
		of = &src; sharpen = sharp; contrast = lift; parts = now;
		return srv;
	}

	void Release() { SafeRelease(rtv); SafeRelease(srv); SafeRelease(tex); of = nullptr; }
};

// Same bit layout as the mod draws. Only used by the self test.
static double g_selfWide = 110.0, g_selfCant = 13.4; // self test: the mod's view for the headset being tried

static const double kTestTurned[3] = {-9.0, 4.0, 6.0}; // the self test's right wide view was drawn from here
static void StampTag(std::vector<uint32_t>& px, int width, const double a[3], double vfov, int seq, bool layered, bool uniform, int zoomEighths = 0)
{
	auto enc = [](double d) { return std::min(65535, std::max(0, (int)std::lround((d + 180.0) / 360.0 * 65535.0))); };
	int yaw = enc(a[0]), pit = enc(a[1]), rol = enc(a[2]), fov = (int)std::lround(vfov * 10.0), flags = (layered ? 5 : 1) + zoomEighths * 8;
	int turned[3] = {2047, 2047, 2047};
	if (layered) for (int i = 0; i < 3; ++i) turned[i] = (int)std::lround((kTestTurned[i] + 45.0) / 90.0 * 4094.0);
	int wide = layered ? (int)std::lround(g_selfWide * 10.0) : 0, cant = layered || uniform ? (int)std::lround(g_selfCant * 5.0) : 0, share = layered ? 76 : 0;
	bool v3 = layered || uniform;
	std::vector<int> bits;
	auto add = [&](int v, int n) { for (int i = n - 1; i >= 0; --i) bits.push_back((v >> i) & 1); };
	if (!v3) for (int& v : turned) v = 0;
	add(v3 ? 0xC9A : 0xC98, 12); add(yaw, 16); add(pit, 16); add(rol, 16); add(fov, 12);
	if (v3) { add(wide, 12); add(cant, 8); add(share, 8); }
	add(flags, 8); add(seq, 8);
	if (v3) for (int v : turned) add(v, 12);
	add(TagSum(yaw, pit, rol, fov, wide, cant, share, flags, seq, turned), 8);
	while (bits.size() % 3) bits.push_back(0);
	for (int i = 0; i < (int)bits.size() / 3; ++i)
	{
		uint32_t c = 0xFF000000u | (bits[i * 3] ? 0xFF0000u : 0) | (bits[i * 3 + 1] ? 0xFF00u : 0) | (bits[i * 3 + 2] ? 0xFFu : 0);
		for (int y = 0; y < TAG_H; ++y)
			for (int x = 0; x < TAG_CELL; ++x) px[(size_t)y * width + i * TAG_CELL + x] = c;
	}
}

// Self test: a world of lines every 10 degrees, drawn into the four tiles the way the mod's cameras would see it.
// Red lines = up/down, green lines = left/right, white cross = straight ahead. Sharp tiles are tinted.
// uniform = one picture per eye, turned outwards, instead of the four tiles.
static void MakeLayeredTest(std::vector<uint32_t>& p, int W, int H, double sharpFov, const double a[3], bool uniform)
{
	const double d2r = 3.14159265358979 / 180.0;
	FrameTag t; t.wideShare = 76 / 256.0;
	Quat head = AnglesToQuat(a[0], a[1], a[2]);
	p.assign((size_t)W * H, Px(255, 0, 255));
	for (int e = 0; e < 2; ++e)
		for (int layer = uniform ? 1 : 0; layer < 2; ++layer)
		{
			Tile r = layer ? SharpTile(t, e, W, H) : WideTile(t, e, W, H);
			if (uniform) { r.x0 = e * 0.5 * W; r.x1 = r.x0 + 0.5 * W; }
			double tv = std::tan((layer ? sharpFov : g_selfWide) * 0.5 * d2r), th = tv * (r.x1 - r.x0) / (r.y1 - r.y0);
			Quat turn; double c = layer && !uniform ? 0.0 : (e == 0 ? g_selfCant : -g_selfCant);
			turn.y = std::sin(c * d2r * 0.5); turn.w = std::cos(c * d2r * 0.5);
			for (int y = (int)std::ceil(r.y0); y < (int)r.y1; ++y)
				for (int x = (int)std::ceil(r.x0); x < (int)r.x1; ++x)
				{
					Vec3 v;
					v.x = ((x + 0.5 - r.x0) / (r.x1 - r.x0) * 2 - 1) * th;
					v.y = (1 - (y + 0.5 - r.y0) / (r.y1 - r.y0) * 2) * tv;
					v.z = -1;
					v = QRotate(turn, v);
					if (layer == 0 && e == 1) v = QRotate(AnglesToQuat(kTestTurned[0], kTestTurned[1], kTestTurned[2]), v);
					v = QRotate(head, v);
					double az = std::atan2(v.x, -v.z) / d2r, el = std::atan2(v.y, std::sqrt(v.x * v.x + v.z * v.z)) / d2r;
					auto line = [](double g) { return std::fabs(g - 10.0 * std::round(g / 10.0)) < 0.35; };
					uint32_t col = layer ? Px(40, 40, 70) : Px(60, 60, 60);
					if (line(az)) col = Px(230, 60, 60);
					if (line(el)) col = Px(60, 210, 60);
					if ((std::fabs(az) < 0.6 && std::fabs(el) < 5) || (std::fabs(el) < 0.6 && std::fabs(az) < 5)) col = Px(255, 255, 255);
					p[(size_t)y * W + x] = col;
				}
		}
}

// Reads the tag back from the graphics card without making it wait
struct TagReader
{
	ID3D11Texture2D* staging = nullptr;
	bool pending = false;
	int polls = 0;

	bool Init(ID3D11Device* dev)
	{
		D3D11_TEXTURE2D_DESC d = {};
		d.Width = TAG_W; d.Height = TAG_H; d.MipLevels = 1; d.ArraySize = 1;
		d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		d.SampleDesc.Count = 1;
		d.Usage = D3D11_USAGE_STAGING;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &staging));
	}

	void Request(ID3D11DeviceContext* ctx, ID3D11Texture2D* src, int x, int y)
	{
		D3D11_BOX box = {(UINT)x, (UINT)y, 0, (UINT)(x + TAG_W), (UINT)(y + TAG_H), 1};
		ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, src, 0, &box);
		ctx->Flush();
		pending = true;
		polls = 0;
	}

	// True once the answer is there
	bool Poll(ID3D11DeviceContext* ctx, FrameTag& tag)
	{
		D3D11_MAPPED_SUBRESOURCE m = {};
		HRESULT hr = ctx->Map(staging, 0, D3D11_MAP_READ, ++polls < 6 ? D3D11_MAP_FLAG_DO_NOT_WAIT : 0, &m);
		if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
			return false;
		pending = false;
		tag = FrameTag();
		if (SUCCEEDED(hr))
		{
			tag = DecodeTag((const uint8_t*)m.pData, m.RowPitch);
			ctx->Unmap(staging, 0);
		}
		return true;
	}

	void Release() { SafeRelease(staging); }
};

// -------------------------------------------------------------------------------------
// Desktop capture (DXGI Desktop Duplication)
// -------------------------------------------------------------------------------------
struct Capture
{
	ID3D11Device* dev = nullptr;
	ID3D11DeviceContext* ctx = nullptr;
	IDXGIOutput1* output = nullptr;
	IDXGIOutputDuplication* dup = nullptr;
	SourceTex pic[2];  // one is shown while the next one is being read
	int front = 0;
	TagReader reader;
	FrameTag tag;      // tag of the picture being shown
	int deskX = 0, deskY = 0, deskW = 0, deskH = 0;
	int cx = 0, cy = 0, cw = 0, ch = 0;
	DWORD lastRetry = 0;
	uint64_t frames = 0;
	bool everOk = false;

	bool Open()
	{
		SafeRelease(dup);
		HRESULT hr = output->DuplicateOutput(dev, &dup);
		if (FAILED(hr))
		{
			Log("Capture: DuplicateOutput failed (0x%08lX).%s", (unsigned long)hr,
				hr == E_ACCESSDENIED ? " Access denied - a secure desktop (UAC / lock screen) is showing." :
				hr == DXGI_ERROR_UNSUPPORTED ? " Not supported on this output/adapter." :
				hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE ? " Too many capture apps are running." : "");
			return false;
		}
		DXGI_OUTDUPL_DESC dd;
		dup->GetDesc(&dd);
		if (dd.ModeDesc.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
			Log("Capture: WARNING desktop format %d is not 8-bit BGRA. Turn Windows HDR off for this monitor.", (int)dd.ModeDesc.Format);
		if (dd.Rotation != DXGI_MODE_ROTATION_IDENTITY && dd.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED)
			Log("Capture: WARNING the monitor is rotated - the picture will be sideways.");
		if ((int)dd.ModeDesc.Width != deskW || (int)dd.ModeDesc.Height != deskH)
			Log("Capture: WARNING monitor resolution changed to %ux%u - restart the viewer.", dd.ModeDesc.Width, dd.ModeDesc.Height);
		return true;
	}

	bool Init(ID3D11Device* d, ID3D11DeviceContext* c, IDXGIAdapter1* adapter, const Config& cfg)
	{
		dev = d; ctx = c;
		IDXGIOutput* out = nullptr;
		if (FAILED(adapter->EnumOutputs((UINT)cfg.monitor, &out)))
		{
			Log("Capture: ERROR monitor %d is not connected to the headset's graphics card.", cfg.monitor);
			return false;
		}
		DXGI_OUTPUT_DESC od;
		out->GetDesc(&od);
		HRESULT hr = out->QueryInterface(__uuidof(IDXGIOutput1), (void**)&output);
		out->Release();
		if (FAILED(hr))
			return false;
		deskX = od.DesktopCoordinates.left; deskY = od.DesktopCoordinates.top;
		deskW = od.DesktopCoordinates.right - od.DesktopCoordinates.left;
		deskH = od.DesktopCoordinates.bottom - od.DesktopCoordinates.top;
		cx = cfg.crop_x; cy = cfg.crop_y;
		cw = cfg.crop_w > 0 ? cfg.crop_w : deskW - cx;
		ch = cfg.crop_h > 0 ? cfg.crop_h : deskH - cy;
		if (cx < 0 || cy < 0 || cw <= 0 || ch <= 0 || cx + cw > deskW || cy + ch > deskH)
		{
			Log("Capture: ERROR crop rectangle is outside the %dx%d monitor - using the whole monitor.", deskW, deskH);
			cx = cy = 0; cw = deskW; ch = deskH;
		}
		cw &= ~1; // even width so the two halves match exactly
		Log("Capture: monitor %d (%s) %dx%d, capturing %dx%d at %d,%d", cfg.monitor, Narrow(od.DeviceName).c_str(),
			deskW, deskH, cw, ch, cx, cy);
		if (!pic[0].Create(dev, cw, ch, nullptr) || !pic[1].Create(dev, cw, ch, nullptr) || !reader.Init(dev))
		{
			Log("Capture: ERROR cannot create the capture texture.");
			return false;
		}
		if (!Open())
			return false;
		everOk = true;
		return true;
	}

	SourceTex& Picture() { return pic[front]; }

	// Where the mouse pointer is in the picture, 0 to 1 across and down. Windows leaves it out of the captured picture.
	// False while the game hides it or it is on another monitor
	bool Pointer(float& u, float& v) const
	{
		CURSORINFO ci = {};
		ci.cbSize = sizeof ci;
		if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING))
			return false;
		u = (ci.ptScreenPos.x - deskX - cx + 0.5f) / cw;
		v = (ci.ptScreenPos.y - deskY - cy + 0.5f) / ch;
		return u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f;
	}

	// Shows the newest desktop picture together with its tag. Returns true when a new one went up. Never blocks.
	bool Update()
	{
		bool fresh = false;
		if (reader.pending)
		{
			if (!reader.Poll(ctx, tag))
				return false;
			front = 1 - front;
			++frames;
			fresh = true;
		}
		Fetch();
		return fresh;
	}

	void Fetch()
	{
		if (!dup)
		{
			DWORD now = GetTickCount();
			if (now - lastRetry > 1000)
			{
				lastRetry = now;
				if (Open()) Log("Capture: resumed.");
			}
			return;
		}
		DXGI_OUTDUPL_FRAME_INFO info;
		IDXGIResource* res = nullptr;
		HRESULT hr = dup->AcquireNextFrame(0, &info, &res);
		if (hr == DXGI_ERROR_WAIT_TIMEOUT)
			return;
		if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL)
		{
			Log("Capture: lost (mode change, full-screen switch or secure desktop) - retrying.");
			SafeRelease(dup);
			lastRetry = GetTickCount();
			return;
		}
		if (FAILED(hr))
			return;
		if (info.LastPresentTime.QuadPart != 0)
		{
			ID3D11Texture2D* tex = nullptr;
			if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)))
			{
				D3D11_TEXTURE2D_DESC td;
				tex->GetDesc(&td);
				int w = std::min(cw, (int)td.Width - cx), h = std::min(ch, (int)td.Height - cy);
				if (w > 0 && h > 0)
				{
					D3D11_BOX box = {(UINT)cx, (UINT)cy, 0, (UINT)(cx + w), (UINT)(cy + h), 1};
					ID3D11Texture2D* back = pic[1 - front].tex;
					ctx->CopySubresourceRegion(back, 0, 0, 0, 0, tex, 0, &box);
					pic[1 - front].small = pic[1 - front].finished = false;
					reader.Request(ctx, back, 0, 0);
				}
				tex->Release();
			}
		}
		res->Release();
		dup->ReleaseFrame();
	}

	void Release()
	{
		SafeRelease(dup);
		SafeRelease(output);
		pic[0].Release();
		pic[1].Release();
		reader.Release();
	}
};

// -------------------------------------------------------------------------------------
// Swapchain
// -------------------------------------------------------------------------------------
struct Swapchain
{
	XrSwapchain handle = XR_NULL_HANDLE;
	std::vector<ID3D11Texture2D*> images;
	std::vector<ID3D11RenderTargetView*> rtvs;
	int w = 0, h = 0;
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;

	bool Create(XrSession session, ID3D11Device* dev, DXGI_FORMAT fmt, int width, int height)
	{
		w = width; h = height; format = fmt;
		XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
		ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
		ci.format = (int64_t)fmt;
		ci.sampleCount = 1;
		ci.width = (uint32_t)width;
		ci.height = (uint32_t)height;
		ci.faceCount = 1;
		ci.arraySize = 1;
		ci.mipCount = 1;
		XR_CHECK(xrCreateSwapchain(session, &ci, &handle));
		uint32_t n = 0;
		XR_CHECK(xrEnumerateSwapchainImages(handle, 0, &n, nullptr));
		std::vector<XrSwapchainImageD3D11KHR> imgs(n, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
		XR_CHECK(xrEnumerateSwapchainImages(handle, n, &n, (XrSwapchainImageBaseHeader*)imgs.data()));
		for (auto& im : imgs)
		{
			images.push_back(im.texture);
			D3D11_RENDER_TARGET_VIEW_DESC rd = {};
			rd.Format = fmt;
			rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
			ID3D11RenderTargetView* rtv = nullptr;
			HRESULT hr = dev->CreateRenderTargetView(im.texture, &rd, &rtv);
			if (FAILED(hr))
			{
				D3D11_TEXTURE2D_DESC td;
				im.texture->GetDesc(&td);
				Log("ERROR: cannot draw into the headset image (0x%08lX, texture format %d, bind flags 0x%X).",
					(unsigned long)hr, (int)td.Format, td.BindFlags);
				return false;
			}
			rtvs.push_back(rtv);
		}
		return true;
	}

	// Returns the acquired image index or -1
	int Acquire()
	{
		uint32_t idx = 0;
		XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
		if (XR_FAILED(xrAcquireSwapchainImage(handle, &ai, &idx)))
			return -1;
		XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
		wi.timeout = XR_INFINITE_DURATION;
		if (XR_FAILED(xrWaitSwapchainImage(handle, &wi)))
			return -1;
		return (int)idx;
	}

	void ReleaseImage()
	{
		XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
		xrReleaseSwapchainImage(handle, &ri);
	}

	void Destroy()
	{
		for (auto*& r : rtvs) SafeRelease(r);
		rtvs.clear();
		images.clear();
		if (handle != XR_NULL_HANDLE) xrDestroySwapchain(handle);
		handle = XR_NULL_HANDLE;
	}
};

// -------------------------------------------------------------------------------------
// Hotkeys (Ctrl + Alt + key, polled - no keyboard hook)
// -------------------------------------------------------------------------------------
// -------------------------------------------------------------------------------------
// Pilot view: a normal window with a flat picture of what the pilot sees, for OBS.
// The window has its own thread, so dragging it cannot stop the headset picture.
// -------------------------------------------------------------------------------------
struct PilotView
{
	HANDLE thread = nullptr;
	volatile HWND hwnd = nullptr;
	volatile LONG closed = 0;           // the user closed the window
	RECT place = {};
	IDXGISwapChain1* chain = nullptr;
	ID3D11RenderTargetView* rtv = nullptr;
	int w = 0, h = 0;
	double yaw = 0, pitch = 0, roll = 0; // where its camera points now
	bool aimed = false;
	DWORD aimedAt = 0;

	static LRESULT CALLBACK Proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
	{
		PilotView* self = (PilotView*)GetWindowLongPtrW(wnd, GWLP_USERDATA);
		if (msg == WM_CLOSE)
		{
			if (self) InterlockedExchange(&self->closed, 1); // the main thread closes it, the picture may be in use
			return 0;
		}
		if (msg == WM_APP) { DestroyWindow(wnd); return 0; }
		if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
		if (msg == WM_ERASEBKGND) return 1;
		return DefWindowProcW(wnd, msg, wp, lp);
	}

	static DWORD WINAPI Thread(void* arg)
	{
		PilotView* self = (PilotView*)arg;
		WNDCLASSEXW wc = {sizeof wc};
		wc.lpfnWndProc = Proc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
		wc.lpszClassName = L"PCVR_PilotView";
		RegisterClassExW(&wc);
		// Shown without taking the keyboard away from the game
		HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"PCVR Pilot View", WS_OVERLAPPEDWINDOW, self->place.left, self->place.top,
			self->place.right - self->place.left, self->place.bottom - self->place.top, nullptr, nullptr, wc.hInstance, nullptr);
		if (wnd)
		{
			SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)self);
			ShowWindow(wnd, SW_SHOWNOACTIVATE);
		}
		else InterlockedExchange(&self->closed, 1);
		self->hwnd = wnd;
		MSG msg;
		while (wnd && GetMessageW(&msg, nullptr, 0, 0) > 0)
		{
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		return 0;
	}

	struct Search { RECT game; RECT work; LONGLONG area; };
	static BOOL CALLBACK OnMonitor(HMONITOR mon, HDC, LPRECT, LPARAM lp)
	{
		Search* s = (Search*)lp;
		MONITORINFO mi = {sizeof mi};
		if (!GetMonitorInfoW(mon, &mi)) return TRUE;
		RECT common;
		LONGLONG area = (LONGLONG)(mi.rcWork.right - mi.rcWork.left) * (mi.rcWork.bottom - mi.rcWork.top);
		if (!IntersectRect(&common, &mi.rcMonitor, &s->game) && area > s->area) { s->area = area; s->work = mi.rcWork; }
		return TRUE;
	}

	// game = the monitor that is being captured
	bool Open(ID3D11Device* dev, const Config& cfg, const RECT& game)
	{
		Search s = {game, {}, 0};
		EnumDisplayMonitors(nullptr, nullptr, OnMonitor, (LPARAM)&s);
		if (s.area == 0)
		{
			Log("PLEASE: The stream view needs a second monitor. On the game's own monitor it would cover the picture.");
			return false;
		}
		int areaW = s.work.right - s.work.left, areaH = s.work.bottom - s.work.top;
		RECT frame = {0, 0, 0, 0};
		AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
		int frameW = frame.right - frame.left, frameH = frame.bottom - frame.top;
		int cw = std::min(cfg.stream_width, std::min(areaW - frameW, (areaH - frameH) * 16 / 9));
		int ch = cw * 9 / 16;
		place.left = s.work.left + (areaW - cw - frameW) / 2;
		place.top = s.work.top + (areaH - ch - frameH) / 2;
		place.right = place.left + cw + frameW;
		place.bottom = place.top + ch + frameH;

		hwnd = nullptr; closed = 0; aimed = false;
		thread = CreateThread(nullptr, 0, Thread, this, 0, nullptr);
		for (int i = 0; thread && !hwnd && !closed && i < 200; ++i) Sleep(5);
		if (!hwnd) { Log("Pilot view: the window could not be opened."); Close(); return false; }

		IDXGIDevice* dd = nullptr; IDXGIAdapter* ad = nullptr; IDXGIFactory2* fac = nullptr;
		if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dd)) && SUCCEEDED(dd->GetAdapter(&ad)) &&
			SUCCEEDED(ad->GetParent(__uuidof(IDXGIFactory2), (void**)&fac)))
		{
			DXGI_SWAP_CHAIN_DESC1 d = {};
			d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			d.SampleDesc.Count = 1;
			d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			d.BufferCount = 3;
			d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			d.Scaling = DXGI_SCALING_STRETCH;
			if (FAILED(fac->CreateSwapChainForHwnd(dev, hwnd, &d, nullptr, nullptr, &chain))) chain = nullptr;
			else fac->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
		}
		SafeRelease(fac); SafeRelease(ad); SafeRelease(dd);
		if (!chain) { Log("Pilot view: cannot set up drawing."); Close(); return false; }
		// Black until the first picture arrives (an empty window would be white, and people may already be watching)
		if (Prepare(dev))
		{
			ID3D11DeviceContext* ctx = nullptr;
			dev->GetImmediateContext(&ctx);
			const float black[4] = {0, 0, 0, 1};
			if (ctx) ctx->ClearRenderTargetView(rtv, black);
			SafeRelease(ctx);
			Show();
		}
		Log("Pilot view: open, %dx%d. In OBS add a Window Capture of \"PCVR Pilot View\".", cw, ch);
		return true;
	}

	bool IsOpen() const { return chain != nullptr; }

	// Makes the picture as large as the window. false = nothing to draw on (minimised)
	bool Prepare(ID3D11Device* dev)
	{
		RECT r;
		if (!GetClientRect(hwnd, &r) || r.right < 16 || r.bottom < 16) return false;
		if (rtv && r.right == w && r.bottom == h) return true;
		SafeRelease(rtv);
		if (FAILED(chain->ResizeBuffers(0, r.right, r.bottom, DXGI_FORMAT_UNKNOWN, 0))) return false;
		w = r.right; h = r.bottom;
		ID3D11Texture2D* back = nullptr;
		if (FAILED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back))) return false;
		D3D11_RENDER_TARGET_VIEW_DESC rd = {};
		rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
		rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
		HRESULT hr = dev->CreateRenderTargetView(back, &rd, &rtv);
		SafeRelease(back);
		return SUCCEEDED(hr);
	}

	// Follows the head softly. It never falls more than a few degrees behind, or the picture's edge would come into view
	void Aim(const FrameTag& tag, const Config& cfg)
	{
		DWORD now = GetTickCount();
		double dt = std::min(0.2, (now - aimedAt) / 1000.0), k = 1.0;
		aimedAt = now;
		if (aimed && cfg.stream_smooth > 0) k = 1.0 - std::exp(-dt / (0.35 * cfg.stream_smooth));
		aimed = true;
		auto follow = [&](double& a, double target)
		{
			double d = target - a;
			if (d > 180.0) d -= 360.0;
			if (d < -180.0) d += 360.0;
			double left = std::max(-5.0, std::min(5.0, d * (1.0 - k)));
			a = target - left;
		};
		follow(yaw, tag.yaw);
		follow(pitch, tag.pitch);
		follow(roll, cfg.stream_level ? 0.0 : tag.roll);
	}

	void Show() { chain->Present(0, DXGI_PRESENT_DO_NOT_WAIT); }

	void Close()
	{
		SafeRelease(rtv);
		SafeRelease(chain);
		w = h = 0;
		if (hwnd) PostMessageW(hwnd, WM_APP, 0, 0);
		if (thread) { WaitForSingleObject(thread, 2000); CloseHandle(thread); }
		thread = nullptr;
		hwnd = nullptr;
		closed = 0;
	}
};

struct Keys
{
	bool prev[256] = {};
	bool Pressed(int vk)
	{
		bool mods = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000);
		bool down = mods && (GetAsyncKeyState(vk) & 0x8000);
		bool edge = down && !prev[vk];
		prev[vk] = down;
		return edge;
	}
};

// -------------------------------------------------------------------------------------
// What this headset shows, for the VR mod (headset.cfg in the game's profile folder)
// -------------------------------------------------------------------------------------
struct HeadsetShape
{
	double outward = 0, inward = 0, height = 0; // degrees from straight ahead, larger one of the two eyes
	double turn = 0;                            // degrees the panels are turned outwards
	double ipd = 0;                             // metres
};

static HeadsetShape MeasureHeadset(const XrView view[2], const Quat turned[2], double ipd)
{
	const double r2d = 180.0 / 3.14159265358979;
	HeadsetShape s;
	s.ipd = ipd;
	for (int e = 0; e < 2; ++e)
	{
		// Edges of the panel as seen from the head, so a panel that is turned outwards counts with its turn
		auto yaw = [&](double angle) {
			Vec3 d; d.x = std::tan(angle); d.z = -1.0;
			d = QRotate(turned[e], d);
			return std::atan2(d.x, -d.z) * r2d;
		};
		double left = -yaw(view[e].fov.angleLeft), right = yaw(view[e].fov.angleRight);
		s.outward = std::max(s.outward, e == 0 ? left : right);
		s.inward = std::max(s.inward, e == 0 ? right : left);
		s.height = std::max(s.height, std::max(std::fabs(view[e].fov.angleUp), std::fabs(view[e].fov.angleDown)) * r2d);
		Vec3 f; f.z = -1.0;
		f = QRotate(turned[e], f);
		s.turn = std::max(s.turn, std::atan2(e == 0 ? -f.x : f.x, -f.z) * r2d);
	}
	return s;
}

static std::wstring GameProfile(const Config& cfg)
{
	if (!cfg.game_profile.empty()) return Widen(cfg.game_profile);
	PWSTR docs = nullptr;
	std::wstring p;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) p = std::wstring(docs) + L"\\My Games\\ArmaReforger\\profile";
	if (docs) CoTaskMemFree(docs);
	return p;
}

// Eye image size at which a point of the game's picture gets a point of its own in the middle of the view. Larger only costs
// memory, smaller throws detail away. The sharp middle's angle is a share of what the headset shows, set in the VR mod
static double EyeScale(const Config& cfg, int pictureH, const XrFovf& fov, int fullH)
{
	const double r2d = 180.0 / 3.14159265358979;
	double up = std::tan(fov.angleUp), down = std::tan(fov.angleDown), shown = 2.0 * std::max(std::fabs(fov.angleUp), std::fabs(fov.angleDown)) * r2d;
	if (!(up - down > 0.2) || fullH <= 0) return 0.7;
	double middle = 87.0;
	bool soft = true;
	if (FILE* f = _wfopen((GameProfile(cfg) + L"\\PalehorseVR\\settings.cfg").c_str(), L"rb"))
	{
		char line[512];
		while (fgets(line, sizeof line, f))
		{
			if (!strncmp(line, "centre_fov=", 11)) middle = std::min(110.0, std::max(30.0, atof(line + 11)));
			else if (!strncmp(line, "sharp_centre=", 13)) soft = atoi(line + 13) != 0;
		}
		fclose(f);
	}
	double angle = std::min(150.0, soft ? middle / 116.0 * shown : shown + 6.0);
	double drawn = pictureH / (2.0 * std::tan(angle * 0.5 / r2d)), whole = fullH / (up - down);
	return std::min(1.0, std::max(0.6, drawn / whole));
}

static void WriteHeadsetFile(const HeadsetShape& s, const char* name, const Config& cfg)
{
	std::wstring dir = GameProfile(cfg);
	DWORD at = dir.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(dir.c_str());
	if (at == INVALID_FILE_ATTRIBUTES || !(at & FILE_ATTRIBUTE_DIRECTORY))
	{
		Log("The game's profile folder was not found, so headset.cfg was not written. The VR mod then uses the values in its settings.cfg.");
		return;
	}
	dir += L"\\PalehorseVR";
	CreateDirectoryW(dir.c_str(), nullptr);
	std::string clean;
	for (const char* c = name; *c; ++c) if ((unsigned char)*c >= 32 && *c != '=') clean += *c;
	char text[1024];
	int n = snprintf(text, sizeof text,
		"# Written by PCVR Viewer each time it starts: what this headset shows. The VR mod reads it when 3D goes on.\r\n"
		"# Degrees each eye sees to the outside, to the nose, and up or down. Eye distance in metres.\r\n"
		"headset=%s\r\noutward=%.2f\r\ninward=%.2f\r\nheight=%.2f\r\nipd=%.4f\r\n"
		"# Metres of head movement at the full value of the game's tracking input\r\n"
		"head_range=%.3f\r\n",
		clean.c_str(), s.outward, s.inward, s.height, s.ipd, cfg.send_pose ? 20.0 / cfg.translation_scale : 0.0);
	FILE* f = _wfopen((dir + L"\\headset.cfg").c_str(), L"wb");
	if (!f) { Log("headset.cfg could not be written."); return; }
	fwrite(text, 1, (size_t)std::min(n, (int)sizeof text - 1), f);
	fclose(f);
	Log("Told the VR mod about this headset (headset.cfg).");
}

// -------------------------------------------------------------------------------------
// Hand controllers. Their position and buttons go to the VR mod through a small file in the game's profile folder,
// which the mod reads with the game's own file functions. 32 numbers (float), always written in one go:
//   0 = 9801, 1 = counter, 2 = tracked (1 left, 2 right), 3-5 = head position,
//   then for the left hand from 6 and for the right hand from 18: position (3), direction it points in (yaw, pitch, roll),
//   trigger, grip, stick to the right, stick up, buttons (1 = A, 2 = B, 4 = stick pressed), unused, and at 31 the counter again.
// Metres and degrees, from the point and the direction of the last recentre, signs as for the head: right, up, backwards.
// -------------------------------------------------------------------------------------
static void QuatToAngles(const Quat& q, double a[3])
{
	double m[3][3];
	QToMatrix(q, m);
	const double r2d = 180.0 / 3.14159265358979;
	a[0] = std::atan2(m[2][0], m[0][0]) * r2d;
	a[1] = std::atan2(-m[1][2], m[1][1]) * r2d;
	a[2] = std::asin(std::max(-1.0, std::min(1.0, m[1][0]))) * r2d;
}

struct Hands
{
	XrActionSet set = XR_NULL_HANDLE;
	XrAction aim = XR_NULL_HANDLE, grip = XR_NULL_HANDLE, trigger = XR_NULL_HANDLE, squeeze = XR_NULL_HANDLE, stick = XR_NULL_HANDLE;
	XrAction press = XR_NULL_HANDLE, a = XR_NULL_HANDLE, b = XR_NULL_HANDLE;
	XrPath side[2] = {};
	XrSpace aimSpace[2] = {}, gripSpace[2] = {};
	std::wstring path;
	float out[32] = {};
	int count = 0, written = 0, tracked = 0;
	bool ready = false, seen[2] = {};

	static XrPath Path(const char* text) { XrPath p = XR_NULL_PATH; xrStringToPath(g_instance, text, &p); return p; }

	bool Action(XrAction& to, const char* name, const char* shown, XrActionType type)
	{
		XrActionCreateInfo i = {XR_TYPE_ACTION_CREATE_INFO};
		strncpy(i.actionName, name, sizeof i.actionName - 1);
		strncpy(i.localizedActionName, shown, sizeof i.localizedActionName - 1);
		i.actionType = type; i.countSubactionPaths = 2; i.subactionPaths = side;
		return XR_SUCCEEDED(xrCreateAction(set, &i, &to));
	}

	// Without controllers everything else still works, so nothing here ends the program
	bool Init(XrSession session)
	{
		XrActionSetCreateInfo si = {XR_TYPE_ACTION_SET_CREATE_INFO};
		strcpy(si.actionSetName, "hands"); strcpy(si.localizedActionSetName, "Hands");
		side[0] = Path("/user/hand/left"); side[1] = Path("/user/hand/right");
		if (XR_FAILED(xrCreateActionSet(g_instance, &si, &set)) ||
			!Action(aim, "aim", "Pointing direction", XR_ACTION_TYPE_POSE_INPUT) || !Action(grip, "grip", "Hand", XR_ACTION_TYPE_POSE_INPUT) ||
			!Action(trigger, "trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT) || !Action(squeeze, "squeeze", "Grip", XR_ACTION_TYPE_FLOAT_INPUT) ||
			!Action(stick, "stick", "Stick", XR_ACTION_TYPE_VECTOR2F_INPUT) || !Action(press, "press", "Stick pressed", XR_ACTION_TYPE_BOOLEAN_INPUT) ||
			!Action(a, "a", "Button A", XR_ACTION_TYPE_BOOLEAN_INPUT) || !Action(b, "b", "Button B", XR_ACTION_TYPE_BOOLEAN_INPUT))
			{ Log("Controllers: could not be set up, going on without them."); return false; }

		struct Bind { XrAction action; const char* left; const char* right; };
		struct Kind { const char* profile; std::vector<Bind> binds; };
		const Bind pose1 = {aim, "aim/pose", "aim/pose"}, pose2 = {grip, "grip/pose", "grip/pose"}, pull = {trigger, "trigger/value", "trigger/value"},
			hold = {squeeze, "squeeze/value", "squeeze/value"}, move = {stick, "thumbstick", "thumbstick"}, down = {press, "thumbstick/click", "thumbstick/click"};
		const Kind kinds[] = {
			{"/interaction_profiles/valve/index_controller", {pose1, pose2, pull, hold, move, down, {a, "a/click", "a/click"}, {b, "b/click", "b/click"}}},
			{"/interaction_profiles/oculus/touch_controller", {pose1, pose2, pull, hold, move, down, {a, "x/click", "a/click"}, {b, "y/click", "b/click"}}},
			{"/interaction_profiles/htc/vive_controller", {pose1, pose2, pull, {squeeze, "squeeze/click", "squeeze/click"}, {stick, "trackpad", "trackpad"},
				{press, "trackpad/click", "trackpad/click"}, {b, "menu/click", "menu/click"}}},
			{"/interaction_profiles/khr/simple_controller", {pose1, pose2, {trigger, "select/click", "select/click"}, {b, "menu/click", "menu/click"}}}};
		int known = 0;
		for (const Kind& k : kinds)
		{
			std::vector<XrActionSuggestedBinding> all;
			for (const Bind& x : k.binds)
			{
				all.push_back({x.action, Path((std::string("/user/hand/left/input/") + x.left).c_str())});
				all.push_back({x.action, Path((std::string("/user/hand/right/input/") + x.right).c_str())});
			}
			XrInteractionProfileSuggestedBinding s = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
			s.interactionProfile = Path(k.profile); s.countSuggestedBindings = (uint32_t)all.size(); s.suggestedBindings = all.data();
			XrResult r = xrSuggestInteractionProfileBindings(g_instance, &s);
			if (XR_SUCCEEDED(r)) ++known;
			else Log("Controllers: the headset software does not take %s (%s).", k.profile, XrStr(r).c_str());
		}
		XrSessionActionSetsAttachInfo at = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
		at.countActionSets = 1; at.actionSets = &set;
		if (known == 0 || XR_FAILED(xrAttachSessionActionSets(session, &at))) { Log("Controllers: not available, going on without them."); return false; }
		for (int h = 0; h < 2; ++h)
		{
			XrActionSpaceCreateInfo c = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
			c.poseInActionSpace.orientation.w = 1.0f; c.subactionPath = side[h];
			c.action = aim;
			if (XR_FAILED(xrCreateActionSpace(session, &c, &aimSpace[h]))) return false;
			c.action = grip;
			if (XR_FAILED(xrCreateActionSpace(session, &c, &gripSpace[h]))) return false;
		}
		ready = true;
		return true;
	}

	void OpenFile(const std::wstring& profile)
	{
		DWORD at = profile.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(profile.c_str());
		if (at == INVALID_FILE_ATTRIBUTES || !(at & FILE_ATTRIBUTE_DIRECTORY)) return;
		CreateDirectoryW((profile + L"\\PalehorseVR").c_str(), nullptr);
		path = profile + L"\\PalehorseVR\\hands.cfg";
		if (!WriteOnce(true)) Log("Controllers: hands.cfg could not be written.");
	}

	// Open only for the moment of writing: the game cannot open a file for reading that another program holds open for
	// writing. If the game reads right now, this update is left out and the next one follows in a hundredth of a second.
	// "Temporary" keeps it in memory, so 90 updates a second do not wear out the disk
	bool WriteOnce(bool fresh)
	{
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
			fresh ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
		if (file == INVALID_HANDLE_VALUE) return false;
		DWORD n = 0;
		bool ok = WriteFile(file, out, sizeof out, &n, nullptr) && n == sizeof out;
		CloseHandle(file);
		return ok;
	}

	void Send()
	{
		if (path.empty() || (tracked == 0 && written == 0)) return;
		count = (count + 1) & 0xFFFF;
		out[0] = 9801.0f; out[1] = out[31] = (float)count; out[2] = (float)tracked;
		if (WriteOnce(false)) written = tracked;
	}

	void Update(XrSession session, XrSpace room, XrTime when, const Quat& refQ, const Vec3& refP, const Vec3& headPos)
	{
		if (!ready) return;
		XrActiveActionSet active = {set, XR_NULL_PATH};
		XrActionsSyncInfo sync = {XR_TYPE_ACTIONS_SYNC_INFO};
		sync.countActiveActionSets = 1; sync.activeActionSets = &active;
		tracked = 0;
		if (xrSyncActions(session, &sync) == XR_SUCCESS) // another answer = the headset is showing something else
			for (int h = 0; h < 2; ++h) Read(session, room, when, refQ, refP, h);
		out[3] = (float)headPos.x; out[4] = (float)headPos.y; out[5] = (float)headPos.z;
		Send();
	}

	void Read(XrSession session, XrSpace room, XrTime when, const Quat& refQ, const Vec3& refP, int h)
	{
		const XrSpaceLocationFlags need = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
		XrSpaceLocation where = {XR_TYPE_SPACE_LOCATION}, points = {XR_TYPE_SPACE_LOCATION};
		if (XR_FAILED(xrLocateSpace(gripSpace[h], room, when, &where)) || (where.locationFlags & need) != need) return;
		if (XR_FAILED(xrLocateSpace(aimSpace[h], room, when, &points)) || (points.locationFlags & need) != need) return;
		float* o = out + 6 + h * 12;
		Vec3 d; d.x = where.pose.position.x - refP.x; d.y = where.pose.position.y - refP.y; d.z = where.pose.position.z - refP.z;
		d = QRotate(QConj(refQ), d);
		Quat q; q.x = points.pose.orientation.x; q.y = points.pose.orientation.y; q.z = points.pose.orientation.z; q.w = points.pose.orientation.w;
		double angles[3];
		QuatToAngles(QMul(QConj(refQ), q), angles);
		o[0] = (float)d.x; o[1] = (float)d.y; o[2] = (float)d.z;
		for (int i = 0; i < 3; ++i) o[3 + i] = (float)angles[i];

		XrActionStateGetInfo g = {XR_TYPE_ACTION_STATE_GET_INFO};
		g.subactionPath = side[h];
		auto number = [&](XrAction what) { XrActionStateFloat s = {XR_TYPE_ACTION_STATE_FLOAT}; g.action = what; return XR_SUCCEEDED(xrGetActionStateFloat(session, &g, &s)) && s.isActive ? s.currentState : 0.0f; };
		auto button = [&](XrAction what) { XrActionStateBoolean s = {XR_TYPE_ACTION_STATE_BOOLEAN}; g.action = what; return XR_SUCCEEDED(xrGetActionStateBoolean(session, &g, &s)) && s.isActive && s.currentState; };
		o[6] = number(trigger); o[7] = number(squeeze);
		XrActionStateVector2f v = {XR_TYPE_ACTION_STATE_VECTOR2F};
		g.action = stick;
		bool have = XR_SUCCEEDED(xrGetActionStateVector2f(session, &g, &v)) && v.isActive;
		o[8] = have ? v.currentState.x : 0.0f; o[9] = have ? v.currentState.y : 0.0f;
		o[10] = (float)((button(a) ? 1 : 0) + (button(b) ? 2 : 0) + (button(press) ? 4 : 0));
		tracked |= 1 << h;
		if (!seen[h])
		{
			seen[h] = true;
			XrInteractionProfileState p = {XR_TYPE_INTERACTION_PROFILE_STATE};
			char name[XR_MAX_PATH_LENGTH] = "unknown";
			uint32_t n = 0;
			if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(session, side[h], &p)) && p.interactionProfile != XR_NULL_PATH)
				xrPathToString(g_instance, p.interactionProfile, sizeof name, &n, name);
			Log("Controllers: %s hand found (%s).", h == 0 ? "left" : "right", name);
		}
	}

	// Tells the mod that there are no hands any more
	void Close()
	{
		tracked = 0;
		Send();
	}
};

// The game reads half a metre each way and no more. Whoever stands up or moves the chair further than that would lean without
// effect from then on. So after a second out there the place counts as the new middle. That is a jump for the mod, which knows
// a jump is no head movement and leaves the view where it is.
struct PlaceFollower
{
	Vec3 middle;
	DWORD since = 0;

	Vec3 Sent(const Vec3& head, double range, DWORD now)
	{
		Vec3 d; d.x = head.x - middle.x; d.y = head.y - middle.y; d.z = head.z - middle.z;
		if (std::max(std::fabs(d.x), std::max(std::fabs(d.y), std::fabs(d.z))) < range * 0.9) { since = 0; return d; }
		if (!since) since = now ? now : 1;
		if (now - since < 1000) return d;
		since = 0; middle = head;
		Log("The head moved more than a lean away from the centre: its new place is the middle now.");
		return Vec3();
	}
};

static volatile bool g_quit = false, g_finished = false;
static BOOL WINAPI CtrlHandler(DWORD what)
{
	g_quit = true;
	// Windows ends the program as soon as this returns when its window is closed: leave time to put the monitor back
	if (what != CTRL_C_EVENT && what != CTRL_BREAK_EVENT)
		for (int i = 0; i < 45 && !g_finished; ++i) Sleep(100);
	return TRUE;
}

static void PrintHelp()
{
	Log("Usage: PCVR_Viewer.exe [--mode test|flat|sbs] [--config file.ini]");
	Log("Hotkeys (hold Ctrl + Alt):");
	Log("  M            next mode (flat -> sbs -> test)");
	Log("  Up / Down    screen further / closer");
	Log("  Left / Right picture smaller / larger (vertical angle)");
	Log("  S            swap eyes");
	Log("  H            half / full SBS layout");
	Log("  R            recentre: straight ahead is where you look now");
	Log("  T            steady picture on / off");
	Log("  O            pilot view window for OBS on / off");
	Log("  P            pause / resume sending head pose");
	Log("  V            layer space local / view (try it if the picture shakes when you turn your head)");
	Log("  Q            quit");
}

// -------------------------------------------------------------------------------------
// Main
// -------------------------------------------------------------------------------------
int main()
{
	int argc = 0;
	wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	std::wstring dir = ExeDir();
	g_log = _wfopen((dir + L"\\PCVR_Viewer.log").c_str(), L"w");
	SetConsoleCtrlHandler(CtrlHandler, TRUE);
	SetConsoleTitleW(L"PCVR Viewer - PALEHORSE");

	// Per-monitor DPI awareness so the desktop is captured at its real resolution
	{
		HMODULE u32 = GetModuleHandleW(L"user32.dll");
		typedef BOOL(WINAPI * PFN_SetCtx)(HANDLE);
		auto setCtx = u32 ? (PFN_SetCtx)GetProcAddress(u32, "SetProcessDpiAwarenessContext") : nullptr;
		if (!setCtx || !setCtx((HANDLE)-4 /* PER_MONITOR_AWARE_V2 */))
			SetProcessDPIAware();
	}

	if (g_link.Open(true))
	{
		if (g_link.existed && g_link.Alive() && g_link.d->pid != (LONG)GetCurrentProcessId() && g_link.d->state != 0)
		{
			g_link.Close(); // leave the other one's state alone
			Log("PCVR Viewer is already running. Close the other one first.");
			if (g_log) fclose(g_log);
			Sleep(3000);
			return 1;
		}
		CvrShared& d = *g_link.d;
		memset((void*)&d, 0, sizeof d);
		d.magic = PCVR_SHARED_MAGIC; d.size = sizeof d; d.pid = (LONG)GetCurrentProcessId();
		d.alive = (LONG)GetTickCount(); d.state = PCVR_STARTING;
		SetText(d.version, sizeof d.version, PCVR_VERSION);
	}
	Log("PCVR Viewer %s - PALEHORSE", PCVR_VERSION);

	std::wstring iniPath = dir + L"\\PCVR_Viewer.ini";
	int modeArg = -1;
	bool selfTest = false;     // draws a frame tag into the test image and runs it through the normal picture path
	double selfAngles[3] = {};
	bool selfLayered = false;
	bool selfUniform = false;
	double selfUniFov = 120.0;
	bool selfPilot = false;    // opens the pilot view even with one monitor
	bool selfShape = false;    // self test that also writes headset.cfg
	bool fromWindow = false;   // started by PCVR Control: no questions on the console
	for (int i = 1; i < argc; ++i)
	{
		std::wstring a = argv[i];
		if ((a == L"--mode" || a == L"-m") && i + 1 < argc) modeArg = ParseMode(Narrow(argv[++i]), -1);
		else if (a == L"--config" && i + 1 < argc) iniPath = argv[++i];
		else if (a == L"--layered") selfLayered = true;
		else if (a == L"--uniform") selfUniform = true;
		else if (a == L"--pilot") selfPilot = true;
		else if (a == L"--window") fromWindow = true;
		else if (a == L"--shape") selfShape = true;
		else if (a == L"--wide" && i + 2 < argc) { g_selfWide = selfUniFov = _wtof(argv[++i]); g_selfCant = _wtof(argv[++i]); }
		else if (a == L"--selftest" && i + 3 < argc)
		{
			selfTest = true;
			for (double& v : selfAngles) v = _wtof(argv[++i]);
		}
		else if (a == L"--help" || a == L"-h" || a == L"/?") { PrintHelp(); return 0; }
	}

	Config cfg;
	bool iniUpToDate = false;
	if (!LoadIni(cfg, iniPath, iniUpToDate))
	{
		Sanitize(cfg);
		if (SaveIni(cfg, iniPath)) Log("Created default settings file: %s", Narrow(iniPath).c_str());
	}
	else if (!iniUpToDate)
	{
		Sanitize(cfg);
		if (SaveIni(cfg, iniPath)) Log("Added the new settings to PCVR_Viewer.ini (your values are kept).");
	}
	int iniMode = cfg.mode;
	if (modeArg >= 0) cfg.mode = modeArg;
	Sanitize(cfg);
	Config savedCfg = cfg;
	PrintHelp();

	ScreenSwitch monitorSwitch(dir);
	auto fail = [&](const char* msg) -> int {
		if (msg) Log("%s", msg);
		monitorSwitch.Back("VR did not start");
		g_finished = true;
		if (g_link.d) g_link.d->state = PCVR_FAILED;
		if (!fromWindow) Log("Press Enter to close.");
		if (g_log) fclose(g_log);
		if (!fromWindow) getchar();
		return 1;
	};

	// ---- OpenXR runtime + instance
	std::string runtimeDesc;
	bool loaded = cfg.use_khronos_loader ? LoadKhronosLoader() : LoadRuntimeDirect(runtimeDesc, cfg.runtime);
	if (!loaded || !LoadGlobalFunctions())
		return fail("ERROR: The headset software could not be loaded.");

	{
		uint32_t n = 0;
		xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr);
		std::vector<XrExtensionProperties> ext(n, {XR_TYPE_EXTENSION_PROPERTIES});
		xrEnumerateInstanceExtensionProperties(nullptr, n, &n, ext.data());
		bool hasD3D11 = false;
		for (auto& e : ext) if (!strcmp(e.extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME)) hasD3D11 = true;
		if (!hasD3D11)
			return fail("ERROR: the runtime does not offer XR_KHR_D3D11_enable.");
	}

	const char* exts[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
	XrInstanceCreateInfo ici = {XR_TYPE_INSTANCE_CREATE_INFO};
	strncpy(ici.applicationInfo.applicationName, "PCVR Viewer", XR_MAX_APPLICATION_NAME_SIZE - 1);
	ici.applicationInfo.applicationVersion = 1;
	strncpy(ici.applicationInfo.engineName, "PALEHORSE", XR_MAX_ENGINE_NAME_SIZE - 1);
	ici.applicationInfo.engineVersion = 1;
	ici.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
	ici.enabledExtensionCount = 1;
	ici.enabledExtensionNames = exts;
	XrResult r = xrCreateInstance(&ici, &g_instance);
	if (XR_FAILED(r))
	{
		Log("xrCreateInstance failed (XrResult %d).", (int)r);
		return fail("ERROR: The headset software did not answer. Is it running and the headset connected?");
	}
	if (!LoadInstanceFunctions(g_instance))
		return fail("ERROR: the runtime is missing core functions.");

	XrInstanceProperties ip = {XR_TYPE_INSTANCE_PROPERTIES};
	xrGetInstanceProperties(g_instance, &ip);
	Log("OpenXR runtime: %s %u.%u.%u", ip.runtimeName, (unsigned)XR_VERSION_MAJOR(ip.runtimeVersion),
		(unsigned)XR_VERSION_MINOR(ip.runtimeVersion), (unsigned)XR_VERSION_PATCH(ip.runtimeVersion));
	if (g_link.d) SetText(g_link.d->runtime, sizeof g_link.d->runtime, ip.runtimeName);

	XrSystemGetInfo sgi = {XR_TYPE_SYSTEM_GET_INFO};
	sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
	XrSystemId systemId = XR_NULL_SYSTEM_ID;
	r = xrGetSystem(g_instance, &sgi, &systemId);
	if (XR_FAILED(r))
	{
		Log("No headset: %s", XrStr(r).c_str());
		return fail("ERROR: No headset found. Switch it on, check that its own software shows it as connected, then start again.");
	}
	XrSystemProperties sp = {XR_TYPE_SYSTEM_PROPERTIES};
	xrGetSystemProperties(g_instance, systemId, &sp);
	Log("Headset: %s", sp.systemName);
	if (g_link.d) SetText(g_link.d->headset, sizeof g_link.d->headset, sp.systemName);

	int recW = 2048, recH = 2048;
	{
		uint32_t n = 0;
		xrEnumerateViewConfigurationViews(g_instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, nullptr);
		std::vector<XrViewConfigurationView> v(n, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
		xrEnumerateViewConfigurationViews(g_instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, n, &n, v.data());
		if (n >= 2)
		{
			recW = (int)v[0].recommendedImageRectWidth;
			recH = (int)v[0].recommendedImageRectHeight;
			Log("Headset recommended render size per eye: %ux%u", v[0].recommendedImageRectWidth, v[0].recommendedImageRectHeight);
		}
	}

	// ---- D3D11 device on the headset's adapter
	XrGraphicsRequirementsD3D11KHR greq = {XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
	r = xrGetD3D11GraphicsRequirementsKHR(g_instance, systemId, &greq);
	if (XR_FAILED(r))
	{
		Log("ERROR: xrGetD3D11GraphicsRequirementsKHR failed (%s).", XrStr(r).c_str());
		return fail(nullptr);
	}

	IDXGIFactory1* factory = nullptr;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)))
		return fail("ERROR: CreateDXGIFactory1 failed.");
	IDXGIAdapter1* adapter = nullptr;
	for (UINT i = 0;; ++i)
	{
		IDXGIAdapter1* a = nullptr;
		if (factory->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND)
			break;
		DXGI_ADAPTER_DESC1 ad;
		a->GetDesc1(&ad);
		if (ad.AdapterLuid.LowPart == greq.adapterLuid.LowPart && ad.AdapterLuid.HighPart == greq.adapterLuid.HighPart)
		{
			adapter = a;
			Log("Graphics card: %s", Narrow(ad.Description).c_str());
			if (g_link.d) SetText(g_link.d->card, sizeof g_link.d->card, Narrow(ad.Description).c_str());
			break;
		}
		a->Release();
	}
	if (!adapter)
		return fail("ERROR: The headset's graphics card was not found. Restart the headset software, then start again.");

	// List the monitors on this card
	int monitors = 0;
	for (UINT i = 0;; ++i)
	{
		IDXGIOutput* o = nullptr;
		if (adapter->EnumOutputs(i, &o) == DXGI_ERROR_NOT_FOUND)
			break;
		++monitors;
		DXGI_OUTPUT_DESC od;
		o->GetDesc(&od);
		Log("  monitor=%u : %s %ldx%ld%s", i, Narrow(od.DeviceName).c_str(),
			od.DesktopCoordinates.right - od.DesktopCoordinates.left,
			od.DesktopCoordinates.bottom - od.DesktopCoordinates.top, (int)i == cfg.monitor ? "  <- selected" : "");
		o->Release();
	}

	if (monitors == 0 && cfg.mode != MODE_TEST && !selfTest)
		Log("ERROR: No monitor is connected to the headset's graphics card, so the game's picture cannot be read. Plug the monitor into the same card.");

	// The game's monitor gets its VR resolution before anything measures it
	if (cfg.mode != MODE_TEST && !selfTest)
	{
		IDXGIOutput* o = nullptr;
		DXGI_OUTPUT_DESC od = {};
		std::string why;
		if (SUCCEEDED(adapter->EnumOutputs((UINT)cfg.monitor, &o)) && SUCCEEDED(o->GetDesc(&od)) &&
			!monitorSwitch.ToVr(od.DeviceName, ScreenMode::Parse(cfg.screen_vr), ScreenMode::Parse(cfg.screen_after), why))
			Log("PLEASE: %s", why.c_str());
		SafeRelease(o);
		if (g_link.d) g_link.d->alive = (LONG)GetTickCount();
	}

	// Being on time matters more than the work itself: ask Windows not to make this program wait behind the game
	SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);

	ID3D11Device* dev = nullptr;
	ID3D11DeviceContext* ctx = nullptr;
	D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
	HRESULT hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		levels, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
	if (FAILED(hr))
		hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
			levels + 1, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
	if (FAILED(hr))
		return fail("ERROR: D3D11CreateDevice failed.");

	{
		IDXGIDevice* dx = nullptr;
		if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dx)))
		{
			HRESULT pr = dx->SetGPUThreadPriority(7);
			Log("Graphics priority: %s", SUCCEEDED(pr) ? "raised" : "normal (Windows did not allow raising it)");
			dx->Release();
		}
	}

	// ---- Picture sources
	Capture cap;
	bool capOk = cap.Init(dev, ctx, adapter, cfg);
	int srcW = capOk ? cap.cw : 2560, srcH = capOk ? cap.ch : 1440;
	if (g_link.d && capOk) { g_link.d->monitor = cfg.monitor; g_link.d->monitorW = srcW; g_link.d->monitorH = srcH; }
	if (!capOk && cfg.mode != MODE_TEST)
	{
		Log("Capture is not available - showing the test image instead.");
		cfg.mode = MODE_TEST;
	}

	double ipd = 0.064;
	auto eyeHFov = [&](const Config& c) {
		double v = c.vfov_deg * 3.14159265358979 / 180.0;
		return 2.0 * std::atan(std::tan(v * 0.5) * ((srcW * 0.5) / (double)srcH));
	};
	std::vector<uint32_t> testPx;
	auto makeTest = [&]
	{
		if (selfLayered) MakeLayeredTest(testPx, srcW, srcH, 84.0, selfAngles, false);
		else if (selfUniform) MakeLayeredTest(testPx, srcW, srcH, selfUniFov, selfAngles, true);
		else MakeTestImage(testPx, srcW, srcH, eyeHFov(cfg), ipd);
	};
	makeTest();
	SourceTex testTex;
	if (!testTex.Create(dev, srcW, srcH, testPx.data()))
		return fail("ERROR: cannot create the test texture.");

	TagReader selfReader;
	if (selfTest && !selfReader.Init(dev))
		return fail("ERROR: self test reader.");

	ScreenRenderer screen;
	if (!screen.Init(dev))
		return fail("ERROR: cannot set up drawing.");
	FinishedTex finished;

	// ---- Session
	XrGraphicsBindingD3D11KHR gb = {XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
	gb.device = dev;
	XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
	sci.next = &gb;
	sci.systemId = systemId;
	XrSession session = XR_NULL_HANDLE;
	r = xrCreateSession(g_instance, &sci, &session);
	if (XR_FAILED(r))
	{
		Log("ERROR: xrCreateSession failed (%s).", XrStr(r).c_str());
		return fail("Another VR app may be holding the headset. Close it and try again.");
	}

	XrReferenceSpaceCreateInfo rsci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
	rsci.poseInReferenceSpace.orientation.w = 1.0f;
	XrSpace viewSpace = XR_NULL_HANDLE, localSpace = XR_NULL_HANDLE;
	rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
	if (XR_FAILED(xrCreateReferenceSpace(session, &rsci, &viewSpace)))
		return fail("ERROR: cannot create the VIEW space.");
	rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
	if (XR_FAILED(xrCreateReferenceSpace(session, &rsci, &localSpace)))
		return fail("ERROR: cannot create the LOCAL space.");

	Hands hands;
	if (cfg.controllers && !selfTest && hands.Init(session)) hands.OpenFile(GameProfile(cfg));

	// Swapchain format: prefer sRGB so the picture keeps its brightness
	DXGI_FORMAT scFormat = DXGI_FORMAT_UNKNOWN;
	{
		uint32_t n = 0;
		xrEnumerateSwapchainFormats(session, 0, &n, nullptr);
		std::vector<int64_t> f(n);
		xrEnumerateSwapchainFormats(session, n, &n, f.data());
		const DXGI_FORMAT prefs[] = {DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
			DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM};
		for (DXGI_FORMAT p : prefs)
		{
			if (std::find(f.begin(), f.end(), (int64_t)p) != f.end()) { scFormat = p; break; }
		}
		if (scFormat == DXGI_FORMAT_UNKNOWN)
			return fail("ERROR: the runtime offers no 8-bit colour swapchain format.");
	}
	int eyeW = 0, eyeH = 0; // the eye images are made as soon as the headset has told what it shows
	Swapchain sc[2];

	PoseSender sender;
	if (cfg.send_pose)
	{
		if (sender.Init(cfg.opentrack_host, cfg.opentrack_port))
			Log("Head pose -> OpenTrack UDP %s:%d (X, Y, Z, yaw, pitch, roll)", cfg.opentrack_host.c_str(), cfg.opentrack_port);
		else
			Log("WARNING: cannot open the UDP socket - head pose will not be sent.");
	}

	Log("Mode: %s. Put the headset on.", ModeName(cfg.mode));

	// ---- Loop
	bool sessionRunning = false, exitRequested = false, done = false;
	Keys keys;
	PlaceFollower place;
	Quat refQ; Vec3 refP; bool haveRef = false, recenter = false, posePaused = false;
	double lastSent[6] = {};
	uint64_t xrFrames = 0, lastXrFrames = 0, lastCapFrames = 0;
	DWORD lastStatus = GetTickCount();
	bool ipdKnown = false, geometryLogged = false;

	// Pilot view window
	PilotView pilot;
	RECT gameMonitor = {};
	{
		IDXGIOutput* out = nullptr; DXGI_OUTPUT_DESC od = {};
		if (SUCCEEDED(adapter->EnumOutputs((UINT)cfg.monitor, &out)) && SUCCEEDED(out->GetDesc(&od))) gameMonitor = od.DesktopCoordinates;
		SafeRelease(out);
	}
	if (selfPilot) { cfg.stream = 1; cfg.stream_smooth = 0; gameMonitor = RECT(); }
	if (cfg.stream) cfg.stream = pilot.Open(dev, cfg, gameMonitor);

	int modeBeforeTest = cfg.mode == MODE_TEST ? MODE_SBS : cfg.mode;

	// Steady picture
	Quat headNow;                 // head turn since the last recentre, for the picture about to be shown
	FrameTag tag;                 // tag of the picture being shown
	bool tagEver = false;         // the VR mod has been seen in this run
	MenuPlace menuPlace;          // where the flat screen stands while a menu is open
	int tagMissing = 0;           // new pictures in a row without a tag
	struct Sent { DWORD t; double a[3]; };
	std::vector<Sent> sent(256);  // recent head angles, to measure how old the picture is
	size_t sentAt = 0;
	double delayMs = -1.0;

	// Takes a centre that was set in OpenTrack by accident out again, see CentreCheck
	CentreCheck centre;
	double centreFix[3] = {};     // degrees added to yaw, pitch, roll before they are sent
	double lastTag[3] = {};
	int tagStill = 0;             // pictures in a row with the same head angles
	DWORD centreFixAt = 0;

	while (!done)
	{
		// Events
		XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
		while (xrPollEvent(g_instance, &ev) == XR_SUCCESS)
		{
			if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
			{
				auto* s = (XrEventDataSessionStateChanged*)&ev;
				Log("Session state: %d", (int)s->state);
				if (s->state == XR_SESSION_STATE_READY)
				{
					XrSessionBeginInfo bi = {XR_TYPE_SESSION_BEGIN_INFO};
					bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
					if (XR_SUCCEEDED(xrBeginSession(session, &bi))) sessionRunning = true;
				}
				else if (s->state == XR_SESSION_STATE_STOPPING)
				{
					xrEndSession(session);
					sessionRunning = false;
				}
				else if (s->state == XR_SESSION_STATE_EXITING || s->state == XR_SESSION_STATE_LOSS_PENDING)
				{
					done = true;
				}
			}
			else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
			{
				Log("The OpenXR runtime is shutting down.");
				done = true;
			}
			ev = {XR_TYPE_EVENT_DATA_BUFFER};
		}
		if (done)
			break;

		// Commands from the window
		LONG todo = 0;
		if (g_link.d)
		{
			CvrShared& d = *g_link.d;
			todo = InterlockedExchange(&d.command, 0);
			d.alive = (LONG)GetTickCount();
			d.state = sessionRunning ? PCVR_RUNNING : PCVR_WAITING;
			d.streaming = pilot.IsOpen(); d.testPicture = cfg.mode == MODE_TEST; d.posePaused = posePaused;
		}
		if (todo & PCVR_CMD_QUIT) g_quit = true;
		if (todo & PCVR_CMD_TEST_ON) { if (cfg.mode != MODE_TEST) modeBeforeTest = cfg.mode; cfg.mode = MODE_TEST; }
		if (todo & PCVR_CMD_TEST_OFF) { if (cfg.mode == MODE_TEST && capOk) cfg.mode = modeBeforeTest; }
		if (todo & PCVR_CMD_RELOAD)
		{
			// Only what can change while running. The rest is read at the next start
			Config c;
			bool any;
			if (LoadIni(c, iniPath, any))
			{
				Sanitize(c);
				for (Config* t : {&cfg, &savedCfg})
				{
					t->sharpen = c.sharpen; t->contrast = c.contrast; t->menu_vfov = c.menu_vfov; t->steady = c.steady; t->swap_eyes = c.swap_eyes;
					t->stream_width = c.stream_width; t->stream_hfov = c.stream_hfov;
					t->stream_smooth = c.stream_smooth; t->stream_level = c.stream_level;
					t->render_scale = c.render_scale; t->runtime = c.runtime; t->monitor = c.monitor;
					t->screen_vr = c.screen_vr; t->screen_after = c.screen_after;
				}
				savedCfg.stream = c.stream;
				Log("Settings read again.");
			}
		}

		// Hotkeys
		if (keys.Pressed('Q')) g_quit = true;
		if (keys.Pressed('M')) { cfg.mode = cfg.mode == MODE_FLAT ? MODE_SBS : (cfg.mode == MODE_SBS ? MODE_TEST : MODE_FLAT); if (!capOk && cfg.mode != MODE_TEST) cfg.mode = MODE_TEST; Log("Mode: %s", ModeName(cfg.mode)); }
		if (keys.Pressed(VK_UP)) { cfg.distance_m = std::min(50.0f, cfg.distance_m + 0.25f); Log("Distance %.2f m", cfg.distance_m); }
		if (keys.Pressed(VK_DOWN)) { cfg.distance_m = std::max(0.3f, cfg.distance_m - 0.25f); Log("Distance %.2f m", cfg.distance_m); }
		bool fovChanged = false;
		if (keys.Pressed(VK_LEFT)) { cfg.vfov_deg = std::max(10.0f, cfg.vfov_deg - 1.0f); fovChanged = true; }
		if (keys.Pressed(VK_RIGHT)) { cfg.vfov_deg = std::min(150.0f, cfg.vfov_deg + 1.0f); fovChanged = true; }
		if (keys.Pressed('S')) { cfg.swap_eyes = !cfg.swap_eyes; Log("Swap eyes: %s", cfg.swap_eyes ? "on" : "off"); }
		if (keys.Pressed('H')) { cfg.sbs_half = !cfg.sbs_half; Log("SBS layout: %s", cfg.sbs_half ? "half" : "full"); }
		if (keys.Pressed('V')) { cfg.layer_space = !cfg.layer_space; Log("Layer space: %s", cfg.layer_space ? "view" : "local"); }
		if (keys.Pressed('T')) { cfg.steady = !cfg.steady; Log("Steady picture: %s", cfg.steady ? "on" : "off"); }
		if (keys.Pressed('R') || (todo & PCVR_CMD_CENTRE)) { recenter = true; }
		if (keys.Pressed('O') || (todo & PCVR_CMD_STREAM))
		{
			if (pilot.IsOpen()) { pilot.Close(); cfg.stream = 0; Log("Pilot view: closed."); }
			else cfg.stream = pilot.Open(dev, cfg, gameMonitor);
		}
		if (pilot.IsOpen() && pilot.closed) { pilot.Close(); cfg.stream = 0; Log("Pilot view: closed."); }
		if (keys.Pressed('P')) { posePaused = !posePaused; Log("Head pose sending %s", posePaused ? "paused" : "resumed"); }
		if (fovChanged)
		{
			Log("Picture vertical angle %.1f deg (each eye %.1f deg wide in SBS)", cfg.vfov_deg, eyeHFov(cfg) * 180.0 / 3.14159265358979);
			makeTest();
			ctx->UpdateSubresource(testTex.tex, 0, nullptr, testPx.data(), (UINT)(srcW * 4), 0);
		}

		if (g_quit && !exitRequested)
		{
			exitRequested = true;
			if (sessionRunning) xrRequestExitSession(session);
			else done = true;
		}

		if (exitRequested && !sessionRunning)
			break;
		if (!sessionRunning)
		{
			Sleep(10);
			continue;
		}

		// Frame
		XrFrameWaitInfo fwi = {XR_TYPE_FRAME_WAIT_INFO};
		XrFrameState fs = {XR_TYPE_FRAME_STATE};
		if (XR_FAILED(xrWaitFrame(session, &fwi, &fs)))
		{
			Sleep(5);
			continue;
		}
		XrFrameBeginInfo fbi = {XR_TYPE_FRAME_BEGIN_INFO};
		if (XR_FAILED(xrBeginFrame(session, &fbi)))
			continue;

		bool freshPicture = false;
		if (selfTest)
		{
			if (selfReader.pending) freshPicture = selfReader.Poll(ctx, tag);
			else
			{
				static int selfSeq = 0;
				StampTag(testPx, srcW, selfAngles, selfLayered ? 84.0 : selfUniform ? selfUniFov : cfg.vfov_deg, ++selfSeq & 0xFF, selfLayered, selfUniform);
				ctx->UpdateSubresource(testTex.tex, 0, nullptr, testPx.data(), (UINT)(srcW * 4), 0);
				selfReader.Request(ctx, testTex.tex, 0, 0);
			}
		}
		else if (capOk && cfg.mode != MODE_TEST)
		{
			freshPicture = cap.Update();
			tag = cap.tag;
		}
		if (freshPicture)
		{
			if (tag.valid)
			{
				tagMissing = 0;
				if (!tagEver)
				{
					tagEver = true;
					recenter = !selfTest; // first 3D picture: straight ahead is where the player looks now
					Log("VR mod found: picture tag is being read (vertical angle %.1f deg%s).", tag.vfov,
						tag.layered ? ", wide views plus sharp middle" : "");
				}
			}
			else
			{
				++tagMissing;
			}
		}

		// Eye positions in head space (for per-eye screen placement)
		XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
		XrViewState vs = {XR_TYPE_VIEW_STATE};
		XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
		vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
		vli.displayTime = fs.predictedDisplayTime;
		vli.space = viewSpace;
		uint32_t viewCount = 0;
		Quat eyeQ[2]; Vec3 eyeP[2]; // eye poses in head space
		eyeP[0].x = -0.032; eyeP[1].x = 0.032;
		if (XR_SUCCEEDED(xrLocateViews(session, &vli, &vs, 2, &viewCount, views)) && viewCount == 2 &&
			(vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) && (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT))
		{
			for (int e = 0; e < 2; ++e)
			{
				const XrPosef& ep = views[e].pose;
				eyeQ[e].x = ep.orientation.x; eyeQ[e].y = ep.orientation.y; eyeQ[e].z = ep.orientation.z; eyeQ[e].w = ep.orientation.w;
				eyeP[e].x = ep.position.x; eyeP[e].y = ep.position.y; eyeP[e].z = ep.position.z;
			}
			if (!ipdKnown)
			{
				double dx = eyeP[1].x - eyeP[0].x, dy = eyeP[1].y - eyeP[0].y, dz = eyeP[1].z - eyeP[0].z;
				double measured = std::sqrt(dx * dx + dy * dy + dz * dz);
				if (measured > 0.04 && measured < 0.09)
				{
					ipd = measured;
					Log("Headset IPD: %.1f mm", ipd * 1000.0);
					makeTest();
					ctx->UpdateSubresource(testTex.tex, 0, nullptr, testPx.data(), (UINT)(srcW * 4), 0);
				}
				ipdKnown = true;
			}
		}

		// Head pose -> OpenTrack
		XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
		if (XR_SUCCEEDED(xrLocateSpace(viewSpace, localSpace, fs.predictedDisplayTime, &loc)) &&
			(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
		{
			Quat q; q.x = loc.pose.orientation.x; q.y = loc.pose.orientation.y; q.z = loc.pose.orientation.z; q.w = loc.pose.orientation.w;
			Vec3 p; p.x = loc.pose.position.x; p.y = loc.pose.position.y; p.z = loc.pose.position.z;
			if (!(loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) { p = Vec3(); }
			if (recenter || !haveRef)
			{
				// Only the heading is taken. Up and down stay true to gravity, so putting the headset
				// down on a desk or tilting the head while recentring cannot skew the view.
				Vec3 f; f.z = -1.0;
				f = QRotate(q, f);
				double heading = (f.x * f.x + f.z * f.z > 0.02) ? std::atan2(-f.x, -f.z) : 0.0;
				refQ = Quat(); refQ.y = std::sin(heading * 0.5); refQ.w = std::cos(heading * 0.5);
				refP = p; haveRef = true; place = PlaceFollower();
				if (recenter) Log("Head pose recentred.");
				recenter = false;
				menuPlace.open = false;
			}
			Quat rq = QMul(QConj(refQ), q);
			headNow = rq;
			Vec3 d; d.x = p.x - refP.x; d.y = p.y - refP.y; d.z = p.z - refP.z;
			Vec3 rp = QRotate(QConj(refQ), d);
			Vec3 lean = rp; // the controllers stay measured from the true centre
			if (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)
				lean = place.Sent(rp, 20.0 / cfg.translation_scale, GetTickCount());
			double out[6];
			// Same conventions as OpenTrack's own "Valve SteamVR" input (tracker-steamvr/steamvr.cpp)
			out[0] = -lean.x * cfg.translation_scale;
			out[1] = lean.y * cfg.translation_scale;
			out[2] = lean.z * cfg.translation_scale;
			QuatToAngles(rq, out + 3);
			memcpy(lastSent, out, sizeof out);
			sent[sentAt].t = GetTickCount();
			for (int i = 0; i < 3; ++i) sent[sentAt].a[i] = out[3 + i];
			sentAt = (sentAt + 1) % sent.size();
			for (int i = 0; i < 3; ++i)
			{
				out[3 + i] += centreFix[i];
				if (out[3 + i] > 180.0) out[3 + i] -= 360.0;
				if (out[3 + i] < -180.0) out[3 + i] += 360.0;
			}
			if (!posePaused)
				sender.Send(out);
			hands.Update(session, localSpace, fs.predictedDisplayTime, refQ, refP, rp);
		}

		// How old is the picture? Find when these head angles were sent (only meaningful while the head turns)
		if (freshPicture && tag.valid && tag.headLook && !selfTest)
		{
			DWORD t = GetTickCount();
			double best = 1e9, lo = 1e9, hi = -1e9;
			DWORD bestT = 0;
			for (const Sent& e : sent)
			{
				if (e.t == 0 || t - e.t > 400) continue;
				double d = std::fabs(e.a[0] - tag.yaw) + std::fabs(e.a[1] - tag.pitch);
				lo = std::min(lo, e.a[0]); hi = std::max(hi, e.a[0]);
				if (d < best) { best = d; bestT = e.t; }
			}
			if (hi - lo > 6.0 && best < 1.0)
			{
				double ms = (double)(t - bestT);
				delayMs = delayMs < 0 ? ms : delayMs * 0.9 + ms * 0.1;
			}
		}

		if (freshPicture && tag.valid && tag.headLook && !selfTest && !posePaused)
		{
			const double now[3] = {tag.yaw, tag.pitch, tag.roll};
			double moved = 0;
			for (int i = 0; i < 3; ++i) { moved = std::max(moved, std::fabs(now[i] - lastTag[i])); lastTag[i] = now[i]; }
			tagStill = moved < 0.4 ? tagStill + 1 : 0;

			// Head still for half a second as well?
			DWORD t = GetTickCount();
			double lo[3] = {1e9, 1e9, 1e9}, hi[3] = {-1e9, -1e9, -1e9}, sum[3] = {};
			int n = 0;
			for (const Sent& e : sent)
			{
				if (e.t == 0 || t - e.t > 500) continue;
				++n;
				for (int i = 0; i < 3; ++i) { lo[i] = std::min(lo[i], e.a[i]); hi[i] = std::max(hi[i], e.a[i]); sum[i] += e.a[i]; }
			}
			bool still = n >= 20 && tagStill >= 4 && t - centreFixAt > 1000 && std::fabs(tag.pitch) < 70.0;
			for (int i = 0; i < 3; ++i) still = still && hi[i] - lo[i] < 1.0;
			if (still)
			{
				double head[3];
				for (int i = 0; i < 3; ++i) head[i] = sum[i] / n;
				if (centre.Add(head, now))
				{
					for (int i = 0; i < 3; ++i) centreFix[i] -= centre.off[i];
					centreFixAt = t;
					Log("OpenTrack's own centre was off by yaw %.1f pitch %.1f roll %.1f - corrected.", centre.off[0], centre.off[1], centre.off[2]);
				}
			}
		}

		// Eye poses in the room, needed to submit the picture
		XrView lv[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
		XrViewState lvs = {XR_TYPE_VIEW_STATE};
		XrViewLocateInfo lvi = vli;
		lvi.space = localSpace;
		uint32_t lvCount = 0;
		bool viewsOk = XR_SUCCEEDED(xrLocateViews(session, &lvi, &lvs, 2, &lvCount, lv)) && lvCount == 2 &&
			(lvs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT);

		if (viewsOk && !eyeW)
		{
			double scale = cfg.render_scale > 0.0f ? cfg.render_scale : EyeScale(cfg, capOk ? cap.ch : srcH, lv[0].fov, (int)recH);
			eyeW = std::max(256, (int)(recW * scale)) & ~3; eyeH = std::max(256, (int)(recH * scale)) & ~3;
			if (g_link.d) { g_link.d->eyeW = eyeW; g_link.d->eyeH = eyeH; }
			Log("Eye images: %dx%d each (render_scale %.2f%s), DXGI format %d", eyeW, eyeH, scale, cfg.render_scale > 0.0f ? "" : ", automatic", (int)scFormat);
			for (int e = 0; e < 2; ++e)
				if (!sc[e].Create(session, dev, scFormat, eyeW, eyeH))
					return fail("ERROR: cannot create the eye images.");
		}

		if (viewsOk && !geometryLogged)
		{
			geometryLogged = true;
			for (int e = 0; e < 2; ++e)
			{
				const double r2d = 180.0 / 3.14159265358979;
				Vec3 f; f.z = -1.0;
				f = QRotate(eyeQ[e], f);
				Log("%s eye: field of view L %.1f R %.1f U %.1f D %.1f deg, panel turned %.1f deg, offset %.1f %.1f %.1f mm", e == 0 ? "Left" : "Right",
					lv[e].fov.angleLeft * r2d, lv[e].fov.angleRight * r2d, lv[e].fov.angleUp * r2d, lv[e].fov.angleDown * r2d,
					std::atan2(f.x, -f.z) * r2d, eyeP[e].x * 1000.0, eyeP[e].y * 1000.0, eyeP[e].z * 1000.0);
			}
			HeadsetShape shape = MeasureHeadset(lv, eyeQ, ipd);
			Log("Each eye sees %.1f deg to the outside, %.1f to the nose, %.1f up or down.", shape.outward, shape.inward, shape.height);
			if (g_link.d)
			{
				CvrShared& d = *g_link.d;
				d.outward = (float)shape.outward; d.inward = (float)shape.inward; d.height = (float)shape.height;
				d.ipdMm = (float)(ipd * 1000.0); d.panelTurn = (float)shape.turn;
			}
			if (!selfTest || selfShape) WriteHeadsetFile(shape, sp.systemName, cfg);
		}

		// Layers
		XrCompositionLayerProjection proj = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
		XrCompositionLayerProjectionView projViews[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
		const XrCompositionLayerBaseHeader* layers[1];
		uint32_t layerCount = 0;

		if (fs.shouldRender && viewsOk)
		{
			SourceTex& src = (selfTest || cfg.mode == MODE_TEST || !capOk) ? testTex : cap.Picture();

			// With the VR mod: 3D while the picture carries a tag, a still flat screen in front while it does not (menus)
			bool sbs = cfg.mode != MODE_FLAT;
			bool menu = cfg.mode == MODE_SBS && tagEver && tagMissing >= 3;
			bool tagged = tag.valid && (cfg.mode == MODE_SBS || selfTest);
			if (!menu) menuPlace.open = false;
			Quat turn;
			if (menu)
			{
				sbs = false;
				turn = menuPlace.Turn(headNow);
			}
			else if (tagged && cfg.steady)
			{
				// Head position the picture was drawn for, rebuilt from the angles in the tag
				turn = QMul(QConj(headNow), AnglesToQuat(tag.yaw, tag.pitch, tag.roll));
			}
			// Only the game's 3D picture. Menus and flat screens stay as they are
			float contrast = sbs && tagged && !menu ? cfg.contrast : 0.0f;
			if (&src == &testTex && freshPicture) src.small = src.finished = false;
			ID3D11ShaderResourceView* shown = finished.Of(dev, ctx, screen, src, tagged && !menu ? &tag : nullptr, sbs && !menu, cfg.sharpen, contrast);
			// A magnified middle also magnifies head movement
			Quat zoomed = tagged ? Magnify(turn, tag.zoom) : turn;
			double vfov = menu ? cfg.menu_vfov : (tagged && tag.vfov > 10.0 ? tag.vfov : cfg.vfov_deg);
			int topRows = tagged ? TAG_H + 1 : 0;

			const double d2r = 3.14159265358979 / 180.0;
			bool layered = sbs && !menu && tagged && tag.layered;
			bool drawn = true;
			float mouseU = 0, mouseV = 0;
			bool mouse = menu && cap.Pointer(mouseU, mouseV);
			for (int e = 0; e < 2; ++e)
			{
				int idx = sc[e].Acquire();
				if (idx < 0)
				{
					drawn = false;
					continue;
				}
				int part = cfg.swap_eyes && sbs ? 1 - e : e; // which eye's picture to use
				ScreenConstants k;

				// Each eye gets its own picture, centred straight ahead of that eye, so a point
				// with no disparity is seen at infinity and nearer points converge at their real distance.
				Vec3 c = eyeP[e];
				c.z -= cfg.distance_m;
				if (layered)
				{
					// Wide view first, turned outwards the same way as the mod's camera
					Tile tile = WideTile(tag, part, src.w, src.h);
					double height = 2.0 * cfg.distance_m * std::tan(tag.wideFov * 0.5 * d2r);
					double width = height * (tile.x1 - tile.x0) / (tile.y1 - tile.y0);
					Quat out;
					double half = (part == 0 ? tag.cant : -tag.cant) * d2r * 0.5;
					out.y = std::sin(half); out.w = std::cos(half);
					if (tag.older[part])
						out = QMul(AnglesToQuat(tag.turned[0], tag.turned[1], tag.turned[2]), out);
					BuildScreen(k, c, width, height, eyeQ[e], eyeP[e], lv[e].fov, tile, src.w, src.h, QMul(turn, out), topRows, 0.0, cfg.steady ? 4.0 : 1.0);
					screen.Draw(ctx, sc[e].rtvs[idx], eyeW, eyeH, shown, k, true);

					// Sharp middle on top, blended in over its outer 3 degrees or so
					tile = SharpTile(tag, part, src.w, src.h);
					height = 2.0 * cfg.distance_m * std::tan(vfov * 0.5 * d2r);
					width = height * (tile.x1 - tile.x0) / (tile.y1 - tile.y0);
					BuildScreen(k, c, width, height, eyeQ[e], eyeP[e], lv[e].fov, tile, src.w, src.h, zoomed, 0, cfg.distance_m * 0.07);
					screen.Draw(ctx, sc[e].rtvs[idx], eyeW, eyeH, shown, k, false);
				}
				else
				{
					double height = 2.0 * cfg.distance_m * std::tan(vfov * 0.5 * d2r);
					double width;
					Tile tile;
					tile.x1 = src.w; tile.y1 = src.h;
					if (!sbs)
					{
						// Flat: one screen straight ahead of the head, the same picture for both eyes
						c = Vec3();
						c.z = -cfg.distance_m;
						width = height * src.w / src.h;
					}
					else
					{
						bool half = cfg.mode == MODE_SBS && cfg.sbs_half;
						width = height * (half ? src.w : src.w / 2) / src.h;
						tile.x0 = part * 0.5 * src.w;
						tile.x1 = tile.x0 + 0.5 * src.w;
					}
					// With the mod's soft edges off, each eye's picture is turned outwards and reaches the edge by itself
					bool game = sbs && tagged && !menu;
					double half = game ? (part == 0 ? tag.cant : -tag.cant) * d2r * 0.5 : 0.0;
					Quat out;
					out.y = std::sin(half); out.w = std::cos(half);
					BuildScreen(k, c, width, height, eyeQ[e], eyeP[e], lv[e].fov, tile, src.w, src.h, QMul(turn, out), topRows, 0.0,
						game && cfg.steady ? 4.0 : 1.0);
					if (mouse) { k.fe[2] = mouseU + 1.0f; k.fe[3] = mouseV + 1.0f; }
					screen.Draw(ctx, sc[e].rtvs[idx], eyeW, eyeH, shown, k, true);
				}
				sc[e].ReleaseImage();

				projViews[e].fov = lv[e].fov;
				projViews[e].pose = cfg.layer_space ? views[e].pose : lv[e].pose;
				projViews[e].subImage.swapchain = sc[e].handle;
				projViews[e].subImage.imageRect = {{0, 0}, {eyeW, eyeH}};
			}

			// Pilot view: the right eye's picture (the one the sights line up in) on a normal flat window
			if (pilot.IsOpen() && freshPicture && pilot.Prepare(dev))
			{
				ScreenConstants k;
				XrFovf flat;
				flat.angleRight = (float)(cfg.stream_hfov * 0.5 * d2r);
				flat.angleUp = (float)std::atan(std::tan(flat.angleRight) * pilot.h / pilot.w);
				flat.angleLeft = -flat.angleRight; flat.angleDown = -flat.angleUp;
				Vec3 c; c.z = -cfg.distance_m;
				if (tagged && !menu)
				{
					pilot.Aim(tag, cfg);
					Quat aim = QMul(QConj(AnglesToQuat(pilot.yaw, pilot.pitch, pilot.roll)), AnglesToQuat(tag.yaw, tag.pitch, tag.roll));
					int part = cfg.swap_eyes ? 0 : 1;
					Quat out;
					double half = (part == 0 ? tag.cant : -tag.cant) * d2r * 0.5;
					out.y = std::sin(half); out.w = std::cos(half);
					Tile tile;
					if (layered)
					{
						tile = WideTile(tag, part, src.w, src.h);
						if (tag.older[part])
							out = QMul(AnglesToQuat(tag.turned[0], tag.turned[1], tag.turned[2]), out);
					}
					else { tile.x0 = part * 0.5 * src.w; tile.x1 = tile.x0 + 0.5 * src.w; tile.y1 = src.h; }
					double height = 2.0 * cfg.distance_m * std::tan((layered ? tag.wideFov : vfov) * 0.5 * d2r);
					double width = height * (tile.x1 - tile.x0) / (tile.y1 - tile.y0);
					BuildScreen(k, c, width, height, Quat(), Vec3(), flat, tile, src.w, src.h, QMul(aim, out), topRows, 0.0, 4.0);
					screen.Draw(ctx, pilot.rtv, pilot.w, pilot.h, shown, k, true);
					if (layered)
					{
						tile = SharpTile(tag, part, src.w, src.h);
						height = 2.0 * cfg.distance_m * std::tan(vfov * 0.5 * d2r);
						width = height * (tile.x1 - tile.x0) / (tile.y1 - tile.y0);
						BuildScreen(k, c, width, height, Quat(), Vec3(), flat, tile, src.w, src.h, aim, 0, cfg.distance_m * 0.07);
						screen.Draw(ctx, pilot.rtv, pilot.w, pilot.h, shown, k, false);
					}
				}
				else
				{
					// Menus and flat games: the monitor as it is, as large as fits
					Tile tile; tile.x1 = src.w; tile.y1 = src.h;
					double width = 2.0 * cfg.distance_m * std::tan(flat.angleRight), height = width * src.h / src.w;
					double most = 2.0 * cfg.distance_m * std::tan(flat.angleUp);
					if (height > most) { width *= most / height; height = most; }
					BuildScreen(k, c, width, height, Quat(), Vec3(), flat, tile, src.w, src.h, Quat(), 0, 0.0);
					screen.Draw(ctx, pilot.rtv, pilot.w, pilot.h, src.srv, k, true);
				}
				pilot.Show();
			}
			if (drawn)
			{
				proj.space = cfg.layer_space ? viewSpace : localSpace;
				proj.viewCount = 2;
				proj.views = projViews;
				layers[layerCount++] = (const XrCompositionLayerBaseHeader*)&proj;
			}
		}

		XrFrameEndInfo fei = {XR_TYPE_FRAME_END_INFO};
		fei.displayTime = fs.predictedDisplayTime;
		fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
		fei.layerCount = layerCount;
		fei.layers = layers;
		r = xrEndFrame(session, &fei);
		if (XR_FAILED(r))
		{
			static int endFails = 0;
			if (endFails++ < 5) Log("xrEndFrame failed: %s", XrStr(r).c_str());
		}
		++xrFrames;

		DWORD now = GetTickCount();
		if (now - lastStatus >= 2000)
		{
			double secs = (now - lastStatus) / 1000.0;
			char extra[96] = "";
			if (tagEver && tagMissing >= 3) snprintf(extra, sizeof extra, " | menu screen");
			else if (tag.valid) snprintf(extra, sizeof extra, " | picture %.1f %.1f %.1f, delay %.0f ms", tag.yaw, tag.pitch, tag.roll, delayMs);
			Log("[%s] headset %.0f fps | capture %.0f fps | yaw %6.1f pitch %6.1f roll %6.1f | x %5.1f y %5.1f z %5.1f%s%s",
				ModeName(cfg.mode), (xrFrames - lastXrFrames) / secs, (cap.frames - lastCapFrames) / secs,
				lastSent[3], lastSent[4], lastSent[5], lastSent[0], lastSent[1], lastSent[2], extra, posePaused ? " (paused)" : "");
			if (g_link.d)
			{
				CvrShared& d = *g_link.d;
				d.headsetFps = (float)((xrFrames - lastXrFrames) / secs);
				d.pictureFps = (float)((cap.frames - lastCapFrames) / secs);
				d.delayMs = (float)delayMs;
				d.refresh = fs.predictedDisplayPeriod > 0 ? (float)(1e9 / (double)fs.predictedDisplayPeriod) : 0.0f;
				d.tag = tagEver && tagMissing >= 3 ? PCVR_TAG_MENU : tag.valid ? PCVR_TAG_3D : PCVR_TAG_NONE;
			}
			lastXrFrames = xrFrames;
			lastCapFrames = cap.frames;
			lastStatus = now;
		}
	}

	// ---- Shutdown
	Log("Shutting down.");
	if (g_link.d) g_link.d->alive = (LONG)GetTickCount();
	sender.Shutdown();
	sc[0].Destroy();
	sc[1].Destroy();
	if (viewSpace != XR_NULL_HANDLE) xrDestroySpace(viewSpace);
	if (localSpace != XR_NULL_HANDLE) xrDestroySpace(localSpace);
	if (session != XR_NULL_HANDLE) xrDestroySession(session);
	if (g_instance != XR_NULL_HANDLE) xrDestroyInstance(g_instance);
	cap.Release();
	hands.Close();
	testTex.Release();
	selfReader.Release();
	pilot.Close();
	finished.Release();
	screen.Release();
	SafeRelease(ctx);
	SafeRelease(dev);
	SafeRelease(adapter);
	SafeRelease(factory);
	if (!monitorSwitch.Back("VR ended")) Log("PLEASE: The monitor could not be set back. Do it in Windows: Settings > System > Display.");

	// Keep hotkey changes for next time
	Config toSave = cfg;
	toSave.mode = iniMode; // the start mode stays what the .ini says
	if (toSave.distance_m != savedCfg.distance_m || toSave.vfov_deg != savedCfg.vfov_deg ||
		toSave.swap_eyes != savedCfg.swap_eyes || toSave.sbs_half != savedCfg.sbs_half ||
		toSave.layer_space != savedCfg.layer_space || toSave.steady != savedCfg.steady || toSave.stream != savedCfg.stream)
	{
		if (SaveIni(toSave, iniPath)) Log("Saved changed settings to PCVR_Viewer.ini");
	}
	if (g_link.d) g_link.d->state = PCVR_CLOSED;
	if (g_log) fclose(g_log);
	g_finished = true;
	return 0;
}
