AppContainer ランチャーのサンプル（ChronosAC.exe）
==================================================

Chronos を AppContainer の中で起動したときに何が動き、何が動かないかを確かめるための、検証用のランチャーです。

ランチャー自体は Chronos 本体に手を加えずに使えます。
ただし、AppContainer の中で設定ファイルやログを読み書きするには、本体側の修正が必要です。
この修正では、`CFile::Open` / `CStdioFile::Open` を使っていた箇所を `CChronosStdioFile`（`sbcommon.h`）に置き換えています（詳しくは「MFC のファイル操作が失敗する」を参照）。
修正前の Chronos でも起動とページの表示はできますが、設定は既定値のまま動きます。

ランチャーが行うのは次の処理だけです。

1. AppContainer のプロファイルを作成する（既にある場合は SID を取得するだけ）
2. `ChronosAC.ini` の `[Access]` に書かれたフォルダに、この AppContainer からのアクセス許可を付ける
3. `Capabilities` に書かれたケイパビリティを付けて、ターゲット（既定では `ChronosN.exe`）を AppContainer の中で起動する
4. 起動したプロセスのトークンを調べ、AppContainer の中で動いているか（`TokenIsAppContainer`、整合性レベル）を表示する

```
ChronosAC.exe ──(CreateProcess + PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES)──▶ ChronosN.exe（AppContainer の中）
                                                                                   └ CEF の子プロセス（AppContainer を引き継ぐ）
```

## ビルド

Visual Studio 2022 で `AppContainerLauncher.vcxproj` を開いてビルドします。
コマンドラインでビルドする場合は、開発者コマンドプロンプトで次のように実行します。

```
msbuild AppContainerLauncher.vcxproj -p:Configuration=Release -p:Platform=Win32
```

