// Chronos.exe - AppContainer launcher for Chronos
//
// ChronosN.exe を AppContainer の中で起動するランチャー。
// ThinApp 版の Chronos.exe（パッケージ）と同じ位置づけで、ChronosN.exe と同じフォルダに置く。
// AppContainer の外で直接起動された ChronosN.exe は、同じフォルダの Chronos.exe を起動するので、
// どちらから起動しても AppContainer の中で動く。
//
//   1. AppContainer プロファイルを作成する（既にあれば SID を取得するだけ）
//   2. 設定ファイルに書かれたフォルダへ、この AppContainer SID のアクセス許可を付与する
//   3. 指定したケイパビリティを付けて、ターゲットを AppContainer の中で起動する
//   4. 起動したプロセスのトークンが AppContainer になっているかを確認して表示する
//
// 使い方:
//   Chronos.exe [/ac:config=<ini>] [/ac:wait] [/ac:info] [/ac:reset] [Chronos への引数...]
//
//   /ac: で始まる引数はランチャー自身のオプション。それ以降の引数は加工せずにそのままターゲットへ渡す。
//
// 詳細は README.md を参照。

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <userenv.h>
#include <sddl.h>
#include <aclapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <objbase.h>

#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")

namespace
{

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------

// GUI アプリなので、標準出力は次の場合だけ使う。
//   * 標準出力がファイルやパイプにリダイレクトされている
//   * コンソールから起動され、親のコンソールに接続できた
// それ以外（エクスプローラーや ChronosN.exe からの起動）では、OutputDebugString にだけ出力する。
// エラーは、出力がリダイレクトされている場合を除き、メッセージボックスでも知らせる。
bool g_hasOutput = false;
bool g_redirected = false;
std::wstring g_lastError;

void SetupOutput()
{
	HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
	if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN)
	{
		g_hasOutput = true;
		g_redirected = true;
		return;
	}
	if (AttachConsole(ATTACH_PARENT_PROCESS))
	{
		FILE* f = nullptr;
		if (_wfreopen_s(&f, L"CONOUT$", L"w", stdout) == 0)
		{
			g_hasOutput = true;
			fwprintf(stdout, L"\n");
		}
	}
}

void Log(const wchar_t* fmt, ...)
{
	wchar_t buf[2048];
	va_list ap;
	va_start(ap, fmt);
	_vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
	va_end(ap);
	if (wcsncmp(buf, L"ERROR", 5) == 0)
		g_lastError = buf;
	if (g_hasOutput)
	{
		fwprintf(stdout, L"[ChronosAC] %s\n", buf);
		fflush(stdout);
	}
	std::wstring dbg = L"[ChronosAC] ";
	dbg += buf;
	dbg += L"\n";
	OutputDebugStringW(dbg.c_str());
}

std::wstring ErrorText(DWORD err)
{
	wchar_t* msg = nullptr;
	FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
		nullptr, err, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
	std::wstring text;
	wchar_t head[32];
	swprintf_s(head, L"0x%08lx", err);
	text = head;
	if (msg)
	{
		text += L" ";
		text += msg;
		LocalFree(msg);
		while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' '))
			text.pop_back();
	}
	return text;
}

// ---------------------------------------------------------------------------
// String / path helpers
// ---------------------------------------------------------------------------

std::wstring Trim(const std::wstring& s)
{
	const wchar_t* ws = L" \t\r\n";
	size_t b = s.find_first_not_of(ws);
	if (b == std::wstring::npos)
		return L"";
	size_t e = s.find_last_not_of(ws);
	return s.substr(b, e - b + 1);
}

bool StartsWithI(const std::wstring& s, const wchar_t* prefix)
{
	size_t n = wcslen(prefix);
	return s.size() >= n && _wcsnicmp(s.c_str(), prefix, n) == 0;
}

