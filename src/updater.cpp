/*
obs-longpipe-background
Copyright (C) 2026 RSM Smart Music & Dance Academy

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "updater.h"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <plugin-support.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <commctrl.h>
#endif

#define T_(s) obs_module_text(s)

namespace {

constexpr const char *kRepo = "rsm-faculty/obs-longpipe-background";

std::thread g_thread;
std::atomic<bool> g_stopping{false};

struct Release {
	std::string version;   // e.g. "0.1.2"
	std::string installer; // download URL of the Windows installer
	std::string page;      // release page
};

// "v0.1.10" -> {0,1,10}
std::vector<int> parse_version(const std::string &s)
{
	std::vector<int> v;
	int cur = -1;
	for (char c : s) {
		if (c >= '0' && c <= '9') {
			cur = (cur < 0 ? 0 : cur * 10) + (c - '0');
		} else if (c == '.') {
			v.push_back(cur < 0 ? 0 : cur);
			cur = -1;
		} else if (c == '-' || c == '+') {
			break;
		}
	}
	if (cur >= 0)
		v.push_back(cur);
	return v;
}

bool is_newer(const std::string &latest, const std::string &current)
{
	std::vector<int> a = parse_version(latest), b = parse_version(current);
	size_t n = std::max(a.size(), b.size());
	a.resize(n, 0);
	b.resize(n, 0);
	return a > b;
}

std::string settings_path()
{
	char *p = obs_module_config_path("updater.json");
	std::string s = p ? p : "";
	bfree(p);
	return s;
}

std::string skipped_version()
{
	obs_data_t *d = obs_data_create_from_json_file(settings_path().c_str());
	std::string v = d ? obs_data_get_string(d, "skipped_version") : "";
	obs_data_release(d);
	return v;
}

void skip_version(const std::string &version)
{
	std::string path = settings_path();
	char *dir = obs_module_config_path("");
	if (dir)
		os_mkdirs(dir);
	bfree(dir);
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "skipped_version", version.c_str());
	obs_data_save_json_safe(d, path.c_str(), "tmp", "bak");
	obs_data_release(d);
}

#ifdef _WIN32

std::wstring widen(const std::string &s)
{
	wchar_t *w = nullptr;
	os_utf8_to_wcs_ptr(s.c_str(), s.size(), &w);
	std::wstring out = w ? w : L"";
	bfree(w);
	return out;
}

// GET over HTTPS. Follows redirects (GitHub sends downloads to another host).
// With `file`, the body is written there instead of returned.
bool http_get(const std::string &url, std::string *body, FILE *file)
{
	std::wstring wurl = widen(url);
	URL_COMPONENTS uc{};
	uc.dwStructSize = sizeof(uc);
	wchar_t host[256], path[2048];
	uc.lpszHostName = host;
	uc.dwHostNameLength = 256;
	uc.lpszUrlPath = path;
	uc.dwUrlPathLength = 2048;
	if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc))
		return false;

	std::wstring agent = widen(std::string("obs-longpipe-background/") + PLUGIN_VERSION);
	HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
					WINHTTP_NO_PROXY_BYPASS, 0);
	if (!session)
		return false;
	WinHttpSetTimeouts(session, 10000, 10000, 15000, 60000);
	bool ok = false;
	HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
	HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path, nullptr, WINHTTP_NO_REFERER,
						  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
			     : nullptr;
	if (req) {
		const wchar_t *headers = L"Accept: application/vnd.github+json\r\n";
		if (WinHttpSendRequest(req, headers, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
		    WinHttpReceiveResponse(req, nullptr)) {
			DWORD status = 0, len = sizeof(status);
			WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					    WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
			if (status == 200) {
				ok = true;
				std::vector<char> buf(64 * 1024);
				for (;;) {
					DWORD got = 0;
					if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got)) {
						ok = false;
						break;
					}
					if (got == 0 || g_stopping)
						break;
					if (file) {
						if (fwrite(buf.data(), 1, got, file) != got) {
							ok = false;
							break;
						}
					} else if (body) {
						body->append(buf.data(), got);
					}
				}
				if (g_stopping)
					ok = false;
			}
		}
	}
	if (req)
		WinHttpCloseHandle(req);
	if (conn)
		WinHttpCloseHandle(conn);
	WinHttpCloseHandle(session);
	return ok;
}

bool fetch_latest(Release &rel)
{
	std::string body;
	if (!http_get(std::string("https://api.github.com/repos/") + kRepo + "/releases/latest", &body, nullptr))
		return false;
	obs_data_t *d = obs_data_create_from_json(body.c_str());
	if (!d)
		return false;
	rel.version = obs_data_get_string(d, "tag_name");
	rel.page = obs_data_get_string(d, "html_url");
	obs_data_array_t *assets = obs_data_get_array(d, "assets");
	for (size_t i = 0; assets && i < obs_data_array_count(assets); i++) {
		obs_data_t *a = obs_data_array_item(assets, i);
		std::string name = obs_data_get_string(a, "name");
		if (name.size() > 14 && name.compare(name.size() - 14, 14, "-installer.exe") == 0)
			rel.installer = obs_data_get_string(a, "browser_download_url");
		obs_data_release(a);
	}
	obs_data_array_release(assets);
	obs_data_release(d);
	return !rel.version.empty();
}

enum class Choice { Update, Later, Skip };

Choice ask_user(const Release &rel)
{
	HWND owner = (HWND)obs_frontend_get_main_window_handle();
	std::wstring title = widen(T_("Update.Title"));
	std::wstring text = widen(std::string(T_("Update.Text")) + "\n\n" + T_("Update.Current") + " " +
				  PLUGIN_VERSION + "\n" + T_("Update.New") + " " + rel.version);

	// Task dialog with clear buttons, if this OBS has it; otherwise a plain Yes/No/Cancel box.
	using TaskDialogFn = HRESULT(WINAPI *)(const TASKDIALOGCONFIG *, int *, int *, BOOL *);
	HMODULE cc = GetModuleHandleW(L"comctl32.dll");
	auto td = cc ? reinterpret_cast<TaskDialogFn>(GetProcAddress(cc, "TaskDialogIndirect")) : nullptr;
	if (td) {
		std::wstring b1 = widen(T_("Update.Now")), b2 = widen(T_("Update.Later")),
			     b3 = widen(T_("Update.Skip"));
		TASKDIALOG_BUTTON buttons[] = {{IDYES, b1.c_str()}, {IDNO, b2.c_str()}, {IDCANCEL, b3.c_str()}};
		TASKDIALOGCONFIG cfg{};
		cfg.cbSize = sizeof(cfg);
		cfg.hwndParent = owner;
		cfg.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW;
		cfg.pszWindowTitle = title.c_str();
		cfg.pszMainIcon = TD_INFORMATION_ICON;
		cfg.pszMainInstruction = title.c_str();
		cfg.pszContent = text.c_str();
		cfg.cButtons = 3;
		cfg.pButtons = buttons;
		cfg.nDefaultButton = IDYES;
		int pressed = 0;
		if (SUCCEEDED(td(&cfg, &pressed, nullptr, nullptr)))
			return pressed == IDYES ? Choice::Update : pressed == IDCANCEL ? Choice::Skip : Choice::Later;
	}
	std::wstring plain = text + L"\n\n" + widen(T_("Update.PlainButtons"));
	int r = MessageBoxW(owner, plain.c_str(), title.c_str(), MB_YESNOCANCEL | MB_ICONINFORMATION);
	return r == IDYES ? Choice::Update : r == IDCANCEL ? Choice::Skip : Choice::Later;
}

// Downloads the installer and starts it. The installer closes OBS, updates the plugin and opens OBS again.
void install(Release rel)
{
	if (rel.installer.empty()) {
		ShellExecuteW(nullptr, L"open", widen(rel.page).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		return;
	}
	wchar_t tmp[MAX_PATH];
	GetTempPathW(MAX_PATH, tmp);
	std::wstring path = std::wstring(tmp) + L"obs-longpipe-background-" + widen(rel.version) + L"-setup.exe";
	FILE *f = _wfopen(path.c_str(), L"wb");
	bool ok = f && http_get(rel.installer, nullptr, f);
	if (f)
		fclose(f);
	if (!ok) {
		obs_log(LOG_WARNING, "update download failed, opening the release page instead");
		DeleteFileW(path.c_str());
		ShellExecuteW(nullptr, L"open", widen(rel.page).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		return;
	}
	obs_log(LOG_INFO, "starting the %s installer", rel.version.c_str());
	ShellExecuteW(nullptr, L"open", path.c_str(), L"/SILENT /CLOSEAPPLICATIONS", nullptr, SW_SHOWNORMAL);
}

void check()
{
	Release rel;
	if (!fetch_latest(rel)) {
		obs_log(LOG_INFO, "could not check for updates");
		return;
	}
	if (!is_newer(rel.version, PLUGIN_VERSION)) {
		obs_log(LOG_INFO, "up to date (latest release %s)", rel.version.c_str());
		return;
	}
	if (rel.version == skipped_version()) {
		obs_log(LOG_INFO, "update %s available, skipped by the user", rel.version.c_str());
		return;
	}
	if (g_stopping)
		return;
	// Ask on OBS's UI thread, so the question sits on top of the OBS window.
	auto *copy = new Release(rel);
	obs_queue_task(
		OBS_TASK_UI,
		[](void *p) {
			std::unique_ptr<Release> r(static_cast<Release *>(p));
			if (g_stopping)
				return;
			switch (ask_user(*r)) {
			case Choice::Update:
				if (g_thread.joinable())
					g_thread.join();
				g_thread = std::thread(install, *r);
				break;
			case Choice::Skip:
				skip_version(r->version);
				break;
			case Choice::Later:
				break;
			}
		},
		copy, false);
}

void on_event(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING && !g_thread.joinable())
		g_thread = std::thread(check);
}

#endif

} // namespace

extern "C" void updater_start(void)
{
#ifdef _WIN32
	obs_frontend_add_event_callback(on_event, nullptr);
#endif
}

extern "C" void updater_stop(void)
{
#ifdef _WIN32
	g_stopping = true;
	obs_frontend_remove_event_callback(on_event, nullptr);
	if (g_thread.joinable())
		g_thread.join();
#endif
}
