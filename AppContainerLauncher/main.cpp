// Chronos.exe - AppContainer launcher for Chronos
//
// ChronosN.exe を AppContainer の中で起動するランチャー。
// ThinApp 版の Chronos.exe（パッケージ）と同じ位置づけで、ChronosN.exe と同じフォルダに置く。
// AppContainer の外で直接起動された ChronosN.exe は、同じフォルダの Chronos.exe を起動するので、
// どちらから起動しても AppContainer の中で動く。
//
//   1. AppContainer プロファイルを作成する（既にあれば SID を取得するだけ）
//   2. ChronosN.exe のフォルダーを中から読めるようにする（すでに読める場合は何も変えない）
//   3. 設定ファイルで指定したケイパビリティを付けて、ターゲットを AppContainer の中で起動する
//   4. 起動したプロセスのトークンが AppContainer になっているかを確認して表示する
//   5. ChFiler.exe があれば、Chronos が終わるまで残り、Chronos からの依頼を受けて
//      ファイルマネージャーを AppContainer の外で開く
//
// 使い方:
//   Chronos.exe [/ac:wait] [/ac:info] [/ac:reset] [/ac:filemanager] [Chronos への引数...]
//
//   /ac: で始まる引数はランチャー自身のオプション。それ以降の引数は加工せずにそのままターゲットへ渡す。
//
// 製品版（Release）が設定ファイル（ChronosAC.ini）から読むのは、Capabilities= だけ。
// 隔離を緩める設定を、利用者が変えられないようにするため、/ac:config= も使えない。
// コンテナーの名前やアクセス許可などを変えられるのは、開発用（Debug）だけ。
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
#include <tlhelp32.h>
#include <objbase.h>

#include <clocale>
#include <cstdio>
#include <cwchar>
#include <string>
#include <thread>
#include <vector>

#include "FileManagerPipe.h"

#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")

namespace
{

#ifdef _DEBUG
const bool kDeveloperBuild = true;
#else
const bool kDeveloperBuild = false;
#endif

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
// メッセージボックスの 1 行目。起動以外の処理（/ac:reset）で失敗した場合に差し替える。
std::wstring g_errorSummary = L"Chronos を AppContainer の中で起動できませんでした。";
// エラーの原因の説明（ini のどのキーを直せばよいかなど）。空なら表示しない。
std::wstring g_errorDetail;
std::wstring g_iniPath;
// 起動は続けられるが、設定どおりにならない問題。起動した後にまとめて 1 つのメッセージボックスで知らせる。
std::vector<std::wstring> g_warnings;

void SetupOutput()
{
	// 既定の "C" ロケールでは、fwprintf が日本語を含む行を出力できない
	setlocale(LC_CTYPE, "");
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

// ログ（英語）に警告を書き、メッセージボックスに出す説明（日本語）を登録する。
void Warn(const std::wstring& log, const std::wstring& message)
{
	Log(L"WARN: %s", log.c_str());
	g_warnings.push_back(message);
}

std::wstring WarningText()
{
	std::wstring text;
	for (const auto& w : g_warnings)
		text += L"\n・" + w;
	return text;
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
	std::wstring iniEncoding;

	std::wstring containerName = L"Chronos.AppContainer";
	std::wstring displayName = L"Chronos (AppContainer)";
	std::wstring description = L"Chronos running inside an AppContainer";

	std::wstring target;     // 起動する exe の絶対パス
	std::wstring workingDir; // 作業フォルダー
	std::vector<std::wstring> capabilities;
	bool lessPrivileged = false; // LPAC (ALL APPLICATION PACKAGES を外す)
	bool wait = false;
	std::wstring chronosConfig; // Chronos に /ChronosConfig= で渡す設定ファイル（空なら渡さない）
	std::wstring fileManager;   // AppContainer の外で開くファイルマネージャー（空なら使わない）
	std::vector<AccessEntry> access;
};

// ini ファイルの内容。
// GetPrivateProfileString 系の API は UTF-8 に対応していない（BOM の無いファイルは ANSI コードページとして読む）
// ため、自前で読み込む。書式の解釈は API に合わせている（同じセクションやキーが重複したら最初のものを使う）。
struct IniFile
{
	struct Section
	{
		std::wstring name;
		std::vector<std::wstring> lines; // 空行とコメントを除いた行
	};
	std::vector<Section> sections;
	std::vector<std::wstring> orphanLines; // 最初のセクションより前にある行
	const wchar_t* encoding = L"";

	const Section* Find(const wchar_t* name) const
	{
		for (const auto& sec : sections)
			if (_wcsicmp(sec.name.c_str(), name) == 0)
				return &sec;
		return nullptr;
	}
};

bool DecodeBytes(UINT codePage, DWORD flags, const char* data, size_t size, std::wstring& out)
{
	out.clear();
	if (size == 0)
		return true;
	int n = MultiByteToWideChar(codePage, flags, data, static_cast<int>(size), nullptr, 0);
	if (n <= 0)
		return false;
	out.resize(n);
	return MultiByteToWideChar(codePage, flags, data, static_cast<int>(size), &out[0], n) == n;
}

// 文字コードは次の順に判別する。
//   1. BOM があれば、それに従う（UTF-8 / UTF-16 LE）
//   2. UTF-8 として正しければ UTF-8（ASCII のみの場合を含む）
//   3. それ以外は ANSI コードページ（日本語環境では Shift_JIS）
bool LoadIni(const std::wstring& path, IniFile& ini)
{
	HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE)
	{
		const std::wstring err = ErrorText(GetLastError());
		Warn(L"cannot open the config file: " + err, L"設定ファイルを開けないため、既定値を使います。（" + err + L"）");
		return false;
	}
	std::string bytes;
	char chunk[4096];
	DWORD got = 0;
	BOOL ok;
	while ((ok = ReadFile(h, chunk, sizeof(chunk), &got, nullptr)) != FALSE && got > 0)
		bytes.append(chunk, got);
	DWORD err = ok ? ERROR_SUCCESS : GetLastError();
	CloseHandle(h);
	if (!ok)
	{
		Warn(L"cannot read the config file: " + ErrorText(err),
			L"設定ファイルを読み取れないため、既定値を使います。（" + ErrorText(err) + L"）");
		return false;
	}

	std::wstring text;
	if (bytes.compare(0, 2, "\xFF\xFE") == 0)
	{
		ini.encoding = L"UTF-16 LE";
		text.resize((bytes.size() - 2) / sizeof(wchar_t));
		if (!text.empty())
			memcpy(&text[0], bytes.data() + 2, text.size() * sizeof(wchar_t));
	}
	else if (bytes.compare(0, 3, "\xEF\xBB\xBF") == 0)
	{
		ini.encoding = L"UTF-8 with BOM";
		DecodeBytes(CP_UTF8, 0, bytes.data() + 3, bytes.size() - 3, text);
	}
	else if (DecodeBytes(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), bytes.size(), text))
	{
		ini.encoding = L"UTF-8";
	}
	else
	{
		ini.encoding = L"ANSI";
		DecodeBytes(CP_ACP, 0, bytes.data(), bytes.size(), text);
	}

