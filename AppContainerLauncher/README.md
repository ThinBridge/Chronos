AppContainer ランチャー（Chronos.exe）
======================================

AppContainer 版 Chronos の起動用プログラムです。
ThinApp 版では、ThinApp のパッケージである `Chronos.exe` が `ChronosN.exe` を仮想環境の中で起動していました。このランチャーは同じ位置づけで、`ChronosN.exe` を AppContainer の中で起動します。
ThinApp などの追加の製品は要りません。Windows 標準の AppContainer の機能だけを使います。

現在は開発中です。製品として配布するには、「今後の対応」に挙げた点への対応が必要です。

## 仕組み

ランチャーは次の処理を行います。

1. AppContainer のプロファイルを作成する（既にある場合は SID を取得するだけ）
2. `ChronosAC.ini` の `[Access]` に書かれたフォルダに、この AppContainer からのアクセス許可を付ける
3. `Capabilities` に書かれたケイパビリティを付けて、ターゲット（既定では `ChronosN.exe`）を AppContainer の中で起動する
4. 起動したプロセスのトークンを調べ、AppContainer の中で動いているか（`TokenIsAppContainer`、整合性レベル）を記録する

```
Chronos.exe ──(CreateProcess + PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES)──▶ ChronosN.exe（AppContainer の中）
                                                                                   └ CEF の子プロセス（AppContainer を引き継ぐ）
```

`ChronosN.exe` を直接起動した場合も、AppContainer の中で動きます。
ThinApp の外、かつ AppContainer の外で起動された `ChronosN.exe` は、同じフォルダの `Chronos.exe` を起動して終了します（`Sazabi.cpp` の `InitFunc_ExecOnVOS`）。そのため、次の流れになります。

```
ChronosN.exe（外）──▶ Chronos.exe（ランチャー）──▶ ChronosN.exe（AppContainer の中）
```

ランチャーは、ターゲットを AppContainer の外では起動しません。AppContainer を用意できなかった場合は、エラーを表示して終了します。
また、`Target=` がランチャー自身を指している場合は、起動を繰り返さないようにエラーにします。

## Chronos 本体側の対応

AppContainer の中で動かすために、Chronos 本体には次の対応を入れています（どれも対応済み）。

* AppContainer の中で動いているかを判定する（`SBUtil::IsRunningInAppContainer()`、`sbcommon.h`）。
* AppContainer の中では、ThinApp 版の `Chronos.exe` を探す処理（`InitFunc_ExecOnVOS`）を飛ばす。
* ファイルを開くときに、MFC の `CFile::Open` / `CStdioFile::Open` の代わりに `CChronosStdioFile`（`sbcommon.h`）を使う。`CFile::Open` は AppContainer の中では失敗するため（「技術メモ」を参照）。今後ファイルを開く処理を追加する際も、`CFile::Open` を直接使わないこと。

## ビルド

`Sazabi.sln` に含まれているので、Chronos 本体と一緒にビルドされます。
ソリューションの構成との対応は次のとおりです（どちらも `Win32` の場合だけビルドされます）。

| ソリューションの構成 | ランチャーの構成 |
|---|---|
| `D64_CSG` | `Debug` |
| `R64_CSG` | `Release` |

ランチャーだけをコマンドラインでビルドする場合は、開発者コマンドプロンプトで次のように実行します。

```
msbuild Sazabi.sln -t:AppContainerLauncher -p:Configuration=R64_CSG -p:Platform=Win32
```

`AppContainerLauncher.vcxproj` を直接ビルドすることもできます（`-p:Configuration=Release -p:Platform=Win32`）。

