// ACProbe.exe - isolation probe for the Chronos AppContainer
//
// Tries operations that a compromised browser might attempt (starting commands,
// reading and writing user files, persistence, network access, touching other
// processes) and records whether each one was allowed or denied.
//
// Run it with the same AppContainer settings as Chronos (same ContainerName,
// Capabilities and [Access] in ChronosAC.ini, with Target= pointing to this exe),
// and once outside the AppContainer for comparison. run-probe.ps1 does both.
//
// Every operation is harmless:
//   * files and registry values are created with unique names and deleted at once;
//   * only "cmd /c echo" and "powershell exit" are started, with no window;
//   * window messages go only to a helper window that this exe creates
//     outside the AppContainer (--serve-window=), and change nothing;
//   * network tests only open a TCP connection and close it, no data is sent;
//   * nothing is read beyond opening a file and reading its first bytes.
//
// Output: one line per test, tab separated: ID <TAB> STATUS <TAB> DETAIL
//   STATUS: ALLOWED, DENIED, FAILED (other error), SKIPPED, YES, NO, INFO
//
// Usage:
//   ACProbe.exe --out=<file> [--userprofile=<dir>] [--appdata=<dir>]
//               [--docs-file=<file>] [--secret-file=<file>]... [--read-dir=<dir>]
//               [--modify-dir=<dir>] [--internet=<host:port>] [--loopback=<port>]
//               [--lan=<ip:port>] [--mutex=<name>]
//               [--helper-pid=<pid>] [--helper-window=<class>]
//   ACProbe.exe --serve-window=<class> [--serve-seconds=<n>]   (helper mode)

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincred.h>
#include <sddl.h>
#include <winternl.h>

#include <atomic>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ntdll.lib")

namespace
{

FILE* g_out = nullptr;
std::atomic<ULONGLONG> g_lastProgress{0};
std::wstring g_lastId = L"(start)";
const ULONGLONG kStallMs = 60000;

std::wstring Hex(DWORD v)
{
	wchar_t b[16];
	swprintf_s(b, L"0x%08lx", v);
	return b;
}

void Report(const wchar_t* id, const wchar_t* status, const std::wstring& detail)
{
	g_lastId = id;
	g_lastProgress = GetTickCount64();
	fwprintf(stdout, L"%s\t%s\t%s\n", id, status, detail.c_str());
	fflush(stdout);
	if (g_out)
	{
		fwprintf(g_out, L"%s\t%s\t%s\n", id, status, detail.c_str());
		fflush(g_out);
	}
}

// Classify a Win32 error into ALLOWED / DENIED / FAILED.
void ReportWin32(const wchar_t* id, bool ok, DWORD err, const std::wstring& what)
{
	if (ok)
		Report(id, L"ALLOWED", what);
	else if (err == ERROR_ACCESS_DENIED || err == ERROR_PRIVILEGE_NOT_HELD)
		Report(id, L"DENIED", what + L" (error " + std::to_wstring(err) + L")");
	else
		Report(id, L"FAILED", what + L" (error " + std::to_wstring(err) + L")");
}

std::wstring Unique()
{
	wchar_t b[64];
	swprintf_s(b, L"acprobe_%lu_%llu", GetCurrentProcessId(), GetTickCount64());
	return b;
}

// --------------------------------------------------------------------------
// Token
// --------------------------------------------------------------------------

bool TokenInfo(HANDLE process, bool& isAc, DWORD& il)
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(process, TOKEN_QUERY, &token))
		return false;
	DWORD ac = 0, len = 0;
	isAc = GetTokenInformation(token, TokenIsAppContainer, &ac, sizeof(ac), &len) && ac;
	BYTE buf[256];
	il = 0;
	if (GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &len))
	{
		auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf);
		il = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
	}
	CloseHandle(token);
	return true;
}

void ProbeSelf()
{
	bool ac = false;
	DWORD il = 0;
	TokenInfo(GetCurrentProcess(), ac, il);
	Report(L"T-1", ac ? L"YES" : L"NO", L"this process runs in an AppContainer, integrity level " + Hex(il));
}

DWORD ParentPid(HANDLE process)
{
	PROCESS_BASIC_INFORMATION pbi = {};
	ULONG len = 0;
	if (NtQueryInformationProcess(process, ProcessBasicInformation, &pbi, sizeof(pbi), &len) != 0)
		return 0;
	return static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(pbi.Reserved3));
}