	size_t pos = 0;
	while (pos < text.size())
	{
		size_t next = text.find_first_of(L"\r\n", pos);
		if (next == std::wstring::npos)
			next = text.size();
		std::wstring line = Trim(text.substr(pos, next - pos));
		pos = next + 1;
		if (line.empty() || line[0] == L';')
			continue;
		if (line[0] == L'[')
		{
			size_t close = line.find(L']');
			IniFile::Section sec;
			sec.name = Trim(line.substr(1, close == std::wstring::npos ? std::wstring::npos : close - 1));
			ini.sections.push_back(sec);
		}
		else if (!ini.sections.empty())
		{
			ini.sections.back().lines.push_back(line);
		}
		else
		{
			ini.orphanLines.push_back(line);
		}
	}
	return true;
}

std::wstring IniString(const IniFile& ini, const wchar_t* section, const wchar_t* key, const wchar_t* def)
{
	const IniFile::Section* sec = ini.Find(section);
	if (sec)
	{
		for (const auto& line : sec->lines)
		{
			size_t eq = line.find(L'=');
			if (eq == std::wstring::npos || _wcsicmp(Trim(line.substr(0, eq)).c_str(), key) != 0)
				continue;
			std::wstring v = Trim(line.substr(eq + 1));
			// 値全体を囲む引用符は外す（GetPrivateProfileString と同じ）
			if (v.size() >= 2 && (v[0] == L'"' || v[0] == L'\'') && v.back() == v[0])
				v = Trim(v.substr(1, v.size() - 2));
			return v;
		}
	}
	return def;
}

bool IniBool(const IniFile& ini, const wchar_t* section, const wchar_t* key, bool def)
{
	std::wstring v = IniString(ini, section, key, def ? L"1" : L"0");
	if (v == L"1" || _wcsicmp(v.c_str(), L"true") == 0 || _wcsicmp(v.c_str(), L"yes") == 0)
		return true;
	if (!v.empty() && v != L"0" && _wcsicmp(v.c_str(), L"false") != 0 && _wcsicmp(v.c_str(), L"no") != 0)
		Warn(std::wstring(L"invalid value, treated as 0: ") + key + L"=" + v,
			std::wstring(key) + L"= の値が正しくないため、0 として扱います：" + v);
	return false;
}

// 読み飛ばされる記述（セクション名やキーの書き間違いなど）を警告する。
// [Access] のキーは、LoadConfig で 1 行ずつ解釈するときに確認する。
void CheckIni(const IniFile& ini)
{
	static const wchar_t* const productKeys[] = {L"Capabilities"};
	static const wchar_t* const developerKeys[] = {
		L"ContainerName", L"DisplayName", L"Description", L"Target", L"WorkingDir",
		L"Capabilities", L"LessPrivileged", L"Wait", L"ChronosConfig", L"FileManager",
	};

	for (const auto& line : ini.orphanLines)
	{
		if (line[0] != L'#')
			Warn(L"line outside of any section, ignored: " + line, L"セクションの前にある行を無視しました：" + line);
	}
	for (const auto& sec : ini.sections)
	{
		const bool isLauncher = _wcsicmp(sec.name.c_str(), L"Launcher") == 0;
		if (!isLauncher && !(kDeveloperBuild && _wcsicmp(sec.name.c_str(), L"Access") == 0))
		{
			Warn(L"unknown section, ignored: [" + sec.name + L"]",
				L"使えないセクションを無視しました：[" + sec.name + L"]（使えるのは [Launcher]" +
					(kDeveloperBuild ? L" と [Access]）" : L" だけ）"));
			continue;
		}
		if (ini.Find(sec.name.c_str()) != &sec)
		{
			Warn(L"duplicate section, ignored: [" + sec.name + L"]",
				L"同じセクションが複数あるため、2 つ目以降を無視しました：[" + sec.name + L"]");
			continue;
		}
		if (!isLauncher)
			continue;

		std::vector<std::wstring> seen;
		for (const auto& line : sec.lines)
		{
			if (line[0] == L'#')
				continue;
			const size_t eq = line.find(L'=');
			const std::wstring key = Trim(line.substr(0, eq));
			bool known = false;
			for (const wchar_t* k : productKeys)
				known = known || _wcsicmp(k, key.c_str()) == 0;
			if (kDeveloperBuild)
			{
				for (const wchar_t* k : developerKeys)
					known = known || _wcsicmp(k, key.c_str()) == 0;
			}
			if (eq == std::wstring::npos || !known)
			{
				Warn(L"unknown line in [Launcher], ignored: " + line, L"[Launcher] の使えない記述を無視しました：" + line);
				continue;
			}
			bool duplicate = false;
			for (const auto& k : seen)
				duplicate = duplicate || _wcsicmp(k.c_str(), key.c_str()) == 0;
			if (duplicate)
				Warn(L"duplicate key in [Launcher], ignored: " + line,
					L"[Launcher] に同じキーが複数あるため、2 つ目以降を無視しました：" + line);
			seen.push_back(key);
		}
	}
}