`bin\<Platform>\<Configuration>\` に `Chronos.exe` と `ChronosAC.ini` が出力されます。
`ChronosN.exe` の出力先（`D32\`、`R32\`）には出力されないので、使うときはコピーしてください。

## 使い方

`Chronos.exe` と `ChronosAC.ini` を `ChronosN.exe` と同じフォルダに置いて、`Chronos.exe` または `ChronosN.exe` を起動します。
別の場所に置く場合は、ini の `Target=` にターゲットのフルパスを書きます。

```
Chronos.exe [/ac:config=<ini>] [/ac:wait] [/ac:info] [/ac:reset] [Chronos への引数...]
```

| オプション | 内容 |
|---|---|
| `/ac:config=<ini>` | 使う設定ファイルを指定する（既定は Chronos.exe と同じフォルダの `ChronosAC.ini`） |
| `/ac:wait` | 起動したプロセスの終了を待ち、その終了コードを返す |
| `/ac:info` | 設定と AppContainer の情報を表示するだけで、起動はしない |
| `/ac:reset` | `[Access]` で付けた許可を取り消し、AppContainer プロファイルを削除する |

`/ac:` で始まる引数はコマンドラインの先頭にまとめて書きます。それより後ろの引数は、加工せずにそのまま Chronos に渡します。

```
Chronos.exe https://example.com/
Chronos.exe /ac:wait /ac:config=C:\work\test.ini https://example.com/
```

`/ac:reset` は、Chronos を終了してから実行してください。
Chronos がまだ動いていると、プロファイルの削除が共有違反（`0x80070020`）で失敗します。

### 表示と出力

ユーザーが普段起動するプログラムなので、GUI アプリ（サブシステムは Windows）にしています。起動してもコンソールウィンドウは表示されません。
経過は、`OutputDebugString` に常に出力します（DebugView などで見られます）。標準出力には、次の場合だけ出力します。

* 標準出力がファイルやパイプにリダイレクトされている（例：PowerShell で `& .\Chronos.exe /ac:info | Out-Host`）
* コマンドプロンプトなどのコンソールから起動した（親のコンソールに出力する。ただし、コマンドプロンプトはランチャーの終了を待たないので、プロンプトの後ろに表示される）

起動に失敗した場合は、エラーの内容をメッセージボックスで表示します。ただし、標準出力がリダイレクトされている場合は、メッセージボックスを出さずに標準出力にだけ書きます（スクリプトから使う場合に止まらないようにするため）。

AppContainer の中で動いていることは、出力をリダイレクトして起動し、次の行で確かめられます。

```
[ChronosAC] Child token   : TokenIsAppContainer=1
[ChronosAC] Child token   : AppContainerSid=S-1-15-2-...
[ChronosAC] Child token   : IntegrityLevel=0x1000 (Low)
```

## 設定（ChronosAC.ini）

ini は ASCII のみで書いてください。日本語のパスを使う場合は、UTF-16 LE（BOM 付き）で保存します。

`[Launcher]`

| キー | 内容 |
|---|---|
| `ContainerName` | AppContainer の名前（既定は `Chronos.AppContainer`）。名前を変えると、別の AppContainer（別の SID）になる |
| `Target` / `WorkingDir` | AppContainer の中で起動する exe と、その作業フォルダー |
| `Capabilities` | 付けるケイパビリティ（カンマ区切り）。名前（`internetClient` など）または SID（`S-1-15-3-...`）で書く |
| `LessPrivileged` | `1` にすると LPAC（Less Privileged AppContainer）として起動する |
| `Wait` | `1` にすると `/ac:wait` と同じ動作になる |
| `ChronosConfig` | AppContainer の外にある、Chronos に読ませる設定ファイル。読み取りの許可を付け、`/ChronosConfig="<パス>"` を Chronos に渡す（「Chronos の設定ファイルとダウンロード先」を参照） |

主なケイパビリティは次のとおりです。

| ケイパビリティ | 内容 |
|---|---|
| `internetClient` | インターネットへの接続 |
| `internetClientServer` | インターネットとの送受信（待ち受けを含む） |
| `privateNetworkClientServer` | イントラネット・ホームネットワークへの接続 |
| `enterpriseAuthentication` | ドメイン資格情報の使用（統合 Windows 認証） |
| `sharedUserCertificates` | ユーザーの証明書ストアの使用（クライアント証明書） |

`[Access]`

| 書き方 | 内容 |
|---|---|
| `Read=<パス>` | 読み取りと実行を許可する（配下のフォルダー・ファイルにも継承） |
| `Modify=<パス>` | 読み取り・書き込み・実行・削除を許可する（フォルダーが無ければ作成する） |

同じキーを複数行書けます。パスには、`%VAR%`（環境変数）、`{LauncherDir}`（Chronos.exe のフォルダー）、`{TargetDir}`（ターゲットの exe のフォルダー）を使えます。

以前の既定値は `Chronos.AppContainer.Sample` でした。そのプロファイル（`%LOCALAPPDATA%\Packages\chronos.appcontainer.sample`）が残っている場合は、`ContainerName=Chronos.AppContainer.Sample` と、当時と同じ `[Access]` を書いた ini を用意し、Chronos を終了してから `Chronos.exe /ac:config=<その ini> /ac:reset` を実行すると、プロファイルと付けた許可を消せます。

## Chronos の設定ファイルとダウンロード先

AppContainer の中では `%LOCALAPPDATA%` が振り替えられます。
そのため、何もしないと Chronos は `%LOCALAPPDATA%\Packages\<ContainerName を小文字にした名前>\AC\Chronos\Chronos.conf` を使い、AppContainer の外の Chronos の設定（`%LOCALAPPDATA%\Chronos\Chronos.conf`）を読みません。
設定は、次のどちらかの方法で渡します。

**方法 A：AppContainer の外の設定ファイルを読ませる（`ChronosConfig=`）**

ini の `[Launcher]` に、読ませる設定ファイルを書きます。

```ini
[Launcher]
ChronosConfig=%LOCALAPPDATA%\Chronos\Chronos.conf
```

ランチャーは、そのファイルに AppContainer からの読み取りの許可を付けます。そのうえで、Chronos に `/ChronosConfig="<パス>"` を渡します。
`%LOCALAPPDATA%` はランチャー（AppContainer の外）で展開されるので、本来のフォルダーを指します。

* Chronos は指定したファイルを読むだけで、書き換えません。読み込んだ設定は AppContainer の中の `...\AC\Chronos\Chronos.conf` に保存されます。そのため、AppContainer の中で設定画面から変えた内容は、指定したファイルには反映されません。
* 付けた読み取りの許可は、`/ac:reset` で取り消されます。
* コマンドラインで `/ChronosConfig=` を指定した場合は、そちらが優先されます。ランチャーは ini の `ChronosConfig` を渡しません。
* 読み取りの許可が無いファイルを `/ChronosConfig=` で渡しても、Chronos は読み込めず、既定値で動きます。
* 読めるのは `Chronos.conf` だけです。`URL_DomainFilter.conf` などのフィルター設定は、引き続き `...\AC\Chronos` のものが使われます。

**方法 B：AppContainer の中の設定ファイルを直接書き換える**

1. 一度 Chronos を起動して終了する（AppContainer のプロファイルと設定ファイルが作られる）
   * プロファイルを作った直後の起動では、`...\AC\Chronos` フォルダーがまだ無いため、起動時の `Chronos.conf` の保存が失敗する（正常に終了しても作られない。終了時にフォルダーだけが残るので、2 回目の起動で作られる）。`Chronos.conf` が無い場合は、もう一度起動して終了する。
2. `...\AC\Chronos\Chronos.conf` を開いて書き換える
3. もう一度起動する

プロファイルがまだ無いときに `...\AC\Chronos` へファイルを置くと、ランチャーがプロファイルを作る際に消えてしまいます。必ず一度起動してから書いてください。
また、この方法では AppContainer の中の Chronos が設定ファイルを書き換えられます。設定を外から固定したい場合は、方法 A で、ユーザーが書き換えられない場所（管理者が管理するフォルダー）のファイルを指定します。

**ダウンロード先**

AppContainer の中では既定の Downloads フォルダーを使えません。そのため、`NativeDownloadPath=` を設定しないとダウンロードはエラーになります。
`NativeDownloadPath=` には、`[Access]` で `Modify=` を付けたフォルダーを書いてください。
方法 A で外の設定ファイルを読ませる場合も、そのファイルに `NativeDownloadPath=` が無ければ同じエラーになります。

## 開発環境で試す手順

1. `Sazabi.sln` を構成 `D64_CSG`（またはリリース版なら `R64_CSG`）、プラットフォーム `Win32` でビルドする。`ChronosN.exe` は `D32\`（`R32\`）に、ランチャーは `AppContainerLauncher\bin\Win32\Debug\`（`Release\`）に出力される。
2. `Chronos.exe` と `ChronosAC.ini` を `D32\`（`R32\`）にコピーする。
3. 必要に応じて `ChronosAC.ini` を書き換える。ダウンロードを試す場合は、`Modify=` で保存先のフォルダーを許可し、設定ファイルの `NativeDownloadPath=` にそのフォルダーを書く。
4. `Chronos.exe` または `ChronosN.exe` を起動する。
5. 終わったら、Chronos を終了してから `Chronos.exe /ac:reset` を実行する。付けたアクセス許可が取り消され、AppContainer プロファイル（`%LOCALAPPDATA%\Packages\<ContainerName>`）と `...\AC` 以下のデータが削除される。

## 現在の制限

### 動作の制限

* AppContainer の外の Chronos とは、キャッシュと Cookie を共有しない。設定は、`ChronosConfig=` を使えば外のファイルを読めるが、中で変えた内容は外に書き戻されない。
* ローカルホスト（`127.0.0.1`）には接続できない。
* 既定のブラウザーへのリダイレクト（DBLC.exe）は動かない。
* ダウンロードしたファイルを、ほかのアプリで開くことはできない（開いたアプリも AppContainer に入るため）。
* `NativeDownloadPath=` を設定しないと、ダウンロードできない。
* 保存ダイアログを開くと、デスクトップにアクセスできないというメッセージが一度出る。閉じればそのまま保存できる。
* 新しいプロファイルでの初回起動では、`Chronos.conf` が作られない（方法 B を参照）。

### 製品として使うための制限

* ランチャーは Chronos を起動するとすぐに終了する（`/ac:wait` を除く）。ブローカー、プロセスの監視、終了時のプロファイルの削除は、まだ無い。
* AppContainer のプロファイルは、起動のたびに作り直さない。前回のキャッシュや Cookie が残る。
* `ChronosAC.ini` と `/ac:config=` は、ユーザーが書き換えたり指定したりできる。分離の設定を管理者が強制する仕組みは、まだ無い。
* アクセス許可は、起動のたびにユーザーの権限で付けている。ユーザーが変更できないフォルダー（`C:\Program Files` など）には付けられない。
* `ChronosN.exe` を AppContainer も ThinApp も使わずに起動する道が残っている（`Sazabi.cpp` の `InitFunc_ExecOnVOS`）。
  * デバッグ版は、同じフォルダに `Chronos.exe` が無ければ、そのまま起動する。
  * リリース版でも、「起動に必要なファイルが見つかりません」のメッセージで Shift キーを押しながら OK を押すと、そのまま起動する。
  * ファイル名が `ChronosN.exe` 以外だと、この判定自体が行われない。

## 確認できたこと（2026-12-07〜12-17、Windows 11、Chronos 17.0.156.0）

* デバッグ版とリリース版（CEF 156）の `ChronosN.exe` が AppContainer の中で起動し、`https://example.com/` を表示できた。
  * ブラウザー本体と GPU、レンダラー、ユーティリティの子プロセスは、すべて AppContainer の中で動いていた（整合性レベルは Low）。
  * Chronos は `settings.no_sandbox = true` で動いているため、Chromium のサンドボックスと入れ子になる問題は起きない。なお、Chromium のサンドボックスを有効にすると、AppContainer の中では起動しない（ウィンドウステーションとデスクトップを作れず、`sandbox::policy::Sandbox::Initialize` の `CHECK` で落ちる）。