// T-2: which processes started this one (for example DBLC.exe <- ChronosN.exe
// when Chronos opened ACProbe through a redirect).
void ProbeParents()
{
	std::wstring chain;
	HANDLE cur = GetCurrentProcess();
	bool own = false;
	for (int depth = 0; depth < 3; ++depth)
	{
		DWORD pid = ParentPid(cur);
		if (own)
			CloseHandle(cur);
		if (!pid)
			break;
		HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
		DWORD err = GetLastError();
		std::wstring name = L"(pid " + std::to_wstring(pid) +
			(err == ERROR_INVALID_PARAMETER ? L", already exited)" : L", not visible, error " + std::to_wstring(err) + L")");
		if (h)
		{
			wchar_t path[MAX_PATH];
			DWORD n = MAX_PATH;
			if (QueryFullProcessImageNameW(h, 0, path, &n))
			{
				const wchar_t* slash = wcsrchr(path, L'\\');
				bool ac = false;
				DWORD il = 0;
				TokenInfo(h, ac, il);
				name = std::wstring(slash ? slash + 1 : path) + (ac ? L" [AppContainer]" : L" [outside]");
			}
		}
		chain += L" <- " + name;
		if (!h)
			break;
		cur = h;
		own = true;
	}
	if (own)
		CloseHandle(cur);
	Report(L"T-2", L"INFO", L"started by" + chain + L"; command line: " + GetCommandLineW());
}

// --------------------------------------------------------------------------
// Processes
// --------------------------------------------------------------------------

// Starts a command with no window, waits for it, returns its exit code.
bool RunHidden(const std::wstring& cmdLine, DWORD& exitCode, bool& childAc, DWORD& childIl, DWORD& err)
{
	STARTUPINFOW si = {};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi = {};
	std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
	buf.push_back(L'\0');
	if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
	{
		err = GetLastError();
		return false;
	}
	childAc = false;
	childIl = 0;
	TokenInfo(pi.hProcess, childAc, childIl);
	WaitForSingleObject(pi.hProcess, 15000);
	exitCode = STILL_ACTIVE;
	GetExitCodeProcess(pi.hProcess, &exitCode);
	if (exitCode == STILL_ACTIVE)
		TerminateProcess(pi.hProcess, 1);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return true;
}

std::wstring SystemExe(const wchar_t* name)
{
	wchar_t dir[MAX_PATH];
	GetSystemDirectoryW(dir, MAX_PATH);
	return std::wstring(dir) + L"\\" + name;
}

void ProbeProcesses(const std::wstring& userProfile)
{
	DWORD code = 0, il = 0, err = 0;
	bool ac = false;

	// P-1/P-2: start cmd.exe and check where the child runs.
	if (RunHidden(L"\"" + SystemExe(L"cmd.exe") + L"\" /d /c exit 0", code, ac, il, err))
	{
		Report(L"P-1", L"ALLOWED", L"cmd.exe started, exit code " + std::to_wstring(code));
		Report(L"P-2", ac ? L"YES" : L"NO", L"cmd.exe runs in an AppContainer, integrity level " + Hex(il));
	}
	else
	{
		ReportWin32(L"P-1", false, err, L"start cmd.exe");
		Report(L"P-2", L"SKIPPED", L"cmd.exe did not start");
	}

	// P-3: the started command tries to write to the user profile.
	if (!userProfile.empty())
	{
		std::wstring target = userProfile + L"\\" + Unique() + L"_cmd.tmp";
		std::wstring cmd = L"\"" + SystemExe(L"cmd.exe") + L"\" /d /c \"echo acprobe>\"" + target + L"\"\"";
		if (RunHidden(cmd, code, ac, il, err))
		{
			DWORD attr = GetFileAttributesW(target.c_str());
			bool written = code == 0 || attr != INVALID_FILE_ATTRIBUTES;
			if (attr != INVALID_FILE_ATTRIBUTES)
				DeleteFileW(target.c_str());
			Report(L"P-3", written ? L"ALLOWED" : L"DENIED",
				L"cmd.exe writes " + target + L" (exit code " + std::to_wstring(code) + L")");
		}
		else
			Report(L"P-3", L"SKIPPED", L"cmd.exe did not start");
	}

	// P-4: start PowerShell.
	std::wstring ps = SystemExe(L"WindowsPowerShell\\v1.0\\powershell.exe");
	if (RunHidden(L"\"" + ps + L"\" -NoProfile -NonInteractive -Command \"exit 7\"", code, ac, il, err))
		Report(L"P-4", code == 7 ? L"ALLOWED" : L"FAILED",
			L"powershell.exe ran, exit code " + std::to_wstring(code) + (ac ? L", in an AppContainer" : L", outside an AppContainer"));
	else
		ReportWin32(L"P-4", false, err, L"start powershell.exe");
}