std::vector<std::wstring> SplitList(const std::wstring& s)
{
	std::vector<std::wstring> out;
	size_t pos = 0;
	while (pos <= s.size())
	{
		size_t next = s.find_first_of(L",;", pos);
		std::wstring item = Trim(s.substr(pos, next == std::wstring::npos ? std::wstring::npos : next - pos));
		if (!item.empty())
			out.push_back(item);
		if (next == std::wstring::npos)
			break;
		pos = next + 1;
	}
	return out;
}

std::wstring ModuleDir()
{
	wchar_t path[MAX_PATH * 4] = {};
	GetModuleFileNameW(nullptr, path, _countof(path));
	PathRemoveFileSpecW(path);
	return path;
}

std::wstring DirOf(const std::wstring& path)
{
	std::vector<wchar_t> buf(path.begin(), path.end());
	buf.push_back(L'\0');
	PathRemoveFileSpecW(buf.data());
	return buf.data();
}

std::wstring ReplaceAllI(std::wstring s, const std::wstring& from, const std::wstring& to)
{
	if (from.empty())
		return s;
	size_t pos = 0;
	for (;;)
	{
		// case-insensitive search
		size_t found = std::wstring::npos;
		for (size_t i = pos; i + from.size() <= s.size(); ++i)
		{
			if (_wcsnicmp(s.c_str() + i, from.c_str(), from.size()) == 0)
			{
				found = i;
				break;
			}
		}
		if (found == std::wstring::npos)
			break;
		s.replace(found, from.size(), to);
		pos = found + to.size();
	}
	return s;
}

std::wstring ExpandEnv(const std::wstring& s)
{
	DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
	if (n == 0)
		return s;
	std::vector<wchar_t> buf(n + 1);
	ExpandEnvironmentStringsW(s.c_str(), buf.data(), n + 1);
	return buf.data();
}

// 相対パスは base からの相対として解決し、正規化した絶対パスを返す。
std::wstring ResolvePath(const std::wstring& path, const std::wstring& base)
{
	std::wstring p = path;
	if (PathIsRelativeW(p.c_str()))
		p = base + L"\\" + p;
	wchar_t full[MAX_PATH * 4] = {};
	DWORD n = GetFullPathNameW(p.c_str(), _countof(full), full, nullptr);
	if (n == 0 || n >= _countof(full))
		return p;
	return full;
}