* `ChronosN.exe` を直接起動すると、`Chronos.exe` を経由して AppContainer の中で起動した（リリース版）。
* AppContainer の中では `%LOCALAPPDATA%` が `%LOCALAPPDATA%\Packages\<ContainerName>\AC` に振り替えられる。
  * Chronos はユーザーデータのフォルダーとして `...\AC\Chronos` を使い、設定ファイル、トレースログ、CEF キャッシュはそこに書かれた。
  * ユーザーデータのフォルダーに許可を付ける必要はない。
* AppContainer の中からユーザーのプロファイル直下（`%USERPROFILE%`）への書き込みは拒否された。

### 機能ごとの結果

| 項目 | 結果 | 詳細 |
|---|---|---|
| インターネットへの接続 | ○（`internetClient` が必要） | ケイパビリティなしでは `https://example.com/` を開けず、エラーページになった。`internetClient` を付けると表示できた。 |
| ループバック（`127.0.0.1`） | × | `privateNetworkClientServer` を付けても、ローカルの HTTP サーバーにリクエストが届かなかった（AppContainer の外からは表示できた）。AppContainer のループバック分離による。許可するには、管理者権限で `CheckNetIsolation LoopbackExempt -a -p=<Container SID>` を実行する必要がある（未検証）。 |
| 設定ファイルの読み込みと保存 | ○ | `CChronosStdioFile` への置き換えで読み書きできるようになった。 |
| ダウンロード（`NativeDownloadPath` あり） | ○ | `Modify=` で許可したフォルダーに保存できた。 |
| ダウンロード（`NativeDownloadPath` なし） | × | AppContainer の中では `SHGetKnownFolderPath(FOLDERID_Downloads)` がアクセス拒否（`0x80070005`）を返す。そのため、保存ダイアログを開く前に「ダウンロードフォルダー[\]の取得に失敗しました」と表示されて止まる（`APIHook.cpp` の `ChronosFileSaveDialog::SetUp`）。 |
| クリップボード | ○ | AppContainer の中から書き込み・読み取りでき、外からも書き込んだ内容が見えた。 |
| URL を既定のブラウザーで開く（`ShellExecute`） | × | `ShellExecuteEx("https://...")` がエラー 1155（`ERROR_NO_ASSOCIATION`）で失敗した。 |
| ブラウザーの exe を直接起動（`CreateProcess`、DBLC.exe と同じ方式） | × | `msedge.exe` は起動したが、AppContainer を引き継いで中で動き、ページは開けなかった（タイトルは「無題」のまま）。 |
| 終了 | ○ | 終了時の確認で「はい」を選ぶと、すべてのプロセスが終わった。この確認は `MB_DEFAULT_DESKTOP_ONLY` のため、csrss のウィンドウとして表示される。 |
| LPAC（`LessPrivileged=1`） | × | Chronos は起動直後に `0xC0000135`（`STATUS_DLL_NOT_FOUND`）で終了した。 |