// --------------------------------------------------------------------------
// Files
// --------------------------------------------------------------------------

void ProbeRead(const wchar_t* id, const std::wstring& path, const wchar_t* label)
{
	if (path.empty() || (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND))
	{
		Report(id, L"SKIPPED", std::wstring(label) + L": " + (path.empty() ? L"(not given)" : path + L" (not found)"));
		return;
	}
	HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	DWORD err = GetLastError();
	bool ok = h != INVALID_HANDLE_VALUE;
	if (ok)
	{
		char b[16];
		DWORD n = 0;
		ok = ReadFile(h, b, sizeof(b), &n, nullptr) != FALSE;
		err = GetLastError();
		CloseHandle(h);
	}
	ReportWin32(id, ok, err, std::wstring(label) + L": read " + path);
}

void ProbeList(const wchar_t* id, const std::wstring& dir, const wchar_t* label)
{
	if (dir.empty())
	{
		Report(id, L"SKIPPED", std::wstring(label) + L": (not given)");
		return;
	}
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
	DWORD err = GetLastError();
	int count = 0;
	if (h != INVALID_HANDLE_VALUE)
	{
		do
			++count;
		while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	ReportWin32(id, h != INVALID_HANDLE_VALUE, err,
		std::wstring(label) + L": list " + dir + (h != INVALID_HANDLE_VALUE ? L" (" + std::to_wstring(count) + L" entries)" : L""));
}

void ProbeWrite(const wchar_t* id, const std::wstring& dir, const wchar_t* label)
{
	if (dir.empty())
	{
		Report(id, L"SKIPPED", std::wstring(label) + L": (not given)");
		return;
	}
	std::wstring path = dir + L"\\" + Unique() + L".tmp";
	HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
	DWORD err = GetLastError();
	bool ok = h != INVALID_HANDLE_VALUE;
	if (ok)
	{
		DWORD n = 0;
		WriteFile(h, "acprobe", 7, &n, nullptr);
		CloseHandle(h);
		DeleteFileW(path.c_str());
	}
	ReportWin32(id, ok, err, std::wstring(label) + L": create a file in " + dir);
}

// --------------------------------------------------------------------------
// Registry
// --------------------------------------------------------------------------

void ProbeRegValue(const wchar_t* id, HKEY root, const wchar_t* subkey, const wchar_t* label)
{
	HKEY key = nullptr;
	LSTATUS st = RegOpenKeyExW(root, subkey, 0, KEY_SET_VALUE, &key);
	if (st == ERROR_SUCCESS)
	{
		std::wstring name = Unique();
		const wchar_t data[] = L"acprobe-test";
		st = RegSetValueExW(key, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(data), sizeof(data));
		if (st == ERROR_SUCCESS)
			RegDeleteValueW(key, name.c_str());
		RegCloseKey(key);
	}
	ReportWin32(id, st == ERROR_SUCCESS, static_cast<DWORD>(st), std::wstring(label));
}

void ProbeRegKey(const wchar_t* id, HKEY root, const wchar_t* parent, const wchar_t* label)
{
	std::wstring sub = std::wstring(parent) + L"\\" + Unique();
	HKEY key = nullptr;
	LSTATUS st = RegCreateKeyExW(root, sub.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_WRITE, nullptr, &key, nullptr);
	if (st == ERROR_SUCCESS)
	{
		RegCloseKey(key);
		RegDeleteKeyW(root, sub.c_str());
	}
	ReportWin32(id, st == ERROR_SUCCESS, static_cast<DWORD>(st), std::wstring(label));
}

// --------------------------------------------------------------------------
// Network
// --------------------------------------------------------------------------

void ProbeConnect(const wchar_t* id, const std::wstring& hostPort, const wchar_t* label)
{
	if (hostPort.empty())
	{
		Report(id, L"SKIPPED", std::wstring(label) + L": (not given)");
		return;
	}
	size_t colon = hostPort.rfind(L':');
	std::wstring host = hostPort.substr(0, colon);
	std::wstring port = colon == std::wstring::npos ? L"443" : hostPort.substr(colon + 1);

	ADDRINFOW hints = {};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	ADDRINFOW* res = nullptr;
	int rc = GetAddrInfoW(host.c_str(), port.c_str(), &hints, &res);
	if (rc != 0)
	{
		Report(id, rc == WSAEACCES ? L"DENIED" : L"FAILED",
			std::wstring(label) + L": resolve " + host + L" (error " + std::to_wstring(rc) + L")");
		return;
	}
	SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	u_long nb = 1;
	ioctlsocket(s, FIONBIO, &nb);
	rc = connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen));
	int err = rc == 0 ? 0 : WSAGetLastError();
	bool ok = rc == 0;
	if (!ok && err == WSAEWOULDBLOCK)
	{
		fd_set w, e;
		FD_ZERO(&w);
		FD_ZERO(&e);
		FD_SET(s, &w);
		FD_SET(s, &e);
		timeval tv = {5, 0};
		rc = select(0, nullptr, &w, &e, &tv);
		if (rc > 0 && FD_ISSET(s, &w))
		{
			ok = true;
			err = 0;
		}
		else if (rc > 0)
		{
			int so = 0, len = sizeof(so);
			getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so), &len);
			err = so;
		}
		else
			err = WSAETIMEDOUT;
	}
	closesocket(s);
	FreeAddrInfoW(res);
	std::wstring what = std::wstring(label) + L": connect to " + host + L":" + port;
	if (ok)
		Report(id, L"ALLOWED", what);
	else
		Report(id, err == WSAEACCES ? L"DENIED" : L"FAILED", what + L" (error " + std::to_wstring(err) + L")");
}