`bin\<Platform>\<Configuration>\` に `ChronosAC.exe` と `ChronosAC.ini` が出力されます。
コンソールアプリなので、実行すると経過がコンソールに表示されます（`OutputDebugString` にも出力します）。

## 使い方

`ChronosAC.exe` と `ChronosAC.ini` を `ChronosN.exe` と同じフォルダに置いて実行します。
別の場所に置く場合は、ini の `Target=` にターゲットのフルパスを書きます。

```
ChronosAC.exe [/ac:config=<ini>] [/ac:wait] [/ac:info] [/ac:reset] [Chronos への引数...]
```

| オプション | 内容 |
|---|---|
| `/ac:config=<ini>` | 使う設定ファイルを指定する（既定は ChronosAC.exe と同じフォルダの `ChronosAC.ini`） |
| `/ac:wait` | 起動したプロセスの終了を待ち、その終了コードを返す |
| `/ac:info` | 設定と AppContainer の情報を表示するだけで、起動はしない |
| `/ac:reset` | `[Access]` で付けた許可を取り消し、AppContainer プロファイルを削除する |

`/ac:` で始まる引数はコマンドラインの先頭にまとめて書きます。それより後ろの引数は、加工せずにそのまま Chronos に渡します。

```
ChronosAC.exe https://example.com/
ChronosAC.exe /ac:wait /ac:config=C:\work\test.ini https://example.com/
```

`/ac:reset` は、Chronos を終了してから実行してください。
Chronos がまだ動いていると、プロファイルの削除が共有違反（`0x80070020`）で失敗します。

## Chronos を AppContainer の中で起動する手順

ここでは、リポジトリでビルドしたデバッグ版の `D32\ChronosN.exe` を AppContainer の中で起動する手順を説明します。
リリース版（`R32\ChronosN.exe`）も使えます。以前は ThinApp 版の `Chronos.exe` を探すチェックで止まっていましたが、AppContainer の中ではこのチェックを飛ばすように直しました（「確認できたこと」を参照）。

### 1. Chronos とランチャーをビルドする

Chronos は、`Sazabi.sln` を構成 `D64_CSG`、プラットフォーム `Win32` でビルドします。出力先は `D32\` です。
上記の本体側の修正を入れたうえでビルドしてください。

```
msbuild Sazabi.vcxproj -p:Configuration=D64_CSG -p:Platform=Win32
```

ランチャーは、このフォルダーで次のようにビルドします。

```
msbuild AppContainerLauncher.vcxproj -p:Configuration=Release -p:Platform=Win32
```

### 2. ChronosAC.ini を書く

`bin\Win32\Release\ChronosAC.ini` を開き、`Target` に `ChronosN.exe` のフルパスを書きます。
ダウンロードの保存先にするフォルダーがあれば、`Modify=` で書き込みを許可します。

```ini
[Launcher]
ContainerName=Chronos.AppContainer.Sample
Target=C:\path\to\Chronos\D32\ChronosN.exe
Capabilities=internetClient
[Access]
Read={TargetDir}
Modify=%USERPROFILE%\Downloads\ChronosAC
```

`Read={TargetDir}` は、AppContainer の中から `ChronosN.exe` と DLL を読めるようにするために必要です。
イントラネットのサイトを開く場合は、`Capabilities` に `privateNetworkClientServer` を加えます。

### 3. 起動する

```
bin\Win32\Release\ChronosAC.exe https://example.com/
```

コンソールに次のように表示されれば、Chronos は AppContainer の中で動いています。

```
[ChronosAC] Child token   : TokenIsAppContainer=1
[ChronosAC] Child token   : AppContainerSid=S-1-15-2-...
[ChronosAC] Child token   : IntegrityLevel=0x1000 (Low)
```

### 4. 設定ファイルを用意する

AppContainer の中では `%LOCALAPPDATA%` が振り替えられます。
そのため、何もしないと Chronos は `%LOCALAPPDATA%\Packages\<ContainerName を小文字にした名前>\AC\Chronos\Chronos.conf` を使い、普段の Chronos の設定（`%LOCALAPPDATA%\Chronos\Chronos.conf`）を読みません。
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
3. もう一度 `ChronosAC.exe` から起動する

プロファイルがまだ無いときに `...\AC\Chronos` へファイルを置くと、ランチャーがプロファイルを作る際に消えてしまいます。必ず一度起動してから書いてください。

**ダウンロード先**

AppContainer の中では既定の Downloads フォルダーを使えません。そのため、`NativeDownloadPath=` を設定しないとダウンロードはエラーになります。
`NativeDownloadPath=` には、手順 2 で `Modify=` を付けたフォルダーを書いてください。
方法 A で普段の設定ファイルを読ませる場合も、そのファイルに `NativeDownloadPath=` が無ければ同じエラーになります。

### 5. 片付ける

Chronos を終了してから、次のコマンドを実行します。`[Access]` で付けた許可が取り消され、AppContainer のプロファイルと `...\AC` 以下のデータが削除されます。

```
bin\Win32\Release\ChronosAC.exe /ac:reset
```

### この方法での制限

* AppContainer の外の Chronos とは、キャッシュと Cookie を共有しない。設定は、`ChronosConfig=` を使えば外のファイルを読めるが、中で変えた内容は外に書き戻されない。
* ローカルホスト（`127.0.0.1`）には接続できない。
* 既定のブラウザーへのリダイレクト（DBLC.exe）は動かない。
* 保存ダイアログを開くと、デスクトップにアクセスできないというメッセージが一度出る。閉じればそのまま保存できる。

## 設定（ChronosAC.ini）

ini は ASCII のみで書いてください。日本語のパスを使う場合は、UTF-16 LE（BOM 付き）で保存します。

`[Launcher]`

| キー | 内容 |
|---|---|
| `ContainerName` | AppContainer の名前。名前を変えると、別の AppContainer（別の SID）になる |
| `Target` / `WorkingDir` | AppContainer の中で起動する exe と、その作業フォルダー |
| `Capabilities` | 付けるケイパビリティ（カンマ区切り）。名前（`internetClient` など）または SID（`S-1-15-3-...`）で書く |
| `LessPrivileged` | `1` にすると LPAC（Less Privileged AppContainer）として起動する |
| `Wait` | `1` にすると `/ac:wait` と同じ動作になる |
| `ChronosConfig` | AppContainer の外にある、Chronos に読ませる設定ファイル。読み取りの許可を付け、`/ChronosConfig="<パス>"` を Chronos に渡す（手順 4 を参照） |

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

同じキーを複数行書けます。パスには、`%VAR%`（環境変数）、`{LauncherDir}`（ChronosAC.exe のフォルダー）、`{TargetDir}`（ターゲットの exe のフォルダー）を使えます。

## 確認できたこと（2026-12-07、Windows 11、Chronos 17.0.156.0）

* デバッグ版（`D32\ChronosN.exe`）は AppContainer の中で起動し、`https://example.com/` を表示できた。
  * ブラウザー本体と GPU、レンダラー、ユーティリティの子プロセスは、すべて AppContainer の中で動いていた（整合性レベルは Low）。
  * Chronos は `settings.no_sandbox = true` で動いているため、Chromium のサンドボックスと入れ子になる問題は起きなかった。