### 技術メモ：MFC のファイル操作が失敗する

AppContainer の中では、MFC の `CFile::Open`（`CStdioFile` も同じ）が、ファイル自体にアクセスできても失敗する。

* `CFile::Open` は、開く前に `_AfxFullPath2` でパスを正規化する。その中で、ドライブのルートに対して `GetVolumeInformation("C:\")` を呼ぶ（MFC のソース `atlmfc\src\mfc\filecore.cpp`）。
* AppContainer にはドライブのルートを開く権限がないため、`GetVolumeInformation` がエラー 5（アクセス拒否）で失敗する。すると、`CFile::Open` はファイルを開かずに `FALSE` を返す。
* 同じプロセスから `CreateFile` で直接開くと、同じファイルを読み書きできた（32 ビットの調査用 exe で確認）。

Chronos の設定の読み込み（`AppSettings::LoadDataFromFile`）と保存（`SaveDataToFileEx`）は `CStdioFile` を使っている。そのため、AppContainer の中ではどちらも黙って失敗し、設定は既定値のままになる。
一時的にトレースを入れて確かめたところ、`/ChronosConfig` で指定したファイルは存在する（`PathFileExists` は真）のに、読み込み後の `NativeDownloadPath` は空だった。保存も `GetLastError() = 5` で失敗していた。
`CFile` / `CStdioFile` はほかにも、設定画面（`DlgSetting.cpp`）、`MainFrm.cpp`、`DlgDebugWnd.cpp` などで使われている。