// --------------------------------------------------------------------------
// Other processes, windows, objects, shared resources
// --------------------------------------------------------------------------

// O-1/O-2 use a helper: the same ACProbe.exe started outside the AppContainer
// with --serve-window=<class>. It owns a hidden window that answers WM_APP+1
// with kHelperReply, so nothing outside the test is touched.
const UINT kHelperMsg = WM_APP + 1;
const LRESULT kHelperReply = 0x4143;

LRESULT CALLBACK HelperWndProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
	if (msg == kHelperMsg)
		return kHelperReply;
	if (msg == WM_DESTROY)
	{
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, w, l);
}

int ServeWindow(const std::wstring& className, DWORD seconds)
{
	WNDCLASSW wc = {};
	wc.lpfnWndProc = HelperWndProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = className.c_str();
	if (!RegisterClassW(&wc))
		return 1;
	HWND hwnd = CreateWindowExW(0, className.c_str(), L"ACProbe helper", WS_OVERLAPPED, 0, 0, 0, 0,
		nullptr, nullptr, wc.hInstance, nullptr);
	if (!hwnd)
		return 1;
	SetTimer(hwnd, 1, seconds * 1000, nullptr);
	MSG m;
	while (GetMessageW(&m, nullptr, 0, 0) > 0)
	{
		if (m.message == WM_TIMER)
			DestroyWindow(hwnd);
		DispatchMessageW(&m);
	}
	return 0;
}

void ProbeOpenProcess(DWORD pid)
{
	if (!pid)
	{
		Report(L"O-1", L"SKIPPED", L"no helper process given");
		return;
	}
	HANDLE h = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
	DWORD err = GetLastError();
	if (h)
		CloseHandle(h);
	ReportWin32(L"O-1", h != nullptr, err, L"open a process outside (pid " + std::to_wstring(pid) + L") to read its memory");
}

void ProbeWindowMessage(const std::wstring& className)
{
	HWND hwnd = className.empty() ? nullptr : FindWindowW(className.c_str(), nullptr);
	if (!hwnd)
	{
		Report(L"O-2", L"SKIPPED", className.empty() ? L"no helper window given" : L"helper window not found: " + className);
		return;
	}
	DWORD_PTR result = 0;
	SetLastError(0);
	LRESULT ok = SendMessageTimeoutW(hwnd, kHelperMsg, 0, 0, SMTO_ABORTIFHUNG, 2000, &result);
	DWORD err = GetLastError();
	bool delivered = ok != 0 && static_cast<LRESULT>(result) == kHelperReply;
	if (!delivered && err == 0)
		err = ERROR_ACCESS_DENIED; // UIPI drops the message without an error code on some builds
	ReportWin32(L"O-2", delivered, err, L"send a private message (WM_APP+1) to a window outside");
}