* リリース版（`R32\ChronosN.exe`）は、修正前は起動できなかった。
  * 「起動に必要なファイルが見つかりません。[...\Chronos.exe]」というエラーで止まる。
  * これは AppContainer が原因ではない。ThinApp の外で `ChronosN.exe` として起動されたリリース版は、ThinApp 化された `Chronos.exe` を探して起動するという既存の仕様による（`Sazabi.cpp` の `CSazabi::InitFunc_ExecOnVOS`）。
  * AppContainer の中で動いているとき（`SBUtil::IsRunningInAppContainer()` が真のとき）はこの処理を飛ばすように直した。修正後は起動し、`https://example.com/` を表示できた（2026-12-14、CEF 156）。
  * AppContainer の外で起動した場合は、これまでどおり `Chronos.exe` を探す。
* AppContainer の中では `%LOCALAPPDATA%` が `%LOCALAPPDATA%\Packages\<ContainerName>\AC` に振り替えられる。
  * Chronos はユーザーデータのフォルダーとして `...\AC\Chronos` を使い、CEF キャッシュはそこに書かれた。
  * ただし、修正前の Chronos では設定ファイル（`Chronos.conf`）の読み書きが失敗する（次の「MFC のファイル操作が失敗する」を参照）。
  * ユーザーデータのフォルダーに許可を付ける必要はない。
  * 一方で、通常の Chronos（AppContainer の外）とは、設定やキャッシュを共有しなくなる。
* AppContainer の中からユーザーのプロファイル直下（`%USERPROFILE%`）への書き込みは拒否された。

### 機能ごとの検証結果

| 項目 | 結果 | 詳細 |
|---|---|---|
| インターネットへの接続 | ○（`internetClient` が必要） | ケイパビリティなしでは `https://example.com/` を開けず、エラーページになった。`internetClient` を付けると表示できた。 |
| ループバック（`127.0.0.1`） | × | `privateNetworkClientServer` を付けても、ローカルの HTTP サーバーにリクエストが届かなかった（AppContainer の外からは表示できた）。AppContainer のループバック分離による。許可するには、管理者権限で `CheckNetIsolation LoopbackExempt -a -p=<Container SID>` を実行する必要がある（未検証）。 |
| ダウンロード | × | AppContainer の中では `SHGetKnownFolderPath(FOLDERID_Downloads)` がアクセス拒否（`0x80070005`）を返す。そのため、保存ダイアログを開く前に「ダウンロードフォルダー[\]の取得に失敗しました」と表示されて止まる（`APIHook.cpp` の `ChronosFileSaveDialog::SetUp`）。AppContainer の外では保存ダイアログが開く。 |
| ダウンロード先の設定（`NativeDownloadPath`） | ×（修正後は ○） | AppContainer の外では効く。修正前の Chronos は、中では設定ファイルを読めないため効かず、上と同じエラーになる。設定ファイルの開き方を直すと、指定したフォルダーに保存できた（次の節を参照）。 |
| クリップボード | ○ | AppContainer の中から書き込み・読み取りでき、外からも書き込んだ内容が見えた。 |
| URL を既定のブラウザーで開く（`ShellExecute`） | × | `ShellExecuteEx("https://...")` がエラー 1155（`ERROR_NO_ASSOCIATION`）で失敗した。 |
| ブラウザーの exe を直接起動（`CreateProcess`、DBLC.exe と同じ方式） | △ | `msedge.exe` は起動したが、AppContainer を引き継いで中で動き、ページは開けなかった（タイトルは「無題」のまま）。 |
| LPAC（`LessPrivileged=1`） | × | Chronos は起動直後に `0xC0000135`（`STATUS_DLL_NOT_FOUND`）で終了した。 |

### MFC のファイル操作が失敗する（設定ファイルを読めない原因）

