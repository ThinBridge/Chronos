<#
.SYNOPSIS
  Create ChronosN.exe from CEF's bootstrap.exe.

.DESCRIPTION
  Since CEF 138, the Windows sandbox is provided by bootstrap.exe shipped with the
  CEF binary distribution. bootstrap.exe loads the DLL that has the same base name
  as the executable (ChronosN.exe -> ChronosN.dll) and calls its RunWinMain().

  This script:
    1. merges the manifest of bootstrap.exe with Chronos's application manifest
       (DPI awareness etc.) into a temporary file,
    2. copies bootstrap.exe to a temporary file and, in a single resource update,
       replaces its icon and version resources with those of <Source>
       (ChronosApp.dll) and its manifest with the merged one,
    3. copies the result to <Target>,
    4. grants read/execute permission to "ALL RESTRICTED APPLICATION PACKAGES"
       on the output folder, which the sandboxed (LPAC) sub-processes require.
       See https://github.com/chromiumembedded/cef/issues/3791
#>
param(
  [Parameter(Mandatory = $true)][string]$Bootstrap,
  [Parameter(Mandatory = $true)][string]$Source,
  [Parameter(Mandatory = $true)][string]$Target,
  [Parameter(Mandatory = $true)][string]$Manifest,
  [string]$MtExe = "mt.exe"
)

$ErrorActionPreference = "Stop"

Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class ChronosResourceCopier
{
    const uint LOAD_LIBRARY_AS_DATAFILE = 0x00000002;
    const uint LOAD_LIBRARY_AS_IMAGE_RESOURCE = 0x00000020;

    delegate bool EnumResNameProc(IntPtr hModule, IntPtr type, IntPtr name, IntPtr lParam);
    delegate bool EnumResLangProc(IntPtr hModule, IntPtr type, IntPtr name, ushort lang, IntPtr lParam);

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr LoadLibraryExW(string path, IntPtr hFile, uint flags);
    [DllImport("kernel32.dll")]
    static extern bool FreeLibrary(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool EnumResourceNamesW(IntPtr h, IntPtr type, EnumResNameProc cb, IntPtr lParam);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool EnumResourceLanguagesW(IntPtr h, IntPtr type, IntPtr name, EnumResLangProc cb, IntPtr lParam);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr FindResourceExW(IntPtr h, IntPtr type, IntPtr name, ushort lang);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr LoadResource(IntPtr h, IntPtr res);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr LockResource(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern uint SizeofResource(IntPtr h, IntPtr res);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr BeginUpdateResourceW(string path, bool deleteExisting);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr type, IntPtr name, ushort lang, byte[] data, uint cb);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool EndUpdateResourceW(IntPtr hUpdate, bool discard);

    class Res
    {
        public int Type;
        public object Name; // int or string
        public ushort Lang;
        public byte[] Data;
    }

    static bool IsIntResource(IntPtr p) { return ((ulong)p.ToInt64() >> 16) == 0; }

    static object NameOf(IntPtr p)
    {
        return IsIntResource(p) ? (object)(int)p.ToInt64() : Marshal.PtrToStringUni(p);
    }

    static IntPtr NamePtr(object name, List<IntPtr> allocs)
    {
        if (name is int) return new IntPtr((int)name);
        IntPtr p = Marshal.StringToHGlobalUni((string)name);
        allocs.Add(p);
        return p;
    }

    static List<Res> Enumerate(string path, int[] types, bool withData)
    {
        var result = new List<Res>();
        IntPtr h = LoadLibraryExW(path, IntPtr.Zero, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (h == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "LoadLibraryEx: " + path);
        try
        {
            foreach (int type in types)
            {
                var names = new List<object>();
                EnumResourceNamesW(h, new IntPtr(type), (m, t, n, l) => { names.Add(NameOf(n)); return true; }, IntPtr.Zero);
                foreach (object name in names)
                {
                    var allocs = new List<IntPtr>();
                    try
                    {
                        IntPtr namePtr = NamePtr(name, allocs);
                        var langs = new List<ushort>();
                        EnumResourceLanguagesW(h, new IntPtr(type), namePtr, (m, t, n, lang, l) => { langs.Add(lang); return true; }, IntPtr.Zero);
                        foreach (ushort lang in langs)
                        {
                            var r = new Res { Type = type, Name = name, Lang = lang };
                            if (withData)
                            {
                                IntPtr hRes = FindResourceExW(h, new IntPtr(type), namePtr, lang);
                                if (hRes == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "FindResourceEx");
                                uint size = SizeofResource(h, hRes);
                                IntPtr p = LockResource(LoadResource(h, hRes));
                                r.Data = new byte[size];
                                Marshal.Copy(p, r.Data, 0, (int)size);
                            }
                            result.Add(r);
                        }
                    }
                    finally
                    {
                        foreach (IntPtr a in allocs) Marshal.FreeHGlobal(a);
                    }
                }
            }
        }
        finally
        {
            FreeLibrary(h);
        }
        return result;
    }

    const int RT_MANIFEST = 24;

    // Replace resources of the given types in 'target' with those of 'source',
    // and the application manifest (RT_MANIFEST #1) with 'manifest'.
    // Everything is written with one BeginUpdateResource/EndUpdateResource,
    // so the file is opened for writing only once.
    public static int Copy(string source, string target, int[] types, byte[] manifest)
    {
        List<Res> remove = Enumerate(target, types, false);
        List<Res> add = Enumerate(source, types, true);
        if (manifest != null)
        {
            List<Res> manifests = Enumerate(target, new int[] { RT_MANIFEST }, false);
            ushort lang = 0;
            foreach (Res r in manifests)
            {
                if (r.Name is int && (int)r.Name == 1) lang = r.Lang;
                remove.Add(r);
            }
            add.Add(new Res { Type = RT_MANIFEST, Name = 1, Lang = lang, Data = manifest });
        }

        IntPtr hUpdate = BeginUpdateResourceW(target, false);
        if (hUpdate == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "BeginUpdateResource: " + target);
        var allocs = new List<IntPtr>();
        bool ok = false;
        try
        {
            foreach (Res r in remove)
            {
                if (!UpdateResourceW(hUpdate, new IntPtr(r.Type), NamePtr(r.Name, allocs), r.Lang, null, 0))
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "UpdateResource (delete)");
            }
            foreach (Res r in add)
            {
                if (!UpdateResourceW(hUpdate, new IntPtr(r.Type), NamePtr(r.Name, allocs), r.Lang, r.Data, (uint)r.Data.Length))
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "UpdateResource (add)");
            }
            ok = true;
        }
        finally
        {
            if (!EndUpdateResourceW(hUpdate, !ok) && ok)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "EndUpdateResource");
            foreach (IntPtr a in allocs) Marshal.FreeHGlobal(a);
        }
        return add.Count;
    }
}
"@