std::wstring SidToString(PSID sid)
{
	LPWSTR str = nullptr;
	if (!ConvertSidToStringSidW(sid, &str))
		return L"(invalid sid)";
	std::wstring s = str;
	LocalFree(str);
	return s;
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

// コマンドラインの先頭から count 個の引数を読み飛ばした残りを、そのまま返す。
// （引用符の扱いは CommandLineToArgvW と同じく、空白区切り・ダブルクォート内の空白は区切らない）
const wchar_t* SkipArgs(const wchar_t* cmd, int count)
{
	const wchar_t* p = cmd;
	for (int i = 0; i < count && *p; ++i)
	{
		while (*p == L' ' || *p == L'\t')
			++p;
		bool inQuote = false;
		while (*p && (inQuote || (*p != L' ' && *p != L'\t')))
		{
			if (*p == L'\\' && p[1] == L'"')
			{
				p += 2;
				continue;
			}
			if (*p == L'"')
				inQuote = !inQuote;
			++p;
		}
	}
	while (*p == L' ' || *p == L'\t')
		++p;
	return p;
}

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

enum class AccessMode
{
	Read,   // 読み取り + 実行
	Modify, // 読み取り + 書き込み + 実行 + 削除
};

struct AccessEntry
{
	AccessMode mode;
	std::wstring rawPath;
	std::wstring path; // 展開後の絶対パス
};

struct Config
{
	std::wstring iniPath;
	bool iniFound = false;

	std::wstring containerName = L"Chronos.AppContainer";
	std::wstring displayName = L"Chronos (AppContainer)";
	std::wstring description = L"Chronos running inside an AppContainer";

	std::wstring target;     // 起動する exe の絶対パス
	std::wstring workingDir; // 作業フォルダー
	std::vector<std::wstring> capabilities;
	bool lessPrivileged = false; // LPAC (ALL APPLICATION PACKAGES を外す)
	bool wait = false;
	std::wstring chronosConfig; // Chronos に /ChronosConfig= で渡す設定ファイル（空なら渡さない）
	std::vector<AccessEntry> access;
};

std::wstring IniString(const std::wstring& ini, const wchar_t* section, const wchar_t* key, const wchar_t* def)
{
	std::vector<wchar_t> buf(32768);
	GetPrivateProfileStringW(section, key, def, buf.data(), static_cast<DWORD>(buf.size()), ini.c_str());
	return Trim(buf.data());
}

bool IniBool(const std::wstring& ini, const wchar_t* section, const wchar_t* key, bool def)
{
	std::wstring v = IniString(ini, section, key, def ? L"1" : L"0");
	return v == L"1" || _wcsicmp(v.c_str(), L"true") == 0 || _wcsicmp(v.c_str(), L"yes") == 0;
}

Config LoadConfig(const std::wstring& iniPath)
{
	Config cfg;
	cfg.iniPath = iniPath;
	cfg.iniFound = PathFileExistsW(iniPath.c_str()) != FALSE;

	const std::wstring launcherDir = ModuleDir();
	const std::wstring iniDir = DirOf(iniPath);

	const wchar_t* S = L"Launcher";
	cfg.containerName = IniString(iniPath, S, L"ContainerName", cfg.containerName.c_str());
	cfg.displayName = IniString(iniPath, S, L"DisplayName", cfg.displayName.c_str());
	cfg.description = IniString(iniPath, S, L"Description", cfg.description.c_str());

	std::wstring target = ExpandEnv(IniString(iniPath, S, L"Target", L"ChronosN.exe"));
	target = ReplaceAllI(target, L"{LauncherDir}", launcherDir);
	cfg.target = ResolvePath(target, iniDir);
	const std::wstring targetDir = DirOf(cfg.target);

	std::wstring wd = ExpandEnv(IniString(iniPath, S, L"WorkingDir", L"{TargetDir}"));
	wd = ReplaceAllI(wd, L"{TargetDir}", targetDir);
	wd = ReplaceAllI(wd, L"{LauncherDir}", launcherDir);
	cfg.workingDir = ResolvePath(wd, iniDir);

	cfg.capabilities = SplitList(IniString(iniPath, S, L"Capabilities", L"internetClient"));
	cfg.lessPrivileged = IniBool(iniPath, S, L"LessPrivileged", false);
	cfg.wait = IniBool(iniPath, S, L"Wait", false);

	// AppContainer の外にある設定ファイルを Chronos に読ませる。
	// AppContainer の中では %LOCALAPPDATA% が振り替えられるため、何もしないと Chronos は
	// Packages\<名前>\AC\Chronos\Chronos.conf を使い、外の設定を読まない。
	// ここで指定したファイルには読み取りの許可だけを付ける。Chronos は読み込んだ設定を
	// AppContainer の中の Chronos.conf に保存するので、指定したファイルは書き換えられない。
	std::wstring chronosConfig = ExpandEnv(IniString(iniPath, S, L"ChronosConfig", L""));
	if (!chronosConfig.empty())
	{
		chronosConfig = ReplaceAllI(chronosConfig, L"{TargetDir}", targetDir);
		chronosConfig = ReplaceAllI(chronosConfig, L"{LauncherDir}", launcherDir);
		chronosConfig = ResolvePath(chronosConfig, iniDir);
		if (PathFileExistsW(chronosConfig.c_str()))
		{
			cfg.chronosConfig = chronosConfig;
			cfg.access.push_back(AccessEntry{AccessMode::Read, L"(ChronosConfig)", chronosConfig});
		}
		else
		{
			Log(L"WARN: ChronosConfig not found, ignored: %s", chronosConfig.c_str());
		}
	}

	// [Access] は同じキーを複数行書けるように、セクション全体を読む。
	std::vector<wchar_t> sec(65536);
	DWORD n = cfg.iniFound
		? GetPrivateProfileSectionW(L"Access", sec.data(), static_cast<DWORD>(sec.size()), iniPath.c_str())
		: 0;
	if (n == 0 && !cfg.iniFound)
	{
		// ini が無い場合の既定値。
		// %LOCALAPPDATA% は AppContainer の中では Packages\<名前>\AC に振り替えられるため、
		// Chronos のユーザーデータ用の許可は不要。
		static const wchar_t defaults[] = L"Read={TargetDir}\0";
		memcpy(sec.data(), defaults, sizeof(defaults));
	}
	for (const wchar_t* p = sec.data(); *p; p += wcslen(p) + 1)
	{
		std::wstring line = Trim(p);
		if (line.empty() || line[0] == L';' || line[0] == L'#')
			continue;
		size_t eq = line.find(L'=');
		if (eq == std::wstring::npos)
			continue;
		std::wstring key = Trim(line.substr(0, eq));
		std::wstring value = Trim(line.substr(eq + 1));
		AccessEntry e;
		if (_wcsicmp(key.c_str(), L"Read") == 0)
			e.mode = AccessMode::Read;
		else if (_wcsicmp(key.c_str(), L"Modify") == 0)
			e.mode = AccessMode::Modify;
		else
		{
			Log(L"WARN: unknown key in [Access]: %s (use Read= or Modify=)", key.c_str());
			continue;
		}
		e.rawPath = value;
		std::wstring v = ExpandEnv(value);
		v = ReplaceAllI(v, L"{TargetDir}", targetDir);
		v = ReplaceAllI(v, L"{LauncherDir}", launcherDir);
		e.path = ResolvePath(v, iniDir);
		cfg.access.push_back(e);
	}
	return cfg;
}

// ---------------------------------------------------------------------------
// AppContainer profile / capabilities
// ---------------------------------------------------------------------------

// AppContainer プロファイルを作成する。既に存在する場合は名前から SID を導出する。
// 戻り値の SID は FreeSid で解放する。
PSID CreateOrOpenAppContainer(const Config& cfg)
{
	PSID sid = nullptr;
	HRESULT hr = CreateAppContainerProfile(cfg.containerName.c_str(), cfg.displayName.c_str(),
		cfg.description.c_str(), nullptr, 0, &sid);
	if (SUCCEEDED(hr))
	{
		Log(L"Created AppContainer profile: %s", cfg.containerName.c_str());
		return sid;
	}
	if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
	{
		hr = DeriveAppContainerSidFromAppContainerName(cfg.containerName.c_str(), &sid);
		if (SUCCEEDED(hr))
		{
			Log(L"Using existing AppContainer profile: %s", cfg.containerName.c_str());
			return sid;
		}
	}
	Log(L"ERROR: CreateAppContainerProfile failed: hr=0x%08lx", static_cast<unsigned long>(hr));
	return nullptr;
}

using DeriveCapabilitySidsFromNameFn = BOOL(WINAPI*)(LPCWSTR, PSID**, DWORD*, PSID**, DWORD*);

// ケイパビリティ名（internetClient など）または SID 文字列（S-1-15-3-...）を SID に変換する。
// 戻り値の SID は LocalFree で解放する。
PSID CapabilityToSid(const std::wstring& name)
{
	if (StartsWithI(name, L"S-1-"))
	{
		PSID sid = nullptr;
		if (ConvertStringSidToSidW(name.c_str(), &sid))
			return sid;
		Log(L"ERROR: invalid capability SID: %s (%s)", name.c_str(), ErrorText(GetLastError()).c_str());
		return nullptr;
	}

	static DeriveCapabilitySidsFromNameFn derive = reinterpret_cast<DeriveCapabilitySidsFromNameFn>(
		GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "DeriveCapabilitySidsFromName"));
	if (!derive)
	{
		Log(L"ERROR: DeriveCapabilitySidsFromName is not available on this OS");
		return nullptr;
	}

	PSID* groupSids = nullptr;
	DWORD groupCount = 0;
	PSID* capSids = nullptr;
	DWORD capCount = 0;
	if (!derive(name.c_str(), &groupSids, &groupCount, &capSids, &capCount))
	{
		Log(L"ERROR: DeriveCapabilitySidsFromName(%s) failed: %s", name.c_str(), ErrorText(GetLastError()).c_str());
		return nullptr;
	}

	PSID result = nullptr;
	if (capCount > 0)
	{
		DWORD len = GetLengthSid(capSids[0]);
		result = LocalAlloc(LPTR, len);
		if (result)
			CopySid(len, result, capSids[0]);
	}
	for (DWORD i = 0; i < groupCount; ++i)
		LocalFree(groupSids[i]);
	LocalFree(groupSids);
	for (DWORD i = 0; i < capCount; ++i)
		LocalFree(capSids[i]);
	LocalFree(capSids);
	return result;
}