#### 対応（2026-12-08）

`sbcommon.h` に `CChronosStdioFile` を追加し、Chronos 本体の `CFile` / `CStdioFile` でファイルを開く箇所をすべてこれに置き換えた（20 か所）。

* `sbcommon.h`：設定の読み込みと保存、URL リスト（リダイレクト、ドメインフィルター、ポップアップフィルター、カスタムスクリプト）の読み込み
* `DlgSetting.cpp`：設定画面でのドメインフィルター、ポップアップフィルター、カスタムスクリプトの読み書き
* `MainFrm.cpp`：ウィンドウの復元用ファイルの読み書き
* `Sazabi.cpp`：トレースログ（`Chronos_trace.log`）
* `client_handler.cpp`：コンソールログ（`console.log`）
* `DlgDebugWnd.cpp`：スクリプトエディターの読み書き

`CFile` で開いてバイナリとして読み書きしていた 2 か所は、`CFile::typeBinary` を付けて開くようにした。
`CChronosStdioFile` は `CStdioFile` の派生クラスで、`Open` だけを置き換える。CRT の `_wfsopen` でファイルを開き、そのストリームを `CStdioFile` に渡すため、`GetVolumeInformation` を通らない。
テキストモードで開く点は `CStdioFile::Open` と同じなので、`ReadString` / `WriteString` の動作は変わらない。

