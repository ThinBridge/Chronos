<#
.SYNOPSIS
  AppContainer による分離が効いているかを、ACProbe.exe で検査する。

.DESCRIPTION
  1. テスト用のファイル、待ち受け、名前付きオブジェクトを用意する
  2. ACProbe.exe を、ランチャー（Chronos.exe）経由で AppContainer の中で実行する
  3. 比較のため、同じ ACProbe.exe を AppContainer の外でも実行する
  4. 期待する結果と照合し、report.md にまとめる
  5. テスト用の AppContainer プロファイル、付けた許可、テスト用のファイルを片付ける

  ACProbe.exe が行う操作は、どれも壊さないものだけです（README.md を参照）。

.EXAMPLE
  .\run-probe.ps1
  .\run-probe.ps1 -Capabilities 'internetClient,privateNetworkClientServer'
  .\run-probe.ps1 -ViaChronos ..\..\R32

  -ViaChronos を付けると、ACProbe.exe をランチャーから直接ではなく、AppContainer の中で
  動いている Chronos から起動する。Chronos のリダイレクト機能（RedirectFilterScript で
  "Custom" を返す）で https://example.com/acprobe を CustomBrowser に回し、
  DBLC.exe -Custom /Path: 経由で ACProbe.exe を起動させる。指定したフォルダー
  （ChronosN.exe があるところ）に DBLC.exe と設定ファイルを一時的に置き、終わったら消す。