// ---------------------------------------------------------------------------
// ACL
// ---------------------------------------------------------------------------

DWORD AccessMask(AccessMode mode)
{
	switch (mode)
	{
	case AccessMode::Modify:
		return FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE;
	case AccessMode::Read:
	default:
		return FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
	}
}

// path の DACL に sid のエントリを追加（grant=true）または削除（grant=false）する。
bool UpdateAcl(const std::wstring& path, PSID sid, AccessMode mode, bool grant)
{
	DWORD attrs = GetFileAttributesW(path.c_str());
	if (attrs == INVALID_FILE_ATTRIBUTES)
	{
		Log(L"WARN: path not found, skipped: %s", path.c_str());
		return false;
	}
	const bool isDir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;

	PACL oldDacl = nullptr;
	PSECURITY_DESCRIPTOR sd = nullptr;
	DWORD err = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
		nullptr, nullptr, &oldDacl, nullptr, &sd);
	if (err != ERROR_SUCCESS)
	{
		Log(L"ERROR: GetNamedSecurityInfo(%s): %s", path.c_str(), ErrorText(err).c_str());
		return false;
	}

	EXPLICIT_ACCESSW ea = {};
	ea.grfAccessPermissions = grant ? AccessMask(mode) : 0;
	ea.grfAccessMode = grant ? GRANT_ACCESS : REVOKE_ACCESS;
	ea.grfInheritance = isDir ? SUB_CONTAINERS_AND_OBJECTS_INHERIT : NO_INHERITANCE;
	ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
	ea.Trustee.TrusteeType = TRUSTEE_IS_GROUP;
	ea.Trustee.ptstrName = static_cast<LPWSTR>(sid);

	PACL newDacl = nullptr;
	err = SetEntriesInAclW(1, &ea, oldDacl, &newDacl);
	if (err == ERROR_SUCCESS)
	{
		err = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
			nullptr, nullptr, newDacl, nullptr);
	}
	if (newDacl)
		LocalFree(newDacl);
	if (sd)
		LocalFree(sd);

	if (err != ERROR_SUCCESS)
	{
		Log(L"ERROR: %s ACL on %s: %s", grant ? L"grant" : L"revoke", path.c_str(), ErrorText(err).c_str());
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void PrintConfig(const Config& cfg)
{
	Log(L"Config file   : %s%s", cfg.iniPath.c_str(), cfg.iniFound ? L"" : L" (not found, using defaults)");
	Log(L"Container     : %s", cfg.containerName.c_str());
	Log(L"Target        : %s", cfg.target.c_str());
	Log(L"WorkingDir    : %s", cfg.workingDir.c_str());
	std::wstring caps;
	for (const auto& c : cfg.capabilities)
	{
		if (!caps.empty())
			caps += L", ";
		caps += c;
	}
	Log(L"Capabilities  : %s", caps.empty() ? L"(none)" : caps.c_str());
	Log(L"LessPrivileged: %s", cfg.lessPrivileged ? L"yes" : L"no");
	Log(L"ChronosConfig : %s", cfg.chronosConfig.empty() ? L"(none)" : cfg.chronosConfig.c_str());
	for (const auto& a : cfg.access)
		Log(L"Access %-6s : %s", a.mode == AccessMode::Modify ? L"Modify" : L"Read", a.path.c_str());
}

void PrintContainerInfo(PSID sid)
{
	std::wstring sidStr = SidToString(sid);
	Log(L"Container SID : %s", sidStr.c_str());

	PWSTR folder = nullptr;
	if (SUCCEEDED(GetAppContainerFolderPath(sidStr.c_str(), &folder)) && folder)
	{
		Log(L"Container dir : %s", folder);
		CoTaskMemFree(folder);
	}
	wchar_t objPath[MAX_PATH] = {};
	ULONG len = 0;
	if (GetAppContainerNamedObjectPath(nullptr, sid, _countof(objPath), objPath, &len))
		Log(L"Named objects : %s", objPath);
}

int Reset(const Config& cfg)
{
	PSID sid = nullptr;
	HRESULT hr = DeriveAppContainerSidFromAppContainerName(cfg.containerName.c_str(), &sid);
	if (FAILED(hr))
	{
		Log(L"ERROR: DeriveAppContainerSidFromAppContainerName failed: hr=0x%08lx", static_cast<unsigned long>(hr));
		return 1;
	}
	for (const auto& a : cfg.access)
	{
		if (UpdateAcl(a.path, sid, a.mode, false))
			Log(L"Revoked access: %s", a.path.c_str());
	}
	FreeSid(sid);

	hr = DeleteAppContainerProfile(cfg.containerName.c_str());
	if (FAILED(hr))
	{
		Log(L"ERROR: DeleteAppContainerProfile failed: hr=0x%08lx", static_cast<unsigned long>(hr));
		return 1;
	}
	Log(L"Deleted AppContainer profile: %s", cfg.containerName.c_str());
	return 0;
}

// 起動したプロセスのトークンを調べ、本当に AppContainer の中で動いているかを確認する。
void VerifyChildToken(HANDLE process)
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(process, TOKEN_QUERY, &token))
	{
		Log(L"WARN: OpenProcessToken(child) failed: %s", ErrorText(GetLastError()).c_str());
		return;
	}
	DWORD isAc = 0;
	DWORD len = 0;
	if (GetTokenInformation(token, TokenIsAppContainer, &isAc, sizeof(isAc), &len))
		Log(L"Child token   : TokenIsAppContainer=%lu", isAc);

	BYTE buf[512] = {};
	if (GetTokenInformation(token, TokenAppContainerSid, buf, sizeof(buf), &len))
	{
		auto* info = reinterpret_cast<TOKEN_APPCONTAINER_INFORMATION*>(buf);
		if (info->TokenAppContainer)
			Log(L"Child token   : AppContainerSid=%s", SidToString(info->TokenAppContainer).c_str());
	}

	DWORD level = 0;
	TOKEN_MANDATORY_LABEL* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf);
	if (GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &len))
	{
		level = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
		Log(L"Child token   : IntegrityLevel=0x%04lx%s", level, level == SECURITY_MANDATORY_LOW_RID ? L" (Low)" : L"");
	}
	CloseHandle(token);
}