if (-not (Test-Path -LiteralPath $Bootstrap)) {
  throw "bootstrap.exe not found: $Bootstrap (run setup-cef.bat first)"
}

# Work on temporary files and write <Target> only once at the end. Editing
# <Target> in several steps (resource update, then mt.exe) failed randomly with
# "used by another process", because antivirus software opens a freshly
# written executable right away.
$workDir = Join-Path ([IO.Path]::GetTempPath()) ("chronos-bootstrap-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $workDir | Out-Null
try {
  # Merge the bootstrap manifest (#1) with Chronos's manifest. Only bootstrap.exe
  # is read here; it is not modified.
  $mergedManifest = Join-Path $workDir "merged.manifest"
  & $MtExe -nologo -inputresource:"$((Resolve-Path -LiteralPath $Bootstrap).Path);#1" -manifest "$Manifest" -out:"$mergedManifest"
  if ($LASTEXITCODE -ne 0) { throw "mt.exe failed with exit code $LASTEXITCODE" }

  $workExe = Join-Path $workDir "ChronosN.exe"
  Copy-Item -LiteralPath $Bootstrap -Destination $workExe -Force

  # RT_ICON = 3, RT_GROUP_ICON = 14, RT_VERSION = 16
  $count = [ChronosResourceCopier]::Copy((Resolve-Path -LiteralPath $Source).Path, $workExe, @(3, 14, 16), [IO.File]::ReadAllBytes($mergedManifest))
  Write-Host "Copied $count icon/version/manifest resources from $Source and $Manifest"

  # <Target> may still be open briefly (e.g. scanned after the previous build).
  for ($attempt = 1; ; $attempt++) {
    try {
      Copy-Item -LiteralPath $workExe -Destination $Target -Force
      break
    } catch {
      if ($attempt -ge 10) { throw }
      Write-Host "Copying to $Target failed ($($_.Exception.Message)); retrying ($attempt/10)"
      Start-Sleep -Seconds 1
    }
  }
} finally {
  Remove-Item -LiteralPath $workDir -Recurse -Force -ErrorAction SilentlyContinue
}

# LPAC (sandboxed sub-processes) needs read/execute access to the binaries.
$outDir = Split-Path -Parent (Resolve-Path -LiteralPath $Target).Path
& icacls "$outDir" /grant "*S-1-15-2-2:(OI)(CI)(RX)" /Q | Out-Null
if ($LASTEXITCODE -ne 0) { throw "icacls failed with exit code $LASTEXITCODE" }
Write-Host "Created $Target"
