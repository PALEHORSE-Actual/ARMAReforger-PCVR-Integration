// The resolution of the game's monitor: another one while VR runs, afterwards back again.
// Used by PCVR Viewer, which switches it, and by PCVR Control, which puts it back if the viewer could not.
//
// What the monitors were set to is written to PCVR_Screen_saved.txt before anything changes. That file is only there while
// the monitor is switched. The VR resolution is never saved as Windows' own setting, so a restart of the PC undoes it too.
#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct ScreenMode
{
	DWORD w = 0, h = 0, hz = 0;
	bool Set() const { return w && h && hz; }
	bool operator==(const ScreenMode& o) const { return w == o.w && h == o.h && hz == o.hz; }
	std::string Key() const { return Set() ? std::to_string(w) + "x" + std::to_string(h) + "@" + std::to_string(hz) : std::string(); }

	// "3840x2160@180", anything else counts as not set
	static ScreenMode Parse(const std::string& s)
	{
		unsigned w = 0, h = 0, hz = 0;
		char rest = 0;
		ScreenMode m;
		if (sscanf(s.c_str(), "%ux%u@%u%c", &w, &h, &hz, &rest) == 3) { m.w = w; m.h = h; m.hz = hz; }
		return m;
	}
};

class ScreenSwitch
{
public:
	explicit ScreenSwitch(const std::wstring& dir) : saved(dir + L"\\PCVR_Screen_saved.txt"), log(dir + L"\\PCVR_Screen.log") {}

	bool Pending() const { return GetFileAttributesW(saved.c_str()) != INVALID_FILE_ATTRIBUTES; }

	static ScreenMode Now(const std::wstring& device, DWORD which = ENUM_CURRENT_SETTINGS)
	{
		DEVMODEW d = {};
		d.dmSize = sizeof d;
		ScreenMode m;
		if (!device.empty() && EnumDisplaySettingsW(device.c_str(), which, &d)) { m.w = d.dmPelsWidth; m.h = d.dmPelsHeight; m.hz = d.dmDisplayFrequency; }
		return m;
	}

	// Everything this monitor offers, largest first
	static std::vector<ScreenMode> Offered(const std::wstring& device)
	{
		std::vector<ScreenMode> v;
		DEVMODEW d = {};
		d.dmSize = sizeof d;
		for (DWORD i = 0; !device.empty() && EnumDisplaySettingsW(device.c_str(), i, &d); ++i)
		{
			ScreenMode m;
			m.w = d.dmPelsWidth; m.h = d.dmPelsHeight; m.hz = d.dmDisplayFrequency;
			if (d.dmBitsPerPel == 32 && m.Set() && std::find(v.begin(), v.end(), m) == v.end()) v.push_back(m);
		}
		std::sort(v.begin(), v.end(), [](const ScreenMode& a, const ScreenMode& b) {
			if (a.w * a.h != b.w * b.h) return a.w * a.h > b.w * b.h;
			return a.w != b.w ? a.w > b.w : a.hz > b.hz;
		});
		return v;
	}

	// vr = the resolution to use from now on, after = the one to go back to (not set = what it is now).
	// Returns false with a text for the player if the monitor stays as it is
	bool ToVr(const std::wstring& device, const ScreenMode& vr, const ScreenMode& after, std::string& why)
	{
		if (!vr.Set()) return true;
		if (Pending()) Back("Left over from the last time");
		ScreenMode now = Now(device);
		if (!now.Set()) { why = "The game's monitor could not be read, so its resolution stays as it is."; return false; }
		std::vector<ScreenMode> offered = Offered(device);
		if (std::find(offered.begin(), offered.end(), vr) == offered.end())
		{
			why = "This monitor does not offer " + Say(vr) + ", so its resolution stays as it is.";
			Write("%s", why.c_str());
			return false;
		}
		ScreenMode back = after.Set() ? after : now;
		if (now == vr && back == vr) return true;

		std::string monitors, text = "device=" + Plain(device) + "\r\nvr=" + vr.Key() + "\r\nafter=" + back.Key() + "\r\nkeep=" + (after.Set() ? "1" : "0") + "\r\n";
		for (auto& p : Places()) { text += "monitor=" + p + "\r\n"; monitors += (monitors.empty() ? "" : ", ") + p; }
		Write("VR starts. Your monitors: %s.", monitors.c_str());
		if (!Store(text))
		{
			why = "The monitor's resolution stays as it is, because it could not be saved first. Is the folder write-protected?";
			Write("%s", why.c_str());
			return false;
		}
		if (!(now == vr) && !Change(device, vr, false))
		{
			DeleteFileW(saved.c_str());
			why = "Windows did not switch the monitor to " + Say(vr) + ".";
			Write("%s", why.c_str());
			return false;
		}
		Write("%s is at %s while VR runs.", Plain(device).c_str(), Say(vr).c_str());
		return true;
	}