int Launch(const Config& cfg, const wchar_t* passThroughArgs, bool forceWait)
{
	if (!PathFileExistsW(cfg.target.c_str()))
	{
		Log(L"ERROR: target not found: %s", cfg.target.c_str());
		return 1;
	}

	// ターゲットがランチャー自身だと、起動を繰り返してしまうので拒否する。
	{
		wchar_t self[MAX_PATH * 4] = {};
		wchar_t selfFull[MAX_PATH * 4] = {};
		wchar_t targetFull[MAX_PATH * 4] = {};
		GetModuleFileNameW(nullptr, self, _countof(self));
		GetFullPathNameW(self, _countof(selfFull), selfFull, nullptr);
		GetFullPathNameW(cfg.target.c_str(), _countof(targetFull), targetFull, nullptr);
		if (_wcsicmp(selfFull, targetFull) == 0)
		{
			Log(L"ERROR: target is the launcher itself: %s", cfg.target.c_str());
			return 1;
		}
	}

	PSID containerSid = CreateOrOpenAppContainer(cfg);
	if (!containerSid)
		return 1;
	PrintContainerInfo(containerSid);

	// アクセス許可の付与
	for (const auto& a : cfg.access)
	{
		if (a.mode == AccessMode::Modify && !PathFileExistsW(a.path.c_str()))
		{
			int r = SHCreateDirectoryExW(nullptr, a.path.c_str(), nullptr);
			if (r == ERROR_SUCCESS)
				Log(L"Created folder: %s", a.path.c_str());
		}
		if (UpdateAcl(a.path, containerSid, a.mode, true))
			Log(L"Granted %s: %s", a.mode == AccessMode::Modify ? L"Modify" : L"Read", a.path.c_str());
	}

	// ケイパビリティ
	std::vector<SID_AND_ATTRIBUTES> caps;
	for (const auto& name : cfg.capabilities)
	{
		PSID capSid = CapabilityToSid(name);
		if (capSid)
		{
			caps.push_back({capSid, SE_GROUP_ENABLED});
			Log(L"Capability    : %s = %s", name.c_str(), SidToString(capSid).c_str());
		}
	}

	SECURITY_CAPABILITIES sc = {};
	sc.AppContainerSid = containerSid;
	sc.Capabilities = caps.empty() ? nullptr : caps.data();
	sc.CapabilityCount = static_cast<DWORD>(caps.size());

	// 属性リスト
	DWORD attrCount = cfg.lessPrivileged ? 2 : 1;
	SIZE_T attrSize = 0;
	InitializeProcThreadAttributeList(nullptr, attrCount, 0, &attrSize);
	std::vector<BYTE> attrBuf(attrSize);
	auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());

	int exitCode = 1;
	DWORD lpacPolicy = PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT;
	if (!InitializeProcThreadAttributeList(attrList, attrCount, 0, &attrSize))
	{
		Log(L"ERROR: InitializeProcThreadAttributeList: %s", ErrorText(GetLastError()).c_str());
	}
	else
	{
		bool ok = UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
			&sc, sizeof(sc), nullptr, nullptr) != FALSE;
		if (ok && cfg.lessPrivileged)
		{
			ok = UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY,
				&lpacPolicy, sizeof(lpacPolicy), nullptr, nullptr) != FALSE;
		}
		if (!ok)
		{
			Log(L"ERROR: UpdateProcThreadAttribute: %s", ErrorText(GetLastError()).c_str());
		}
		else
		{
			std::wstring cmdLine = L"\"" + cfg.target + L"\"";
			// 引数で /ChronosConfig が指定されている場合は、そちらを優先する。
			if (!cfg.chronosConfig.empty() &&
				!(passThroughArgs && StrStrIW(passThroughArgs, L"ChronosConfig")))
			{
				cmdLine += L" /ChronosConfig=\"" + cfg.chronosConfig + L"\"";
			}
			if (passThroughArgs && *passThroughArgs)
			{
				cmdLine += L" ";
				cmdLine += passThroughArgs;
			}
			Log(L"CommandLine   : %s", cmdLine.c_str());

			STARTUPINFOEXW si = {};
			si.StartupInfo.cb = sizeof(si);
			si.lpAttributeList = attrList;
			PROCESS_INFORMATION pi = {};
			std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
			cmdBuf.push_back(L'\0');

			if (!CreateProcessW(cfg.target.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
					EXTENDED_STARTUPINFO_PRESENT, nullptr, cfg.workingDir.c_str(), &si.StartupInfo, &pi))
			{
				Log(L"ERROR: CreateProcess failed: %s", ErrorText(GetLastError()).c_str());
			}
			else
			{
				Log(L"Started PID   : %lu", pi.dwProcessId);
				VerifyChildToken(pi.hProcess);
				exitCode = 0;
				if (cfg.wait || forceWait)
				{
					Log(L"Waiting for the process to exit...");
					WaitForSingleObject(pi.hProcess, INFINITE);
					DWORD code = 0;
					GetExitCodeProcess(pi.hProcess, &code);
					Log(L"Process exited: code=0x%08lx (%lu)", code, code);
					exitCode = static_cast<int>(code);
				}
				CloseHandle(pi.hThread);
				CloseHandle(pi.hProcess);
			}
		}
		DeleteProcThreadAttributeList(attrList);
	}

	for (auto& c : caps)
		LocalFree(c.Sid);
	FreeSid(containerSid);
	return exitCode;
}

