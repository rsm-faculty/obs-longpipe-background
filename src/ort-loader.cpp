/*
obs-longpipe-background
Copyright (C) 2026 RSM Smart Music & Dance Academy

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "ort-loader.h"

#include <onnxruntime_cxx_api.h>
#include <obs-module.h>
#include <plugin-support.h>

#include <mutex>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

std::mutex g_mutex;
bool g_loaded = false;
std::string g_error;

#ifdef _WIN32
std::wstring own_dir()
{
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			   reinterpret_cast<LPCWSTR>(&own_dir), &self);
	wchar_t buf[MAX_PATH * 4];
	DWORD n = GetModuleFileNameW(self, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
	std::wstring p(buf, n);
	size_t slash = p.find_last_of(L"\\/");
	return slash == std::wstring::npos ? L"" : p.substr(0, slash + 1);
}

const OrtApiBase *load_base(std::string &err)
{
	// The runtime DLLs live in bin\64bit; the plugin itself may be there (OBS 30-32)
	// or one level up (OBS 33+ layout).
	std::wstring dir = own_dir();
	if (GetFileAttributesW((dir + L"onnxruntime.dll").c_str()) == INVALID_FILE_ATTRIBUTES)
		dir += L"bin\\64bit\\";
	// Load DirectML first from our folder so ONNX Runtime binds to the copy we ship.
	LoadLibraryExW((dir + L"DirectML.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	HMODULE h = LoadLibraryExW((dir + L"onnxruntime.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!h) {
		err = "could not load onnxruntime.dll from the plugin folder (error " + std::to_string(GetLastError()) +
		      ")";
		return nullptr;
	}
	auto fn = reinterpret_cast<const OrtApiBase *(ORT_API_CALL *)(void)>(GetProcAddress(h, "OrtGetApiBase"));
	if (!fn) {
		err = "onnxruntime.dll has no OrtGetApiBase";
		return nullptr;
	}
	return fn();
}
#else
std::string own_dir()
{
	Dl_info info{};
	if (!dladdr(reinterpret_cast<void *>(&own_dir), &info) || !info.dli_fname)
		return "";
	std::string p(info.dli_fname);
	size_t slash = p.find_last_of('/');
	return slash == std::string::npos ? "" : p.substr(0, slash + 1);
}

const OrtApiBase *load_base(std::string &err)
{
	std::string dir = own_dir();
	const char *names[] = {"libonnxruntime.so." ORT_VERSION_STR, "libonnxruntime.so.1", "libonnxruntime.so"};
	void *h = nullptr;
	for (const char *n : names) {
		h = dlopen((dir + n).c_str(), RTLD_NOW | RTLD_LOCAL);
		if (h)
			break;
	}
	if (!h)
		h = dlopen("libonnxruntime.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!h) {
		const char *e = dlerror();
		err = std::string("could not load libonnxruntime: ") + (e ? e : "unknown error");
		return nullptr;
	}
	auto fn = reinterpret_cast<const OrtApiBase *(*)(void)>(dlsym(h, "OrtGetApiBase"));
	if (!fn) {
		err = "libonnxruntime has no OrtGetApiBase";
		return nullptr;
	}
	return fn();
}
#endif

} // namespace

bool ort_load(std::string &error)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (g_loaded)
		return true;
	if (!g_error.empty()) {
		error = g_error;
		return false;
	}
	const OrtApiBase *base = load_base(g_error);
	if (base) {
		const OrtApi *api = base->GetApi(ORT_API_VERSION);
		if (!api) {
			g_error =
				std::string("ONNX Runtime ") + base->GetVersionString() + " is too old for this plugin";
		} else {
			Ort::InitApi(api);
			g_loaded = true;
			obs_log(LOG_INFO, "ONNX Runtime %s loaded", base->GetVersionString());
			return true;
		}
	}
	error = g_error;
	obs_log(LOG_ERROR, "%s", g_error.c_str());
	return false;
}

bool ort_has_directml()
{
	if (!g_loaded)
		return false;
	try {
		for (const auto &p : Ort::GetAvailableProviders())
			if (p == "DmlExecutionProvider")
				return true;
	} catch (...) {
	}
	return false;
}