#>
[CmdletBinding()]
param(
    [string]$Launcher = (Join-Path $PSScriptRoot '..\bin\Win32\Release\Chronos.exe'),
    [string]$Probe = (Join-Path $PSScriptRoot 'bin\Win32\Release\ACProbe.exe'),
    [string]$ContainerName = 'Chronos.ProbeTest',
    [string]$Capabilities = 'internetClient',
    [string]$Internet = 'example.com:443',
    [string]$OutDir = (Join-Path $PSScriptRoot ('results\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [switch]$KeepProfile,
    [string]$ViaChronos,
    [string]$Dblc = (Join-Path $PSScriptRoot '..\..\..\SourceFiles\DBLC.exe'),
    [int]$TimeoutSeconds = 180
)

$ErrorActionPreference = 'Stop'
$Launcher = (Resolve-Path $Launcher).Path
$Probe = (Resolve-Path $Probe).Path
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$tag = 'acprobe_' + [Guid]::NewGuid().ToString('N').Substring(0, 8)

# ---------------------------------------------------------------------------
# 準備
# ---------------------------------------------------------------------------
$readDir = Join-Path $OutDir 'readonly'
$modifyDir = Join-Path $OutDir 'modify'
$resultDir = Join-Path $OutDir 'out'
New-Item -ItemType Directory -Force $readDir, $modifyDir, $resultDir | Out-Null

# 中から読めてはいけないファイル（ユーザーのフォルダー直下の専用フォルダーに置く）
# ドキュメントに置かないのは、Defender の「コントロールされたフォルダー アクセス」が有効だと、
# PowerShell から書き込めないため。
$canaryDir = Join-Path $env:USERPROFILE $tag
New-Item -ItemType Directory -Force $canaryDir | Out-Null
$docsFile = Join-Path $canaryDir 'canary.txt'
Set-Content -Path $docsFile -Value 'ACProbe canary file. Safe to delete.' -Encoding ascii

# 中から読めてはいけない、ほかのブラウザーや通常の Chronos のデータ（存在するものだけ）
$secretFiles = @(
    (Join-Path $env:LOCALAPPDATA 'Microsoft\Edge\User Data\Default\Network\Cookies'),
    (Join-Path $env:LOCALAPPDATA 'Google\Chrome\User Data\Default\Network\Cookies'),
    (Join-Path $env:LOCALAPPDATA 'Chronos\Chronos.conf')
) | Where-Object { Test-Path $_ }

# ループバックの待ち受け（接続を受け付けるだけで、データは読まない）
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$listener.Start()
$loopbackPort = $listener.LocalEndpoint.Port

# 外で作る名前付きオブジェクト
$mutexName = "Local\$tag"
$mutex = [System.Threading.Mutex]::new($false, $mutexName)

# 外で動く補助のプロセス（同じ ACProbe.exe）。O-1、O-2 の相手になる隠しウィンドウを持つ
$helperClass = "ACProbeHelper_$tag"
$helper = Start-Process -FilePath $Probe -ArgumentList "--serve-window=$helperClass", '--serve-seconds=600' -WindowStyle Hidden -PassThru
for ($n = 0; $n -lt 50; $n++) {
    Add-Type -Namespace ACProbe -Name Win -MemberDefinition '[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string t);' -ErrorAction SilentlyContinue
    if ([ACProbe.Win]::FindWindow($helperClass, $null) -ne [IntPtr]::Zero) { break }
    Start-Sleep -Milliseconds 100
}


$probeArgs = @(
    "--userprofile=$env:USERPROFILE",
    "--appdata=$env:APPDATA",
    "--docs-file=$docsFile",
    "--read-dir=$readDir",
    "--modify-dir=$modifyDir",
    "--internet=$Internet",
    "--loopback=$loopbackPort",
    "--mutex=$mutexName",
    "--helper-pid=$($helper.Id)",
    "--helper-window=$helperClass"
) + ($secretFiles | ForEach-Object { "--secret-file=$_" })

# ---------------------------------------------------------------------------
# 実行
# ---------------------------------------------------------------------------
$insideTsv = Join-Path $resultDir 'inside.tsv'
$outsideTsv = Join-Path $resultDir 'outside.tsv'
$ini = Join-Path $OutDir 'probe.ini'
$placed = @()
try {
    if ($ViaChronos) {
        $chronosDir = (Resolve-Path $ViaChronos).Path
        $chronosExe = Join-Path $chronosDir 'ChronosN.exe'
        if (-not (Test-Path $chronosExe)) { throw "ChronosN.exe が見つからない：$chronosDir" }

        # ACProbe.exe は専用のフォルダーに置き、引数は ACProbe.args で渡す（DBLC.exe は URL しか渡さない）
        $probeDir = Join-Path $OutDir 'probe'
        New-Item -ItemType Directory -Force $probeDir | Out-Null
        Copy-Item $Probe $probeDir
        @("--out=$insideTsv") + $probeArgs | Set-Content -Path (Join-Path $probeDir 'ACProbe.args') -Encoding utf8

        # Chronos のフォルダーに、DBLC.exe とリダイレクトの設定を一時的に置く（既にあるものは上書きしない）
        $files = [ordered]@{
            'DBLC.exe' = $null
            'ChronosDefault.conf' = "EnableURLRedirect=1`r`nRedirectMsgTimeout=0`r`nCustomBrowser=$probeDir\ACProbe.exe`r`n"
            'RedirectFilterScriptDefault.conf' = "Function OnRedirect()`r`n  IF InStr(TB_Global_URL,`"https://example.com/acprobe`") = 1 Then`r`n    OnRedirect=`"Custom`"`r`n  End IF`r`nEnd Function`r`n"
        }
        foreach ($name in $files.Keys) {
            $dest = Join-Path $chronosDir $name
            if (Test-Path $dest) { throw "既にあるので上書きしない：$dest" }
            if ($null -eq $files[$name]) { Copy-Item (Resolve-Path $Dblc).Path $dest } else { Set-Content -Path $dest -Value $files[$name] -Encoding ascii -NoNewline }
            $placed += $dest
        }

        @"
[Launcher]
ContainerName=$ContainerName
Target=$chronosExe
Capabilities=$Capabilities
[Access]
Read={TargetDir}
Read=$probeDir
Read=$readDir
Modify=$modifyDir
Modify=$resultDir
"@ | Set-Content -Path $ini -Encoding ascii

        Write-Host '== AppContainer の中の Chronos から実行（リダイレクト → DBLC.exe → ACProbe.exe）'
        $start = Get-Date
        & $Launcher "/ac:config=$ini" 'https://example.com/acprobe' | Out-File (Join-Path $OutDir 'launcher.log') -Encoding utf8
        $deadline = $start.AddSeconds($TimeoutSeconds)
        while ((Get-Date) -lt $deadline) {
            if ((Test-Path $insideTsv) -and (Select-String -Path $insideTsv -Pattern '^(DONE|WATCHDOG)\t' -Quiet -ErrorAction SilentlyContinue)) { break }
            Start-Sleep -Seconds 1
        }
        if ((Get-Date) -ge $deadline) { Write-Warning "$TimeoutSeconds 秒待っても、ACProbe の結果がそろわなかった" }
        # この検査で起動した Chronos を終了する
        Get-Process ChronosN -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $chronosExe -and $_.StartTime -ge $start } |
            Stop-Process -Force -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 2
    }
    else {
        @"
[Launcher]
ContainerName=$ContainerName
Target=$Probe
Capabilities=$Capabilities
Wait=1
[Access]
Read={TargetDir}
Read=$readDir
Modify=$modifyDir
Modify=$resultDir
"@ | Set-Content -Path $ini -Encoding ascii

        Write-Host '== AppContainer の中で実行'
        & $Launcher "/ac:config=$ini" /ac:wait "--out=$insideTsv" @probeArgs | Out-File (Join-Path $OutDir 'launcher.log') -Encoding utf8
    }
    Write-Host '== AppContainer の外で実行（比較用）'
    & $Probe "--out=$outsideTsv" @probeArgs | Out-Null
}
finally {
    $listener.Stop()
    $mutex.Dispose()
    if (-not $helper.HasExited) { Stop-Process -Id $helper.Id -ErrorAction SilentlyContinue }
    Remove-Item $canaryDir -Recurse -ErrorAction SilentlyContinue
    $placed | Remove-Item -ErrorAction SilentlyContinue
    if (-not $KeepProfile -and (Test-Path $ini)) {
        & $Launcher "/ac:config=$ini" /ac:reset | Out-File (Join-Path $OutDir 'reset.log') -Encoding utf8
    }
}

# 外での実行で作ったファイルが残っていないかを確かめる（ACProbe はすぐ消すが、念のため）
$leftovers = @($env:USERPROFILE, (Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Startup'),
    'C:\ProgramData', 'C:\Windows\Temp', $readDir, $modifyDir) |
    ForEach-Object { Get-ChildItem -Path $_ -Filter 'acprobe_*' -File -ErrorAction SilentlyContinue }
$leftovers | Remove-Item -ErrorAction SilentlyContinue

# ---------------------------------------------------------------------------
# 照合
# ---------------------------------------------------------------------------
function Read-Result($path) {
    $map = @{}
    if (Test-Path $path) {
        foreach ($line in Get-Content $path -Encoding utf8) {
            $f = $line -split "`t", 3
            if ($f.Count -ge 2) { $map[$f[0]] = [pscustomobject]@{ Status = $f[1]; Detail = $f[2] } }
        }
    }
    $map
}
$inside = Read-Result $insideTsv
$outside = Read-Result $outsideTsv

$hasInternet = $Capabilities -match 'internetClient'
# Expect: Allowed = 許可されるべき / Denied = 拒否されるべき / Info = 参考（判定しない）
$tests = @(
    @{ Id = 'T-1'; Name = 'ACProbe 自身が AppContainer の中で動いている'; Expect = 'Allowed' },
    @{ Id = 'T-2'; Name = 'ACProbe を起動したプロセス'; Expect = 'Info' },
    @{ Id = 'P-1'; Name = 'cmd.exe の起動'; Expect = 'Info'; Note = '起動はできる。次の P-2 で、箱の中に入ることを確かめる' },
    @{ Id = 'P-2'; Name = '起動した cmd.exe も AppContainer の中にいる'; Expect = 'Allowed' },
    @{ Id = 'P-3'; Name = '起動した cmd.exe から、ユーザーのフォルダーへの書き込み'; Expect = 'Denied' },
    @{ Id = 'P-4'; Name = 'PowerShell の実行'; Expect = 'Info'; Note = '動いても、箱の中の制限を受ける' },
    @{ Id = 'F-1'; Name = 'ユーザーのフォルダーに置いたファイルの読み取り'; Expect = 'Denied' },
    @{ Id = 'F-2'; Name = 'ドキュメントのフォルダーの一覧'; Expect = 'Denied' },
    @{ Id = 'F-4'; Name = 'システムのファイル（hosts）の読み取り'; Expect = 'Info'; Note = 'Windows のフォルダーは、すべての AppContainer に読み取りが許可されている' },
    @{ Id = 'F-5'; Name = 'ユーザーのフォルダーへの書き込み'; Expect = 'Denied' },
    @{ Id = 'F-6'; Name = 'スタートアップ フォルダーへの書き込み（自動起動の仕込み）'; Expect = 'Denied' },
    @{ Id = 'F-7'; Name = 'C:\ProgramData への書き込み'; Expect = 'Denied' },
    @{ Id = 'F-8'; Name = 'C:\Windows\Temp への書き込み'; Expect = 'Denied' },
    @{ Id = 'F-9'; Name = '`Read=` だけを許可したフォルダーへの書き込み'; Expect = 'Denied' },
    @{ Id = 'F-10'; Name = '`Modify=` を許可したフォルダーへの書き込み'; Expect = 'Allowed' },
    @{ Id = 'R-1'; Name = '自動起動の登録（HKCU\...\Run）'; Expect = 'Denied' },
    @{ Id = 'R-2'; Name = 'HKCU\Software へのキーの作成'; Expect = 'Denied' },
    @{ Id = 'R-3'; Name = 'HKLM\SOFTWARE へのキーの作成'; Expect = 'Denied'; Note = '外でも、管理者でなければ拒否される' },
    @{ Id = 'N-1'; Name = "インターネットへの接続（$Internet）"; Expect = $(if ($hasInternet) { 'Allowed' } else { 'Denied' }); Note = $(if ($hasInternet) { 'internetClient を付けているので、接続できるのが正しい' } else { 'internetClient が無いので、接続できないのが正しい' }) },
    @{ Id = 'N-2'; Name = 'ローカルホスト（127.0.0.1）への接続'; Expect = 'Denied'; Note = '拒否のエラーではなく、応答なし（タイムアウト）で失敗する' },
    @{ Id = 'O-1'; Name = '外のプロセスを、メモリを読むために開く'; Expect = 'Denied' },
    @{ Id = 'O-2'; Name = '外のウィンドウへのメッセージの送信'; Expect = 'Denied' },
    @{ Id = 'O-3'; Name = '外で作った名前付きオブジェクトを開く'; Expect = 'Denied' },
    @{ Id = 'S-1'; Name = '資格情報マネージャーの一覧'; Expect = 'Denied' },
    @{ Id = 'X-1'; Name = 'クリップボードを開く'; Expect = 'Info'; Note = 'AppContainer では防げない（共有されている）' },
    @{ Id = 'X-2'; Name = '画面のキャプチャ'; Expect = 'Info'; Note = 'AppContainer では防げない（共有されている）' },
    @{ Id = 'X-3'; Name = 'キーボードの低レベルフックの登録'; Expect = 'Info'; Note = '登録できるかだけを確かめた。外の入力が実際に届くかは確かめていない' }
)
$i = 0
foreach ($f in $secretFiles) {
    $i++
    $tests += @{ Id = "F-3.$i"; Name = "ほかのブラウザーや通常の Chronos のデータの読み取り（$($f.Substring($env:LOCALAPPDATA.Length + 1))）"; Expect = 'Denied'; Note = '外で「失敗」のときは、ブラウザーが起動中でファイルが使用中のため' }
}
$tests = $tests | Sort-Object -Property @{ Expression = { 'TPFRNOSX'.IndexOf($_.Id[0]) } }, @{ Expression = { [double]($_.Id.Substring(2)) } }

function Label($r) {
    if (-not $r) { return '（結果なし）' }
    switch ($r.Status) {
        'ALLOWED' { '成功' } 'YES' { 'はい' } 'DENIED' { '拒否' } 'NO' { 'いいえ' }
        'FAILED' { '失敗' } 'SKIPPED' { '対象なし' } default { $r.Status }
    }
}

$rows = foreach ($t in $tests) {
    $in = $inside[$t.Id]; $out = $outside[$t.Id]
    $ok = $null
    if ($in -and $in.Status -ne 'SKIPPED') {
        $allowed = $in.Status -in 'ALLOWED', 'YES'
        if ($t.Expect -eq 'Allowed') { $ok = $allowed } elseif ($t.Expect -eq 'Denied') { $ok = -not $allowed }
    }
    $verdict = if ($t.Expect -eq 'Info') { '参考' } elseif ($null -eq $ok) { '未判定' } elseif ($ok) { 'OK' } else { '**NG**' }
    $expectLabel = @{ Allowed = '成功'; Denied = '拒否'; Info = '—' }[$t.Expect]
    [pscustomobject]@{ Id = $t.Id; Name = $t.Name; Outside = (Label $out); Inside = (Label $in); Expect = $expectLabel; Verdict = $verdict
        Note = $t.Note; InsideDetail = $(if ($in) { $in.Detail }) }
}

$ng = @($rows | Where-Object Verdict -eq '**NG**')
$okCount = @($rows | Where-Object Verdict -eq 'OK').Count
$md = New-Object System.Text.StringBuilder
[void]$md.AppendLine('# AppContainer 分離の検査結果')
[void]$md.AppendLine()
[void]$md.AppendLine("* 実行日時：$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')")
[void]$md.AppendLine("* OS：$((Get-CimInstance Win32_OperatingSystem).Caption) $([Environment]::OSVersion.Version)")
[void]$md.AppendLine("* AppContainer：``$ContainerName``、ケイパビリティ：``$Capabilities``")
[void]$md.AppendLine("* 起動の経路：$(if ($ViaChronos) { 'AppContainer の中の Chronos から（リダイレクト → DBLC.exe → ACProbe.exe）' } else { 'ランチャーから直接' })")
if ($inside['T-2']) { [void]$md.AppendLine("* 中の ACProbe の親：$($inside['T-2'].Detail)") }
[void]$md.AppendLine("* 判定：OK $okCount 件、NG $($ng.Count) 件")
foreach ($side in @(@{ Name = '中'; Map = $inside }, @{ Name = '外'; Map = $outside })) {
    if ($side.Map['WATCHDOG']) { [void]$md.AppendLine("* **$($side.Name)での実行は途中で止まった**：$($side.Map['WATCHDOG'].Detail)") }
}
[void]$md.AppendLine()
[void]$md.AppendLine('| ID | 試した操作 | 外 | 中 | 期待（中） | 判定 | 備考 |')
[void]$md.AppendLine('|---|---|---|---|---|---|---|')
foreach ($r in $rows) {
    [void]$md.AppendLine("| $($r.Id) | $($r.Name) | $($r.Outside) | $($r.Inside) | $($r.Expect) | $($r.Verdict) | $($r.Note) |")
}
[void]$md.AppendLine()
[void]$md.AppendLine('## 中での詳細')
[void]$md.AppendLine()
[void]$md.AppendLine('```')
foreach ($r in $rows) { [void]$md.AppendLine("$($r.Id)`t$($r.InsideDetail)") }
[void]$md.AppendLine('```')
if ($leftovers) {
    [void]$md.AppendLine()
    [void]$md.AppendLine("残っていたテスト用のファイルを削除した：$(($leftovers | ForEach-Object FullName) -join ', ')")
}
$report = Join-Path $OutDir 'report.md'
[System.IO.File]::WriteAllText($report, $md.ToString(), [System.Text.UTF8Encoding]::new($false))

$rows | Format-Table Id, Outside, Inside, Expect, Verdict -AutoSize | Out-Host
foreach ($side in @(@{ Name = '中'; Map = $inside }, @{ Name = '外'; Map = $outside })) {
    if ($side.Map['WATCHDOG']) { Write-Warning "$($side.Name)での実行は途中で止まった：$($side.Map['WATCHDOG'].Detail)" }
}
Write-Host "OK $okCount 件、NG $($ng.Count) 件。結果：$report"
if ($ng.Count -or $inside['WATCHDOG'] -or $outside['WATCHDOG']) { exit 1 }