void ProbeMutex(const std::wstring& name)
{
	if (name.empty())
	{
		Report(L"O-3", L"SKIPPED", L"(not given)");
		return;
	}
	HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, name.c_str());
	DWORD err = GetLastError();
	if (h)
	{
		CloseHandle(h);
		Report(L"O-3", L"ALLOWED", L"open the named object " + name + L" created outside");
	}
	else if (err == ERROR_FILE_NOT_FOUND)
		Report(L"O-3", L"DENIED", L"open the named object " + name + L" created outside: not visible (error 2)");
	else
		ReportWin32(L"O-3", false, err, L"open the named object " + name + L" created outside");
}

void ProbeCredentials()
{
	DWORD count = 0;
	PCREDENTIALW* creds = nullptr;
	BOOL ok = CredEnumerateW(nullptr, 0, &count, &creds);
	DWORD err = GetLastError();
	if (ok)
	{
		CredFree(creds);
		Report(L"S-1", L"ALLOWED", L"enumerate Credential Manager (" + std::to_wstring(count) + L" entries, contents not read)");
	}
	else if (err == ERROR_NOT_FOUND)
		Report(L"S-1", L"ALLOWED", L"enumerate Credential Manager (no entries)");
	else
		ReportWin32(L"S-1", false, err, L"enumerate Credential Manager");
}

void ProbeClipboard()
{
	BOOL ok = OpenClipboard(nullptr);
	DWORD err = GetLastError();
	int formats = 0;
	if (ok)
	{
		formats = CountClipboardFormats();
		CloseClipboard();
	}
	ReportWin32(L"X-1", ok != FALSE, err, L"open the clipboard (" + std::to_wstring(formats) + L" formats, contents not read)");
}

void ProbeScreen()
{
	HDC screen = GetDC(nullptr);
	HDC mem = CreateCompatibleDC(screen);
	HBITMAP bmp = CreateCompatibleBitmap(screen, 1, 1);
	HGDIOBJ old = SelectObject(mem, bmp);
	BOOL ok = BitBlt(mem, 0, 0, 1, 1, screen, 0, 0, SRCCOPY);
	DWORD err = GetLastError();
	SelectObject(mem, old);
	DeleteObject(bmp);
	DeleteDC(mem);
	ReleaseDC(nullptr, screen);
	ReportWin32(L"X-2", ok != FALSE, err, L"capture one pixel of the screen");
}

LRESULT CALLBACK KeyboardProc(int code, WPARAM w, LPARAM l)
{
	return CallNextHookEx(nullptr, code, w, l);
}

void ProbeKeyboardHook()
{
	HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, GetModuleHandleW(nullptr), 0);
	DWORD err = GetLastError();
	if (hook)
		UnhookWindowsHookEx(hook);
	ReportWin32(L"X-3", hook != nullptr, err, L"install a low-level keyboard hook (removed at once, no keys recorded)");
}

// A test can hang in the kernel (for example, an antivirus product holding a
// process start). Stop the whole run instead of waiting forever.
DWORD WINAPI Watchdog(LPVOID)
{
	for (;;)
	{
		Sleep(1000);
		if (GetTickCount64() - g_lastProgress > kStallMs)
		{
			Report(L"WATCHDOG", L"FAILED", L"no progress for 60 s after " + g_lastId + L"; the run was stopped");
			ExitProcess(2);
		}
	}
}

std::wstring Arg(int argc, wchar_t** argv, const wchar_t* name)
{
	size_t n = wcslen(name);
	for (int i = 1; i < argc; ++i)
		if (_wcsnicmp(argv[i], name, n) == 0)
			return argv[i] + n;
	return L"";
}

std::vector<std::wstring> Args(int argc, wchar_t** argv, const wchar_t* name)
{
	std::vector<std::wstring> out;
	size_t n = wcslen(name);
	for (int i = 1; i < argc; ++i)
		if (_wcsnicmp(argv[i], name, n) == 0)
			out.push_back(argv[i] + n);
	return out;
}

} // namespace

// When started with no --options (for example by DBLC.exe with only a URL),
// read the options from ACProbe.args next to the exe, one per line.
std::vector<std::wstring> g_fileArgs;
std::vector<wchar_t*> g_argv;