	// Nothing to do without a saved file. A monitor that is not at the VR resolution any more is left alone:
	// then the PC was restarted, or somebody chose another resolution by hand. False = could not be put back, the file stays
	bool Back(const char* reason)
	{
		std::string text;
		if (!Pending() || !Load(text)) return true;
		std::wstring device;
		std::string name = Line(text, "device=");
		device.assign(name.begin(), name.end());
		ScreenMode vr = ScreenMode::Parse(Line(text, "vr=")), after = ScreenMode::Parse(Line(text, "after="));
		bool keep = Line(text, "keep=") == "1";
		if (!vr.Set() || !after.Set())
		{
			// Written by another version, or damaged: Windows' own settings are always right
			ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
			Write("%s: the monitors are back at Windows' own settings.", reason);
			return DeleteFileW(saved.c_str()) != FALSE;
		}
		if (!(Now(device) == vr))
		{
			Write("%s: %s is not at %s any more, so it is left as it is.", reason, name.c_str(), Say(vr).c_str());
			return DeleteFileW(saved.c_str()) != FALSE;
		}
		// Windows' own settings also hold where the other monitors belong, so they come first
		if (Now(device, ENUM_REGISTRY_SETTINGS) == after) ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
		if (!(Now(device) == after)) Change(device, after, keep);
		if (!(Now(device) == after))
		{
			Write("%s: %s could NOT be set to %s.", reason, name.c_str(), Say(after).c_str());
			return false;
		}
		Write("%s: %s is at %s%s.", reason, name.c_str(), Say(after).c_str(), keep ? ", as chosen for after VR" : ", as before");
		// Only worth a line: Windows moves the others by itself if the resolution afterwards is a different one
		std::vector<std::string> places = Places();
		for (size_t at = 0; (at = text.find("monitor=", at)) != std::string::npos; ++at)
		{
			std::string was = Line(text.substr(at), "monitor=");
			if (was.compare(0, name.size() + 1, name + " ") && std::find(places.begin(), places.end(), was) == places.end())
				Write("Not where it was before VR: %s.", was.c_str());
		}
		return DeleteFileW(saved.c_str()) != FALSE;
	}

	static std::string Say(const ScreenMode& m) { return std::to_string(m.w) + " x " + std::to_string(m.h) + ", " + std::to_string(m.hz) + " Hz"; }

private:
	std::wstring saved, log;

	static std::string Plain(const std::wstring& w) { std::string s; for (wchar_t c : w) s += c < 128 ? (char)c : '?'; return s; }

	// save = make it Windows' own setting too
	static bool Change(const std::wstring& device, const ScreenMode& m, bool save)
	{
		DEVMODEW d = {};
		d.dmSize = sizeof d;
		d.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
		d.dmPelsWidth = m.w; d.dmPelsHeight = m.h; d.dmDisplayFrequency = m.hz;
		if (ChangeDisplaySettingsExW(device.c_str(), &d, nullptr, CDS_TEST, nullptr) != DISP_CHANGE_SUCCESSFUL) return false;
		return ChangeDisplaySettingsExW(device.c_str(), &d, nullptr, save ? CDS_UPDATEREGISTRY : 0, nullptr) == DISP_CHANGE_SUCCESSFUL;
	}

	// "\\.\DISPLAY1 2560x1440@180 at 0,0" for every monitor in use
	static std::vector<std::string> Places()
	{
		std::vector<std::string> v;
		DISPLAY_DEVICEW d = {};
		d.cb = sizeof d;
		for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); ++i, d.cb = sizeof d)
		{
			DEVMODEW m = {};
			m.dmSize = sizeof m;
			if (!(d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || !EnumDisplaySettingsW(d.DeviceName, ENUM_CURRENT_SETTINGS, &m)) continue;
			v.push_back(Plain(d.DeviceName) + " " + Now(d.DeviceName).Key() + " at " + std::to_string(m.dmPosition.x) + "," + std::to_string(m.dmPosition.y));
		}
		return v;
	}

	static std::string Line(const std::string& text, const char* key)
	{
		size_t a = text.find(key);
		if (a == std::string::npos) return std::string();
		a += strlen(key);
		return text.substr(a, text.find_first_of("\r\n", a) - a);
	}

	bool Load(std::string& text) const
	{
		FILE* f = _wfopen(saved.c_str(), L"rb");
		if (!f) return false;
		char b[4096];
		text.assign(b, fread(b, 1, sizeof b, f));
		fclose(f);
		return true;
	}

	bool Store(const std::string& text) const
	{
		FILE* f = _wfopen(saved.c_str(), L"wb");
		if (!f) return false;
		bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
		ok = fclose(f) == 0 && ok;
		if (!ok) DeleteFileW(saved.c_str());
		return ok;
	}

	void Write(const char* fmt, ...) const
	{
		char b[1024];
		va_list a;
		va_start(a, fmt);
		vsnprintf(b, sizeof b, fmt, a);
		va_end(a);
		WIN32_FILE_ATTRIBUTE_DATA size = {};
		bool full = GetFileAttributesExW(log.c_str(), GetFileExInfoStandard, &size) && size.nFileSizeLow > 200000;
		FILE* f = _wfopen(log.c_str(), full ? L"wb" : L"ab");
		if (!f) return;
		SYSTEMTIME t;
		GetLocalTime(&t);
		fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, b);
		fclose(f);
	}
};