* AppContainer の中
  * Chronos が `...\AC\Chronos\Chronos.conf` を読み、保存もできた。
  * 保存ダイアログが `NativeDownloadPath` のフォルダーで開いた。そのフォルダーに `Modify` の許可を付けておくと、ダウンロードしたファイルを保存できた。
  * ダイアログを開くと「`C:\Users\<user>\Desktop` にアクセスできません」というエラーが一度出た。ナビゲーションウィンドウがデスクトップを開こうとして拒否されるためと思われる。閉じれば保存を続けられる。
* AppContainer の外
  * `NativeDownloadPath` のフォルダーへの保存は、修正の前後で同じように動いた。
* どちらの場合も、デバッグ版では保存の直後に MFC のアサーション（`wincore.cpp` 969 行目、`CWnd::AssertValid`）が出た。
  * 修正前のコードでも同じように出るので、今回の修正とは関係のない既存の問題である。
  * 「無視」を押せば続行でき、ファイルは保存されている。

`CChronosStdioFile::Open` は、作成と切り詰めの動作を `CFile::Open` に合わせている。

| フラグ | 動作 |
|---|---|
| `modeCreate` | ファイルが無ければ作り、有れば空にする |
| `modeCreate \| modeNoTruncate` | ファイルが無ければ作り、有ればそのまま開く |
| `modeCreate` なし | 既存のファイルだけを開く |

どの場合も、読み書きの位置はファイルの先頭になる。

すべて置き換えた後に、次の項目を確かめた。

* AppContainer の中
  * 設定ファイルを読み込み、保存できた。
  * URL フィルターのファイルを読めた。`URL_DomainFilter.conf` に `example.com` を拒否するルールを書くと、`https://example.com/` が開かれなかった。一致しないルールでは表示された。
  * トレースログ（`Chronos_trace.log`）を `...\AC\Chronos` に書き込めた。
  * 指定したフォルダーにダウンロードを保存できた。
* AppContainer の外
  * `/ChronosConfig` で指定した設定ファイルを読み込めた。
  * トレースログを書き込めた。
  * 指定したフォルダーにダウンロードを保存できた。

設定画面からの保存、ウィンドウの復元、コンソールログ、スクリプトエディターは、UI からの操作が必要なため確かめていない。

「AppContainer の中で使えない既知フォルダー」は Downloads のほかに Documents と Desktop もあり、いずれもアクセス拒否（`0x80070005`）になる。
`%TEMP%` は `...\AC\Temp` に振り替えられる。

ネットワークの検証は、ケイパビリティの組み合わせを変えて、デバッグ版の Chronos で URL を開いて行った。
クリップボードと外部プロセスの起動は、同じ API を呼ぶ小さな調査用 exe を AppContainer の中で動かして確かめた。