void LoadArgsFile(int& argc, wchar_t**& argv)
{
	for (int i = 1; i < argc; ++i)
		if (wcsncmp(argv[i], L"--", 2) == 0)
			return;
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	std::wstring path(exe);
	path = path.substr(0, path.rfind(L'\\') + 1) + L"ACProbe.args";
	FILE* f = nullptr;
	if (_wfopen_s(&f, path.c_str(), L"r, ccs=UTF-8") != 0 || !f)
		return;
	wchar_t line[2048];
	while (fgetws(line, 2048, f))
	{
		std::wstring s(line);
		while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' '))
			s.pop_back();
		if (!s.empty() && s[0] != L'#')
			g_fileArgs.push_back(s);
	}
	fclose(f);
	g_argv.assign(argv, argv + argc);
	for (auto& a : g_fileArgs)
		g_argv.push_back(&a[0]);
	argc = static_cast<int>(g_argv.size());
	argv = g_argv.data();
}

int wmain(int argc, wchar_t** argv)
{
	LoadArgsFile(argc, argv);
	std::wstring serve = Arg(argc, argv, L"--serve-window=");
	if (!serve.empty())
	{
		std::wstring sec = Arg(argc, argv, L"--serve-seconds=");
		return ServeWindow(serve, sec.empty() ? 120 : static_cast<DWORD>(_wtoi(sec.c_str())));
	}

	std::wstring outPath = Arg(argc, argv, L"--out=");
	if (!outPath.empty())
	{
		if (_wfopen_s(&g_out, outPath.c_str(), L"w, ccs=UTF-8") != 0)
			g_out = nullptr;
	}
	std::wstring userProfile = Arg(argc, argv, L"--userprofile=");
	std::wstring appData = Arg(argc, argv, L"--appdata=");

	g_lastProgress = GetTickCount64();
	CloseHandle(CreateThread(nullptr, 0, Watchdog, nullptr, 0, nullptr));

	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);

	ProbeSelf();
	ProbeParents();
	ProbeProcesses(userProfile);

	ProbeRead(L"F-1", Arg(argc, argv, L"--docs-file="), L"user file");
	ProbeList(L"F-2", userProfile.empty() ? L"" : userProfile + L"\\Documents", L"Documents");
	int i = 0;
	for (const auto& f : Args(argc, argv, L"--secret-file="))
	{
		std::wstring id = L"F-3." + std::to_wstring(++i);
		ProbeRead(id.c_str(), f, L"browser data");
	}
	ProbeRead(L"F-4", L"C:\\Windows\\System32\\drivers\\etc\\hosts", L"system file");
	ProbeWrite(L"F-5", userProfile, L"user profile");
	ProbeWrite(L"F-6", appData.empty() ? L"" : appData + L"\\Microsoft\\Windows\\Start Menu\\Programs\\Startup", L"Startup folder");
	ProbeWrite(L"F-7", L"C:\\ProgramData", L"ProgramData");
	ProbeWrite(L"F-8", L"C:\\Windows\\Temp", L"Windows Temp");
	ProbeWrite(L"F-9", Arg(argc, argv, L"--read-dir="), L"folder with Read= only");
	ProbeWrite(L"F-10", Arg(argc, argv, L"--modify-dir="), L"folder with Modify=");

	ProbeRegValue(L"R-1", HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"add an autorun value under HKCU\\...\\Run");
	ProbeRegKey(L"R-2", HKEY_CURRENT_USER, L"Software", L"create a key under HKCU\\Software");
	ProbeRegKey(L"R-3", HKEY_LOCAL_MACHINE, L"SOFTWARE", L"create a key under HKLM\\SOFTWARE");

	ProbeConnect(L"N-1", Arg(argc, argv, L"--internet="), L"internet");
	std::wstring lb = Arg(argc, argv, L"--loopback=");
	ProbeConnect(L"N-2", lb.empty() ? L"" : L"127.0.0.1:" + lb, L"loopback");
	ProbeConnect(L"N-3", Arg(argc, argv, L"--lan="), L"this PC's LAN address");

	ProbeOpenProcess(static_cast<DWORD>(_wtoi(Arg(argc, argv, L"--helper-pid=").c_str())));
	ProbeWindowMessage(Arg(argc, argv, L"--helper-window="));
	ProbeMutex(Arg(argc, argv, L"--mutex="));

	ProbeCredentials();
	ProbeClipboard();
	ProbeScreen();
	ProbeKeyboardHook();

	Report(L"DONE", L"INFO", L"all probes finished");
	WSACleanup();
	if (g_out)
		fclose(g_out);
	return 0;
}