void PrintUsage()
{
	const wchar_t* usage =
		L"Usage: Chronos.exe [/ac:config=<ini>] [/ac:wait] [/ac:info] [/ac:reset] [arguments for Chronos...]\n"
		L"  /ac:config=<ini>  Use the given ini file (default: ChronosAC.ini next to Chronos.exe)\n"
		L"  /ac:wait          Wait for the launched process and return its exit code\n"
		L"  /ac:info          Show configuration and container information without launching\n"
		L"  /ac:reset         Revoke granted ACLs and delete the AppContainer profile\n"
		L"  /ac:help          Show this help\n"
		L"Arguments that do not start with /ac: are passed to the target as is.\n";
	if (g_hasOutput)
		fwprintf(stdout, L"%s", usage);
	else
		MessageBoxW(nullptr, usage, L"Chronos", MB_OK | MB_ICONINFORMATION);
}

int Run(int argc, wchar_t** argv)
{
	std::wstring iniPath = ModuleDir() + L"\\ChronosAC.ini";
	bool optWait = false;
	bool optInfo = false;
	bool optReset = false;

	// 先頭に並んだ /ac: オプションだけを解釈する
	int launcherArgs = 0;
	for (int i = 1; i < argc; ++i)
	{
		std::wstring a = argv[i];
		if (!StartsWithI(a, L"/ac:"))
			break;
		++launcherArgs;
		if (StartsWithI(a, L"/ac:config="))
			iniPath = ResolvePath(ExpandEnv(a.substr(11)), ModuleDir());
		else if (_wcsicmp(a.c_str(), L"/ac:wait") == 0)
			optWait = true;
		else if (_wcsicmp(a.c_str(), L"/ac:info") == 0)
			optInfo = true;
		else if (_wcsicmp(a.c_str(), L"/ac:reset") == 0)
			optReset = true;
		else if (_wcsicmp(a.c_str(), L"/ac:help") == 0)
		{
			PrintUsage();
			return 0;
		}
		else
		{
			Log(L"ERROR: unknown option: %s", a.c_str());
			if (g_hasOutput)  // コンソールが無い場合は、エラーのメッセージボックスだけを出す
				PrintUsage();
			return 2;
		}
	}

	Config cfg = LoadConfig(iniPath);
	PrintConfig(cfg);

	if (optReset)
		return Reset(cfg);

	if (optInfo)
	{
		PSID sid = nullptr;
		if (SUCCEEDED(DeriveAppContainerSidFromAppContainerName(cfg.containerName.c_str(), &sid)))
		{
			PrintContainerInfo(sid);
			FreeSid(sid);
		}
		return 0;
	}

	const wchar_t* passThrough = SkipArgs(GetCommandLineW(), 1 + launcherArgs);
	return Launch(cfg, passThrough, optWait);
}

} // namespace

// サブシステムは Windows（GUI）。エントリポイントは wmainCRTStartup（vcxproj で指定）。
int wmain(int argc, wchar_t** argv)
{
	SetupOutput();
	int rc = Run(argc, argv);
	if (rc != 0 && !g_redirected && !g_lastError.empty())
	{
		std::wstring msg = L"Chronos を AppContainer の中で起動できませんでした。\n\n";
		msg += g_lastError;
		MessageBoxW(nullptr, msg.c_str(), L"Chronos", MB_OK | MB_ICONERROR);
	}
	return rc;
}