ネットワークの検証は、ケイパビリティの組み合わせを変えて、デバッグ版の Chronos で URL を開いて行った。
クリップボードと外部プロセスの起動は、同じ API を呼ぶ小さな調査用 exe を AppContainer の中で動かして確かめた。

## 分離の検査（ACProbe）

[ACProbe](ACProbe/README.md) で、AppContainer の中からコマンドの実行、ユーザーのファイルの読み書き、自動起動の登録、ローカルホストへの接続、ほかのプロセスへの干渉などを試し、OS が止めていることを確かめられます。外でも同じ検査を実行して比べます。

```powershell
.\AppContainerLauncher\ACProbe\run-probe.ps1
```

2026-12-17 の結果は、ケイパビリティありとなしのどちらも、判定した 23 件がすべて期待どおりでした。

## まだ確かめていないこと

* イントラネットのサイト（`privateNetworkClientServer`）。検証した環境には、接続先にできる別のホストがなかった。
* プロキシ、統合 Windows 認証（`enterpriseAuthentication`）、クライアント証明書（`sharedUserCertificates`）、社内 CA の証明書
* 印刷、アップロード（ファイルを開くダイアログ）
* ファイルサーバー（UNC パス）への接続
* AppContainer ごとのファイアウォール規則（`New-NetFirewallRule -Package`）で、接続先を絞れるか
* `C:\Program Files` 配下にインストールした場合（`ALL APPLICATION PACKAGES` に読み取りが許可されているため、`Read={TargetDir}` は不要になるはず）
* Windows Server や、Azure Virtual Desktop などのマルチセッション環境、FSLogix などのプロファイル管理との組み合わせ

詳しいテスト項目は [TESTING.md](TESTING.md) を参照してください。

## 今後の対応

対応済み：

* リリース版の `ChronosN.exe` が、AppContainer の中で ThinApp のチェックで止まらないようにする。
* `CFile::Open` / `CStdioFile::Open` を `CChronosStdioFile` に置き換える。
* ランチャーの名前を `Chronos.exe` にし、`ChronosN.exe` の直接起動でも AppContainer で動くようにする。
* ランチャーを GUI アプリにする。

未対応：

* **ブローカー**：既定のブラウザーへのリダイレクト（DBLC.exe）やお気に入りの操作を、AppContainer の外で動くランチャーに依頼する形にする。中から起動すると、ブラウザーも AppContainer に閉じ込められて動かない。依頼の内容（URL の種類など）はランチャー側で検査し、コマンドラインはランチャーが組み立てる。
* **プロセスの監視**：ランチャーが Chronos をジョブオブジェクトに入れ、中で起動された想定外のプロセス（`cmd.exe` など）を止めて記録する。
* **プロファイルのリセット**：起動時と終了時に AppContainer のプロファイルを削除して作り直す（ThinApp 版の `RemoveSandboxOnStart` / `RemoveSandboxOnExit` に相当）。
* **設定の保護**：分離の設定を管理者が守る場所（`C:\Program Files` の設定ファイルや `HKLM` のポリシー）から読み、ユーザーが `/ac:config=` で変えられないようにする。アクセス許可はインストーラーで付ける。
* **隔離なしの起動を塞ぐ**：リリース版では、Shift キーでの続行と、ファイル名による判定の抜け道を無くす。隔離なしで動かす必要がある場合は、管理者のポリシーで許可したときだけにする。
* **Chronos 自身による確認**：起動時に、自分の AppContainer の名前とケイパビリティが管理者のポリシーと合っているかを確かめる。
* **多重起動**：AppContainer の中の名前付きオブジェクトは外から見えないので、二重起動の判定と URL の受け渡しを見直す。
* **ダウンロード先**：Known Folder の Downloads に頼らずに決める（AppContainer から書き込めるフォルダーを既定にする、またはランチャーで許可したフォルダーを設定で渡す）。
* **初回起動の設定ファイル**：`InitFunc_Settings` で、保存の前に `%LOCALAPPDATA%\Chronos` を作る。
* ローカルホストやイントラネットで動く業務システムを開く必要がある場合は、ループバックの例外登録とケイパビリティの設計が要る。
