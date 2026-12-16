// ChronosN.dll: the client DLL loaded by CEF's bootstrap.exe (ChronosN.exe).
//
// bootstrap.exe provides the Windows sandbox and loads this DLL in the browser
// process and in every sub-process (renderer, GPU, utility...). Since most
// sub-processes are sandboxed (no win32k access, restricted DLL loading), this
// DLL must stay small: no MFC, and no static dependency on user32/gdi32 or
// other DLLs that are not needed by the sub-processes.
//
// The browser process (MFC application) is implemented in ChronosApp.dll,
// which is loaded only in the browser process.
#include <windows.h>

#include <string>

#include "subprocess/cef_headers.h"

#include "chronos_ext_messages.h"
#include "subprocess/renderer_app.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{

std::wstring GetModuleDirectory()
{
	std::wstring path(MAX_PATH, L'\0');
	for (;;)
	{
		DWORD len = ::GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), &path[0], static_cast<DWORD>(path.size()));
		if (len == 0)
			return std::wstring();
		if (len < path.size())
		{
			path.resize(len);
			break;
		}
		path.resize(path.size() * 2);
	}
	return path.substr(0, path.find_last_of(L'\\') + 1);
}

int RunBrowserProcess(HINSTANCE hInstance, LPWSTR lpCmdLine, int nCmdShow, void* sandbox_info)
{
	const std::wstring appDllPath = GetModuleDirectory() + CHRONOS_APP_DLL_NAME;
	HMODULE hApp = ::LoadLibraryExW(appDllPath.c_str(), NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	ChronosAppMainFunc appMain = hApp ? reinterpret_cast<ChronosAppMainFunc>(::GetProcAddress(hApp, CHRONOS_APP_ENTRY_NAME)) : nullptr;
	if (!appMain)
	{
		// user32.dll is delay-loaded, so it is loaded only on this error path.
		std::wstring msg = L"Failed to load ";
		msg += appDllPath;
		::MessageBoxW(NULL, msg.c_str(), L"Chronos", MB_OK | MB_ICONERROR);
		return 1;
	}
	return appMain(hInstance, lpCmdLine, nCmdShow, sandbox_info);
}

} // namespace

int RunWinMain(HINSTANCE hInstance, LPWSTR lpCmdLine, int nCmdShow, void* sandbox_info, cef_version_info_t* version_info)
{
	UNREFERENCED_PARAMETER(version_info);
	const std::wstring commandLine = ::GetCommandLineW();
	if (commandLine.find(L"--type=") == std::wstring::npos)
		return RunBrowserProcess(hInstance, lpCmdLine, nCmdShow, sandbox_info);

	CefMainArgs mainArgs(hInstance);
	CefRefPtr<CefApp> app;
	if (commandLine.find(L"--type=renderer") != std::wstring::npos)
		app = new RendererApp();
	return CefExecuteProcess(mainArgs, app, sandbox_info);
}