// 製品版で使う Capabilities= だけを残す。ほかの設定は、書かれていないものとして既定値になる。
void KeepProductSettings(IniFile& ini)
{
	const std::wstring none = L"*";
	const std::wstring caps = IniString(ini, L"Launcher", L"Capabilities", none.c_str());
	ini.sections.clear();
	if (caps != none)
		ini.sections.push_back(IniFile::Section{L"Launcher", {L"Capabilities=" + caps}});
}

Config LoadConfig(const std::wstring& iniPath)
{
	Config cfg;
	cfg.iniPath = iniPath;
	cfg.iniFound = PathFileExistsW(iniPath.c_str()) != FALSE;
	IniFile ini;
	if (cfg.iniFound && LoadIni(iniPath, ini))
	{
		cfg.iniEncoding = ini.encoding;
		CheckIni(ini);
	}
	if (!kDeveloperBuild)
		KeepProductSettings(ini);

	const std::wstring launcherDir = ModuleDir();
	const std::wstring iniDir = DirOf(iniPath);

	const wchar_t* S = L"Launcher";
	cfg.containerName = IniString(ini, S, L"ContainerName", cfg.containerName.c_str());
	cfg.displayName = IniString(ini, S, L"DisplayName", cfg.displayName.c_str());
	cfg.description = IniString(ini, S, L"Description", cfg.description.c_str());

	std::wstring target = ExpandEnv(IniString(ini, S, L"Target", L"ChronosN.exe"));
	target = ReplaceAllI(target, L"{LauncherDir}", launcherDir);
	cfg.target = ResolvePath(target, iniDir);
	const std::wstring targetDir = DirOf(cfg.target);

	std::wstring wd = ExpandEnv(IniString(ini, S, L"WorkingDir", L"{TargetDir}"));
	wd = ReplaceAllI(wd, L"{TargetDir}", targetDir);
	wd = ReplaceAllI(wd, L"{LauncherDir}", launcherDir);
	cfg.workingDir = ResolvePath(wd, iniDir);

	cfg.capabilities = SplitList(IniString(ini, S, L"Capabilities", L"internetClient"));
	cfg.lessPrivileged = IniBool(ini, S, L"LessPrivileged", false);
	cfg.wait = IniBool(ini, S, L"Wait", false);

	// AppContainer の外にある設定ファイルを Chronos に読ませる。
	// AppContainer の中では %LOCALAPPDATA% が振り替えられるため、何もしないと Chronos は
	// Packages\<名前>\AC\Chronos\Chronos.conf を使い、外の設定を読まない。
	// ここで指定したファイルには読み取りの許可だけを付ける。Chronos は読み込んだ設定を
	// AppContainer の中の Chronos.conf に保存するので、指定したファイルは書き換えられない。
	std::wstring chronosConfig = ExpandEnv(IniString(ini, S, L"ChronosConfig", L""));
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
			Warn(L"ChronosConfig not found, ignored: " + chronosConfig,
				L"ChronosConfig= のファイルが見つからないため、無視しました：" + chronosConfig);
		}
	}

	// 外で開くファイルマネージャー。キーが無ければ、同じフォルダーに ChFiler.exe がある場合だけ使う。
	// 値を空にすると使わない。
	const std::wstring unset = L"*";
	std::wstring fileManager = IniString(ini, S, L"FileManager", unset.c_str());
	const bool fileManagerIsSet = fileManager != unset;
	if (!fileManagerIsSet)
		fileManager = L"{LauncherDir}\\ChFiler.exe";
	if (!fileManager.empty())
	{
		fileManager = ReplaceAllI(ExpandEnv(fileManager), L"{TargetDir}", targetDir);
		fileManager = ReplaceAllI(fileManager, L"{LauncherDir}", launcherDir);
		fileManager = ResolvePath(fileManager, iniDir);
		if (PathFileExistsW(fileManager.c_str()) && !PathIsDirectoryW(fileManager.c_str()))
			cfg.fileManager = fileManager;
		else if (fileManagerIsSet)
			Warn(L"FileManager not found, ignored: " + fileManager,
				L"FileManager= のプログラムが見つからないため、ファイルマネージャーを使えません：" + fileManager);
	}

	// [Access] は同じキーを複数行書けるように、セクション全体を読む。
	std::vector<std::wstring> accessLines;
	if (const IniFile::Section* sec = ini.Find(L"Access"))
		accessLines = sec->lines;
	if (!cfg.iniFound || !kDeveloperBuild)
	{
		// ini が無い場合と、製品版での値。プログラムのフォルダーを読めるようにするだけ。
		// %LOCALAPPDATA% は AppContainer の中では Packages\<名前>\AC に振り替えられるため、
		// Chronos のユーザーデータ用の許可は不要。
		accessLines.push_back(L"Read={TargetDir}");
	}
	for (const std::wstring& line : accessLines)
	{
		if (line[0] == L'#')
			continue;
		size_t eq = line.find(L'=');
		if (eq == std::wstring::npos)
		{
			Warn(L"unknown line in [Access], ignored: " + line, L"[Access] の知らない記述を無視しました：" + line);
			continue;
		}
		std::wstring key = Trim(line.substr(0, eq));
		std::wstring value = Trim(line.substr(eq + 1));
		AccessEntry e;
		if (_wcsicmp(key.c_str(), L"Read") == 0)
			e.mode = AccessMode::Read;
		else if (_wcsicmp(key.c_str(), L"Modify") == 0)
			e.mode = AccessMode::Modify;
		else
		{
			Warn(L"unknown key in [Access]: " + key + L" (use Read= or Modify=)",
				L"[Access] の知らないキーを無視しました：" + line + L"（使えるのは Read= と Modify=）");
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
	g_errorDetail = L"AppContainer のプロファイルを作成できません。\n"
		L"ContainerName= の値を確認してください（使えない文字を含む、長すぎるなど）：" + cfg.containerName;
	Log(L"ERROR: CreateAppContainerProfile failed: %s", ErrorText(static_cast<DWORD>(hr)).c_str());
	return nullptr;
}

using DeriveCapabilitySidsFromNameFn = BOOL(WINAPI*)(LPCWSTR, PSID**, DWORD*, PSID**, DWORD*);

// DeriveCapabilitySidsFromName は、存在しない名前でもエラーにせず、名前から計算した SID を返す。
// そのままでは書き間違いに気付けないので、使われる見込みのある名前かどうかを調べる。
bool IsKnownCapabilityName(const std::wstring& name)
{
	static const wchar_t* const names[] = {
		L"internetClient", L"internetClientServer", L"privateNetworkClientServer",
		L"enterpriseAuthentication", L"sharedUserCertificates", L"removableStorage",
		L"documentsLibrary", L"picturesLibrary", L"videosLibrary", L"musicLibrary",
		L"appointments", L"contacts", L"webcam", L"microphone", L"location", L"registryRead",
	};
	for (const wchar_t* n : names)
		if (_wcsicmp(n, name.c_str()) == 0)
			return true;
	return StartsWithI(name, L"lpac"); // lpacCom など、LPAC 用のケイパビリティ
}

// ケイパビリティ名（internetClient など）または SID 文字列（S-1-15-3-...）を SID に変換する。
// 戻り値の SID は LocalFree で解放する。
PSID CapabilityToSid(const std::wstring& name)
{
	if (StartsWithI(name, L"S-1-"))
	{
		PSID sid = nullptr;
		if (ConvertStringSidToSidW(name.c_str(), &sid))
			return sid;
		Warn(L"invalid capability SID, ignored: " + name + L" (" + ErrorText(GetLastError()) + L")",
			L"Capabilities= の SID が正しくないため、無視しました：" + name);
		return nullptr;
	}

	static DeriveCapabilitySidsFromNameFn derive = reinterpret_cast<DeriveCapabilitySidsFromNameFn>(
		GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "DeriveCapabilitySidsFromName"));
	if (!derive)
	{
		Warn(L"DeriveCapabilitySidsFromName is not available on this OS, ignored: " + name,
			L"この OS ではケイパビリティを名前で指定できないため、無視しました：" + name);
		return nullptr;
	}

	if (!IsKnownCapabilityName(name))
		Warn(L"unknown capability name: " + name,
			L"Capabilities= に知らない名前があります：" + name +
			L"（書き間違いでなければ、名前の代わりに SID で書くと、この警告は出ません）");

	PSID* groupSids = nullptr;
	DWORD groupCount = 0;
	PSID* capSids = nullptr;
	DWORD capCount = 0;
	if (!derive(name.c_str(), &groupSids, &groupCount, &capSids, &capCount))
	{
		Warn(L"DeriveCapabilitySidsFromName(" + name + L") failed: " + ErrorText(GetLastError()),
			L"Capabilities= の名前を SID に変換できないため、無視しました：" + name);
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

// AppContainer が、既存の DACL で必要なアクセスをすでに許可されているかを調べる。
// C:\Program Files など、ALL APPLICATION PACKAGES に許可があるフォルダーでは、一般ユーザーが
// 許可を追加できなくても支障がない。拒否のエントリがある場合は、許可されていないものとして扱う。
bool AlreadyGranted(PACL dacl, PSID sid, DWORD needed, bool lessPrivileged)
{
	if (!dacl)
		return false;
	BYTE packages[SECURITY_MAX_SID_SIZE] = {};
	DWORD len = sizeof(packages);
	if (!CreateWellKnownSid(WinBuiltinAnyPackageSid, nullptr, packages, &len)) // S-1-15-2-1
		return false;
	// LPAC には ALL APPLICATION PACKAGES の許可が効かず、ALL RESTRICTED APPLICATION PACKAGES（S-1-15-2-2）だけが効く
	if (lessPrivileged)
		*GetSidSubAuthority(packages, 1) = 2;

	GENERIC_MAPPING map = {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
	DWORD granted = 0;
	for (DWORD i = 0; i < dacl->AceCount; ++i)
	{
		void* p = nullptr;
		if (!GetAce(dacl, i, &p))
			return false;
		auto* header = static_cast<ACE_HEADER*>(p);
		if (header->AceFlags & INHERIT_ONLY_ACE)
			continue;
		if (header->AceType != ACCESS_ALLOWED_ACE_TYPE && header->AceType != ACCESS_DENIED_ACE_TYPE)
			continue;
		// ACCESS_ALLOWED_ACE と ACCESS_DENIED_ACE は同じ構造
		auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(p);
		PSID aceSid = &ace->SidStart;
		if (!EqualSid(aceSid, sid) && !EqualSid(aceSid, packages))
			continue;
		if (header->AceType == ACCESS_DENIED_ACE_TYPE)
			return false;
		DWORD mask = ace->Mask;
		MapGenericMask(&mask, &map);
		granted |= mask;
	}
	return (granted & needed) == needed;
}

// path の DACL に sid のエントリを追加（grant=true）または削除（grant=false）する。
// 失敗した場合は Win32 のエラーコードを返す。alreadyGranted には、追加に失敗しても、
// 必要なアクセスがすでに許可されているかどうかを返す。
DWORD UpdateAcl(const std::wstring& path, PSID sid, AccessMode mode, bool grant,
	bool lessPrivileged = false, bool* alreadyGranted = nullptr)
{
	DWORD attrs = GetFileAttributesW(path.c_str());
	if (attrs == INVALID_FILE_ATTRIBUTES)
		return GetLastError();
	const bool isDir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;

	PACL oldDacl = nullptr;
	PSECURITY_DESCRIPTOR sd = nullptr;
	DWORD err = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
		nullptr, nullptr, &oldDacl, nullptr, &sd);
	if (err != ERROR_SUCCESS)
		return err;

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
	if (err != ERROR_SUCCESS && alreadyGranted)
		*alreadyGranted = AlreadyGranted(oldDacl, sid, AccessMask(mode), lessPrivileged);
	if (newDacl)
		LocalFree(newDacl);
	if (sd)
		LocalFree(sd);
	return err;
}

// [Access] の 1 件分の許可を付ける。失敗しても起動は続け、警告だけを出す。
void GrantAccess(const AccessEntry& a, PSID sid, bool lessPrivileged)
{
	const wchar_t* name = a.mode == AccessMode::Modify ? L"Modify" : L"Read";
	const std::wstring entry = std::wstring(name) + L"=" + a.path;

	if (a.mode == AccessMode::Modify && !PathFileExistsW(a.path.c_str()))
	{
		int r = SHCreateDirectoryExW(nullptr, a.path.c_str(), nullptr);
		if (r != ERROR_SUCCESS)
		{
			const std::wstring err = ErrorText(static_cast<DWORD>(r));
			Warn(L"cannot create the folder: " + a.path + L": " + err,
				L"[Access] のフォルダーを作成できません：" + entry + L"（" + err + L"）");
			return;
		}
		Log(L"Created folder: %s", a.path.c_str());
	}

	bool already = false;
	const DWORD err = UpdateAcl(a.path, sid, a.mode, true, lessPrivileged, &already);
	if (err == ERROR_SUCCESS)
	{
		Log(L"Granted %s: %s", name, a.path.c_str());
	}
	else if (already)
	{
		Log(L"Already allowed, permission not changed (%s): %s", ErrorText(err).c_str(), a.path.c_str());
	}
	else if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
	{
		Warn(L"path not found, skipped: " + a.path, L"[Access] のパスが見つかりません：" + entry);
	}
	else if (err == ERROR_ACCESS_DENIED)
	{
		Warn(L"grant ACL on " + a.path + L": " + ErrorText(err),
			L"[Access] のパスの許可を変更する権限が無いため、Chronos からアクセスできない可能性があります：" + entry);
	}
	else
	{
		Warn(L"grant ACL on " + a.path + L": " + ErrorText(err),
			L"[Access] のパスに許可を付けられません：" + entry + L"（" + ErrorText(err) + L"）");
	}
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void PrintConfig(const Config& cfg)
{
	Log(L"Config file   : %s%s", cfg.iniPath.c_str(), cfg.iniFound ? L"" : L" (not found, using defaults)");
	if (!cfg.iniEncoding.empty())
		Log(L"Encoding      : %s", cfg.iniEncoding.c_str());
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
	Log(L"FileManager   : %s", cfg.fileManager.empty() ? L"(none)" : cfg.fileManager.c_str());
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

// sid の AppContainer の中で動いているプロセスを探し、最初に見つかった PID を返す。無ければ 0。
// 権限が無くて調べられないプロセスは飛ばす。
DWORD FindProcessInContainer(PSID sid)
{
	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		Log(L"WARN: CreateToolhelp32Snapshot failed: %s", ErrorText(GetLastError()).c_str());
		return 0;
	}

	DWORD found = 0;
	PROCESSENTRY32W pe = {};
	pe.dwSize = sizeof(pe);
	for (BOOL ok = Process32FirstW(snapshot, &pe); ok && !found; ok = Process32NextW(snapshot, &pe))
	{
		HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
		if (!process)
			continue;
		HANDLE token = nullptr;
		if (OpenProcessToken(process, TOKEN_QUERY, &token))
		{
			alignas(void*) BYTE buf[512] = {};
			DWORD len = 0;
			if (GetTokenInformation(token, TokenAppContainerSid, buf, sizeof(buf), &len))
			{
				auto* info = reinterpret_cast<TOKEN_APPCONTAINER_INFORMATION*>(buf);
				if (info->TokenAppContainer && EqualSid(info->TokenAppContainer, sid))
					found = pe.th32ProcessID;
			}
			CloseHandle(token);
		}
		CloseHandle(process);
	}
	CloseHandle(snapshot);
	return found;
}

// ---------------------------------------------------------------------------
// File manager broker
// ---------------------------------------------------------------------------

// 中から受け取ったパスを、コマンドラインに載せてよい形かどうか調べる。
// ローカルのドライブの絶対パスだけを通す。UNC パス、デバイスのパス、代替ストリームは断る。
// ダウンロード用のフォルダーの中かどうかは、設定を知っている ChFiler が調べる。
bool IsAcceptablePath(const std::wstring& path)
{
	if (path.size() < 3 || path.size() > ChronosFileManager::kMaxPathChars)
		return false;
	const wchar_t drive = path[0];
	if (!((drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z')) || path[1] != L':' || path[2] != L'\\')
		return false;
	for (size_t i = 2; i < path.size(); ++i)
	{
		if (path[i] < 0x20 || wcschr(L"\"<>|?*:/", path[i]))
			return false;
	}
	return true;
}

// ダウンロードとアップロードに使うフォルダー。中の Chronos も、同じ場所を自分で求めて使う。
// まだ無ければ作る。プロファイルが無い（Chronos を一度も起動していない）場合は空を返す。
std::wstring FileManagerRoot(const Config& cfg)
{
	PSID sid = nullptr;
	if (FAILED(DeriveAppContainerSidFromAppContainerName(cfg.containerName.c_str(), &sid)))
		return L"";
	const std::wstring sidStr = SidToString(sid);
	FreeSid(sid);

	std::wstring root;
	PWSTR folder = nullptr;
	if (SUCCEEDED(GetAppContainerFolderPath(sidStr.c_str(), &folder)) && folder && PathIsDirectoryW(folder))
	{
		root = std::wstring(folder) + L"\\" + ChronosFileManager::kRootFolderName;
		CreateDirectoryW(root.c_str(), nullptr);
	}
	CoTaskMemFree(folder);
	return root;
}

// ファイルマネージャーを AppContainer の外（ランチャーと同じ権限）で起動する。
// 既に開いている場合は、起動した ChFiler が、開いている方に依頼を渡して終わる。
// uploadSync の場合は、画面を出さずに、このランチャーが終わるまでアップロードの自動同期を行う。
// 自動同期が設定で無効なら、ChFiler はすぐに終わる。
DWORD StartFileManager(const Config& cfg, bool transfer, std::wstring path, bool uploadSync = false)
{
	std::wstring cmdLine = L"\"" + cfg.fileManager + L"\" /AppContainer";
	if (kDeveloperBuild)
		cmdLine += L" /LauncherConfig=\"" + cfg.iniPath + L"\"";
	const std::wstring root = FileManagerRoot(cfg);
	if (root.empty())
	{
		Log(L"WARN: the AppContainer profile does not exist yet");
		return ERROR_PATH_NOT_FOUND;
	}
	cmdLine += L" /RootPath=\"" + root + L"\"";
	if (!cfg.chronosConfig.empty())
		cmdLine += L" /ChronosConfig=\"" + cfg.chronosConfig + L"\"";
	if (uploadSync)
		cmdLine += L" /UploadSync /LauncherPid=" + std::to_wstring(GetCurrentProcessId());
	if (transfer)
		cmdLine += L" /Transfer";
	if (!path.empty())
	{
		// 末尾の \ は、閉じる引用符をエスケープしてしまうので取り除く
		while (path.size() > 1 && path.back() == L'\\')
			path.pop_back();
		cmdLine += L" \"" + path + L"\"";
	}
	Log(L"FileManager   : %s", cmdLine.c_str());

	STARTUPINFOW si = {};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi = {};
	std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
	buf.push_back(L'\0');
	if (!CreateProcessW(cfg.fileManager.c_str(), buf.data(), nullptr, nullptr, FALSE, 0, nullptr,
			DirOf(cfg.fileManager).c_str(), &si, &pi))
	{
		const DWORD err = GetLastError();
		Log(L"WARN: cannot start the file manager: %s", ErrorText(err).c_str());
		return err;
	}
	if (!uploadSync)
		AllowSetForegroundWindow(pi.dwProcessId);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return ERROR_SUCCESS;
}

// Chronos からの「ファイルマネージャーを開く」の依頼を受け付ける。
// 受け付ける操作は FileManagerPipe.h に書いたものだけで、任意のコマンドは受け付けない。
class FileManagerBroker
{
public:
	FileManagerBroker(const Config& cfg, PSID containerSid)
		: m_cfg(cfg), m_containerSid(containerSid), m_sidString(SidToString(containerSid))
	{
	}

	~FileManagerBroker()
	{
		Stop();
		Unlock();
		if (m_mutex)
			CloseHandle(m_mutex);
	}

	FileManagerBroker(const FileManagerBroker&) = delete;
	FileManagerBroker& operator=(const FileManagerBroker&) = delete;

	// パイプの作成と Chronos の起動、パイプの終了と「もう動いていない」の判断が、
	// 別のランチャーと入れ違いにならないようにするためのロック。
	void Lock()
	{
		if (!m_mutex)
			m_mutex = CreateMutexW(nullptr, FALSE, (L"Local\\ChronosAC-FileManager-" + m_sidString).c_str());
		if (m_mutex && !m_locked)
		{
			const DWORD r = WaitForSingleObject(m_mutex, 30 * 1000);
			m_locked = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
		}
	}

	void Unlock()
	{
		if (m_locked)
			ReleaseMutex(m_mutex);
		m_locked = false;
	}

	// パイプを作る。別のランチャーが既に受け付けている場合は、何もしない（false）。
	bool Open()
	{
		// 許可するのは、このユーザーの外のプロセスと、このコンテナーのプロセスだけ。
		// 0x12019b = FILE_GENERIC_READ | FILE_GENERIC_WRITE から FILE_CREATE_PIPE_INSTANCE を除いたもの。
		// 中のプロセスは整合性レベルが Low なので、ラベルも Low にする。
		const std::wstring sddl = L"D:P(A;;GA;;;" + CurrentUserSid() + L")(A;;0x12019b;;;" + m_sidString +
			L")S:(ML;;NW;;;LW)";
		SECURITY_ATTRIBUTES sa = {};
		sa.nLength = sizeof(sa);
		if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
				&sa.lpSecurityDescriptor, nullptr))
		{
			Log(L"WARN: cannot build the pipe security descriptor: %s", ErrorText(GetLastError()).c_str());
			return false;
		}
		m_pipe = CreateNamedPipeW(ChronosFileManager::PipeName(m_sidString).c_str(),
			PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
			PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
			1, 4096, 4096, 0, &sa);
		const DWORD err = GetLastError();
		LocalFree(sa.lpSecurityDescriptor);
		if (m_pipe == INVALID_HANDLE_VALUE)
		{
			if (err == ERROR_ACCESS_DENIED || err == ERROR_PIPE_BUSY)
				Log(L"Broker        : another launcher is already serving this container");
			else
				Log(L"WARN: CreateNamedPipe failed: %s", ErrorText(err).c_str());
			return false;
		}
		Log(L"Broker        : ready");
		return true;
	}

	bool IsOpen() const { return m_pipe != INVALID_HANDLE_VALUE; }

	void Run()
	{
		m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (m_stop)
			m_thread = std::thread([this] { Serve(); });
	}

	void Stop()
	{
		if (m_stop)
			SetEvent(m_stop);
		if (m_thread.joinable())
			m_thread.join();
		if (m_stop)
			CloseHandle(m_stop);
		m_stop = nullptr;
		if (m_pipe != INVALID_HANDLE_VALUE)
			CloseHandle(m_pipe);
		m_pipe = INVALID_HANDLE_VALUE;
	}

	// コンテナーの中のプロセスがすべて終わるまで待ち、受け付けを終える。
	// Chronos は自分で再起動したり、別のランチャーから起動されたりするので、
	// 最初に起動したプロセスだけを見てはいけない。
	void WaitForContainerExit()
	{
		for (;;)
		{
			DWORD pid = FindProcessInContainer(m_containerSid);
			if (!pid)
			{
				Lock();
				pid = FindProcessInContainer(m_containerSid);
				if (!pid)
				{
					Stop();
					Unlock();
					return;
				}
				Unlock();
			}
			HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
			if (process)
			{
				WaitForSingleObject(process, INFINITE);
				CloseHandle(process);
			}
			else
			{
				Sleep(1000);
			}
		}
	}

private:
	static std::wstring CurrentUserSid()
	{
		HANDLE token = nullptr;
		alignas(void*) BYTE buf[512] = {};
		DWORD len = 0;
		std::wstring sid;
		if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
		{
			if (GetTokenInformation(token, TokenUser, buf, sizeof(buf), &len))
				sid = SidToString(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid);
			CloseHandle(token);
		}
		return sid;
	}

	void Serve()
	{
		while (WaitForSingleObject(m_stop, 0) == WAIT_TIMEOUT)
		{
			OVERLAPPED ov = {};
			ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			if (!ov.hEvent)
				return;
			bool connected = ConnectNamedPipe(m_pipe, &ov) != FALSE;
			const DWORD err = connected ? ERROR_SUCCESS : GetLastError();
			if (err == ERROR_PIPE_CONNECTED)
			{
				connected = true;
			}
			else if (err == ERROR_IO_PENDING)
			{
				HANDLE handles[] = {m_stop, ov.hEvent};
				if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
					CancelIoEx(m_pipe, &ov);
				DWORD unused = 0;
				connected = GetOverlappedResult(m_pipe, &ov, &unused, TRUE) != FALSE;
			}
			CloseHandle(ov.hEvent);
			if (connected)
				HandleClient();
			else
				WaitForSingleObject(m_stop, 200); // 失敗が続いたときに CPU を使い切らないようにする
			DisconnectNamedPipe(m_pipe);
		}
	}

	void HandleClient()
	{
		std::vector<wchar_t> buf(ChronosFileManager::kMaxRequestChars);
		DWORD done = 0;
		DWORD err = ChronosFileManager::PipeIo(m_pipe, false, buf.data(),
			static_cast<DWORD>(buf.size() * sizeof(wchar_t)), &done, 2000);
		if (err != ERROR_SUCCESS)
		{
			Log(L"WARN: cannot read the request: %s", ErrorText(err).c_str());
			return;
		}
		DWORD reply = IsClientInContainer()
			? Execute(std::wstring(buf.data(), done / sizeof(wchar_t)))
			: ERROR_ACCESS_DENIED;
		if (ChronosFileManager::PipeIo(m_pipe, true, &reply, sizeof(reply), &done, 2000) == ERROR_SUCCESS)
		{
			// すぐに切断すると応答が捨てられるので、相手が閉じるのを待つ
			BYTE dummy = 0;
			ChronosFileManager::PipeIo(m_pipe, false, &dummy, sizeof(dummy), &done, 2000);
		}
	}

	// 接続してきたプロセスのトークンを調べる（パイプの ACL に加えた二重の確認）。
	bool IsClientInContainer()
	{
		if (!ImpersonateNamedPipeClient(m_pipe))
			return false;
		HANDLE token = nullptr;
		const BOOL ok = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
		if (!RevertToSelf())
			ExitProcess(1); // 中の権限のまま動き続けない
		if (!ok)
			return false;
		const bool match = ChronosFileManager::AppContainerSidOfToken(token) == m_sidString;
		CloseHandle(token);
		if (!match)
			Log(L"WARN: request from outside of the container was rejected");
		return match;
	}

	DWORD Execute(const std::wstring& request)
	{
		const size_t sep = request.find(L'\n');
		const std::wstring verb = request.substr(0, sep);
		const std::wstring path = sep == std::wstring::npos ? L"" : request.substr(sep + 1);
		const bool transfer = verb == ChronosFileManager::kVerbTransfer;
		if (!transfer && verb != ChronosFileManager::kVerbOpen)
		{
			Log(L"WARN: unknown request was rejected");
			return ERROR_INVALID_FUNCTION;
		}
		if ((transfer || sep != std::wstring::npos) && !IsAcceptablePath(path))
		{
			Log(L"WARN: request with an unacceptable path was rejected");
			return ERROR_INVALID_NAME;
		}
		return StartFileManager(m_cfg, transfer, path);
	}

	const Config& m_cfg;
	PSID m_containerSid;
	std::wstring m_sidString;
	HANDLE m_mutex = nullptr;
	bool m_locked = false;
	HANDLE m_pipe = INVALID_HANDLE_VALUE;
	HANDLE m_stop = nullptr;
	std::thread m_thread;
};

int Reset(const Config& cfg)
{
	const wchar_t* runningSummary = L"Chronos が起動中のため、リセットできませんでした。\n"
		L"Chronos をすべて終了してから、もう一度実行してください。";
	g_errorSummary = L"AppContainer の設定をリセットできませんでした。";

	PSID sid = nullptr;
	HRESULT hr = DeriveAppContainerSidFromAppContainerName(cfg.containerName.c_str(), &sid);
	if (FAILED(hr))
	{
		Log(L"ERROR: DeriveAppContainerSidFromAppContainerName failed: hr=0x%08lx", static_cast<unsigned long>(hr));
		return 1;
	}

	// 起動中は、プロファイルを削除できない。許可だけが取り消された状態にならないように、何も変えずに中止する。
	if (DWORD pid = FindProcessInContainer(sid))
	{
		g_errorSummary = runningSummary;
		Log(L"ERROR: Chronos is running in the AppContainer (PID %lu). Nothing was changed.", pid);
		FreeSid(sid);
		return 1;
	}

	for (const auto& a : cfg.access)
	{
		const DWORD err = UpdateAcl(a.path, sid, a.mode, false);
		if (err == ERROR_SUCCESS)
			Log(L"Revoked access: %s", a.path.c_str());
		else
			Log(L"WARN: revoke ACL on %s: %s", a.path.c_str(), ErrorText(err).c_str());
	}
	FreeSid(sid);

	hr = DeleteAppContainerProfile(cfg.containerName.c_str());
	if (FAILED(hr))
	{
		// 上の確認の後に起動された場合など。プロファイルのファイルが使用中のため削除できない。
		if (hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION))
			g_errorSummary = runningSummary;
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

// 起動した後に、設定の問題をまとめて知らせる。
// ユーザーを待たせないように起動を先に行い、Chronos のウィンドウに隠れないように最前面に出す。
void ShowWarnings(const Config& cfg)
{
	if (g_warnings.empty() || g_redirected)
		return;
	const std::wstring msg = L"Chronos は起動しましたが、設定に問題があります。\n" + WarningText() +
		L"\n\n設定ファイル：\n" + cfg.iniPath;
	MessageBoxW(nullptr, msg.c_str(), L"Chronos", MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
}

int Launch(const Config& cfg, const wchar_t* passThroughArgs, bool forceWait)
{
	if (!PathFileExistsW(cfg.target.c_str()))
	{
		g_errorDetail = L"Target= のプログラムが見つかりません：\n" + cfg.target;
		Log(L"ERROR: target not found: %s", cfg.target.c_str());
		return 1;
	}
	if (PathIsDirectoryW(cfg.target.c_str()))
	{
		g_errorDetail = L"Target= にはフォルダーではなく、プログラムのパスを書いてください：\n" + cfg.target;
		Log(L"ERROR: target is a folder: %s", cfg.target.c_str());
		return 1;
	}
	if (!PathIsDirectoryW(cfg.workingDir.c_str()))
	{
		g_errorDetail = L"WorkingDir= のフォルダーが見つかりません：\n" + cfg.workingDir;
		Log(L"ERROR: working directory not found: %s", cfg.workingDir.c_str());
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
			g_errorDetail = L"Target= がランチャー自身になっています：\n" + cfg.target;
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
		GrantAccess(a, containerSid, cfg.lessPrivileged);
	}

	// ケイパビリティ
	std::vector<SID_AND_ATTRIBUTES> caps;
	for (const auto& name : cfg.capabilities)
	{
		PSID capSid = CapabilityToSid(name);
		if (capSid)
		{
			// 同じ SID が複数あると、CreateProcess が ERROR_INVALID_PARAMETER で失敗する
			bool duplicate = false;
			for (const auto& c : caps)
				duplicate = duplicate || EqualSid(c.Sid, capSid);
			if (duplicate)
			{
				Log(L"Capability    : %s (duplicate, skipped)", name.c_str());
				LocalFree(capSid);
				continue;
			}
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
			FileManagerBroker broker(cfg, containerSid);
			if (!cfg.fileManager.empty())
			{
				broker.Lock();
				broker.Open();
			}
			std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
			cmdBuf.push_back(L'\0');

			if (!CreateProcessW(cfg.target.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
					EXTENDED_STARTUPINFO_PRESENT, nullptr, cfg.workingDir.c_str(), &si.StartupInfo, &pi))
			{
				const DWORD err = GetLastError();
				g_errorDetail = (err == ERROR_BAD_EXE_FORMAT
					? L"Target= のファイルは、実行できるプログラムではありません：\n"
					: L"Target= のプログラムを起動できません：\n") + cfg.target;
				Log(L"ERROR: CreateProcess failed: %s", ErrorText(err).c_str());
			}
			else
			{
				Log(L"Started PID   : %lu", pi.dwProcessId);
				VerifyChildToken(pi.hProcess);
				exitCode = 0;
				broker.Unlock();
				if (broker.IsOpen())
				{
					// ランチャーは Chronos が終わるまで残る。起動元のコンソールが閉じられても
					// 一緒に終わらないように、コンソールから離れておく。
					if (g_hasOutput && !g_redirected && !cfg.wait && !forceWait)
					{
						g_hasOutput = false;
						FreeConsole();
					}
					broker.Run();
					StartFileManager(cfg, false, L"", true);
				}
				ShowWarnings(cfg);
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
				if (broker.IsOpen())
					broker.WaitForContainerExit();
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
		L"Usage: Chronos.exe [/ac:wait] [/ac:info] [/ac:reset] [/ac:filemanager] [arguments for Chronos...]\n"
#ifdef _DEBUG
		L"  /ac:config=<ini>  Use the given ini file (developer build only)\n"
#endif
		L"  /ac:wait          Wait for the launched process and return its exit code\n"
		L"  /ac:info          Show configuration and container information without launching\n"
		L"  /ac:reset         Revoke granted ACLs and delete the AppContainer profile\n"
		L"  /ac:filemanager   Open the file manager outside of the AppContainer without launching Chronos\n"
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
	bool optFileManager = false;

	// 先頭に並んだ /ac: オプションだけを解釈する
	int launcherArgs = 0;
	for (int i = 1; i < argc; ++i)
	{
		std::wstring a = argv[i];
		if (!StartsWithI(a, L"/ac:"))
			break;
		++launcherArgs;
		const bool isConfig = StartsWithI(a, L"/ac:config=") && kDeveloperBuild;
		if (isConfig)
			iniPath = ResolvePath(ExpandEnv(a.substr(11)), ModuleDir());
		else if (_wcsicmp(a.c_str(), L"/ac:wait") == 0)
			optWait = true;
		else if (_wcsicmp(a.c_str(), L"/ac:info") == 0)
			optInfo = true;
		else if (_wcsicmp(a.c_str(), L"/ac:reset") == 0)
			optReset = true;
		else if (_wcsicmp(a.c_str(), L"/ac:filemanager") == 0)
			optFileManager = true;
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

	g_iniPath = iniPath;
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

	if (optFileManager)
	{
		g_errorSummary = L"ファイルマネージャーを開けませんでした。";
		if (cfg.fileManager.empty())
		{
			Log(L"ERROR: the file manager (ChFiler.exe) is not available");
			return 1;
		}
		if (const DWORD err = StartFileManager(cfg, false, L""))
		{
			Log(L"ERROR: cannot start the file manager: %s", ErrorText(err).c_str());
			return 1;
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
		std::wstring msg = g_errorSummary;
		if (!g_errorDetail.empty())
		{
			msg += L"\n\n" + g_errorDetail;
			if (!g_warnings.empty())
				msg += L"\n\n設定ファイルには、次の問題もあります。" + WarningText();
			msg += L"\n\n設定ファイル：\n" + g_iniPath;
			if (!PathFileExistsW(g_iniPath.c_str()))
				msg += L"（見つからないため、既定値を使用）";
		}
		msg += L"\n\n" + g_lastError;
		MessageBoxW(nullptr, msg.c_str(), L"Chronos", MB_OK | MB_ICONERROR);
	}
	return rc;
}