AppContainer の中では、MFC の `CFile::Open`（`CStdioFile` も同じ）が、ファイル自体にアクセスできても失敗する。

* `CFile::Open` は、開く前に `_AfxFullPath2` でパスを正規化する。その中で、ドライブのルートに対して `GetVolumeInformation("C:\")` を呼ぶ（MFC のソース `atlmfc\src\mfc\filecore.cpp`）。
* AppContainer にはドライブのルートを開く権限がないため、`GetVolumeInformation` がエラー 5（アクセス拒否）で失敗する。すると、`CFile::Open` はファイルを開かずに `FALSE` を返す。
* 同じプロセスから `CreateFile` で直接開くと、同じファイルを読み書きできた（32 ビットの調査用 exe で確認）。

Chronos の設定の読み込み（`AppSettings::LoadDataFromFile`）と保存（`SaveDataToFileEx`）は `CStdioFile` を使っている。そのため、AppContainer の中ではどちらも黙って失敗し、設定は既定値のままになる。
一時的にトレースを入れて確かめたところ、`/ChronosConfig` で指定したファイルは存在する（`PathFileExists` は真）のに、読み込み後の `NativeDownloadPath` は空だった。保存も `GetLastError() = 5` で失敗していた。
`CFile` / `CStdioFile` はほかにも、設定画面（`DlgSetting.cpp`）、`MainFrm.cpp`、`DlgDebugWnd.cpp` などで使われている。

#### 修正して確かめた結果（2026-12-08）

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

以前「`/ChronosConfig` を指定すると AppContainer の外でも同じエラーになる」と記録していたが、これはテスト手順の誤りだった。
テストスクリプトが `...\AC\Chronos\Chronos.conf` を書いた後でランチャーがプロファイルを作り直したため、ファイルが消えていた。
外で改めて試すと、`NativeDownloadPath` は効いた。

「AppContainer の中で使えない既知フォルダー」は Downloads のほかに Documents と Desktop もあり、いずれもアクセス拒否（`0x80070005`）になる。
`%TEMP%` は `...\AC\Temp` に振り替えられる。

ネットワークの検証は、ケイパビリティの組み合わせを変えて、デバッグ版の Chronos で URL を開いて行った。
クリップボードと外部プロセスの起動は、同じ API を呼ぶ小さな調査用 exe を AppContainer の中で動かして確かめた。

## まだ確かめていないこと

* イントラネットのサイト（`privateNetworkClientServer`）。検証した環境には、接続先にできる別のホストがなかった。
* プロキシ、統合 Windows 認証（`enterpriseAuthentication`）、クライアント証明書（`sharedUserCertificates`）
* 印刷、アップロード（ファイルを開くダイアログ）
* `C:\Program Files` 配下にインストールした場合（`ALL APPLICATION PACKAGES` に読み取りが許可されているため、`Read={TargetDir}` は不要になるはず）

## 本体に組み込む際に対応が必要な点

検証結果から、Chronos 本体を AppContainer に対応させるには、少なくとも次の対応が要る。

* リリース版の `ChronosN.exe` が、AppContainer の中で起動したときに ThinApp のチェック（`InitFunc_ExecOnVOS`）で止まらないようにする（対応済み）。
* ファイルの読み書きで `CFile::Open` / `CStdioFile::Open` を使わないようにする。本体の使用箇所は、すべて `CChronosStdioFile` に置き換え済み。今後ファイルを開く処理を追加する際も、`CFile::Open` を直接使わないようにする。
* ダウンロード先を、Known Folder の Downloads に頼らずに決める（AppContainer から書き込めるフォルダーを既定にする、またはランチャー側で許可を付けたフォルダーを設定で渡す）。
* 既定のブラウザーへのリダイレクト（DBLC.exe）は、AppContainer の外で動くブローカーに依頼する形にする。中から起動すると、ブラウザーも AppContainer に閉じ込められて動かない。
* ローカルホストやイントラネットで動く業務システムを開く必要がある場合は、ループバックの例外登録とケイパビリティの設計が要る。

## 後片付け

テストが終わったら、Chronos を終了してから次のコマンドを実行します。
付けたアクセス許可が取り消され、AppContainer プロファイル（`%LOCALAPPDATA%\Packages\<ContainerName>`）が削除されます。

```
ChronosAC.exe /ac:reset
```
