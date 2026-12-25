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

ランチャーには、製品版（Release）と開発用（Debug）の 2 種類があります。製品版が ini から読むのは `Capabilities=` だけで、`/ac:config=` も使えません。隔離を緩める設定を、利用者が変えられないようにするためです。ほかの設定を変えて試す場合は、開発用を使います。

```
Chronos.exe [/ac:wait] [/ac:info] [/ac:reset] [/ac:filemanager] [Chronos への引数...]
```

| オプション | 内容 |
|---|---|
| `/ac:config=<ini>` | （開発用だけ）使う設定ファイルを指定する（既定は Chronos.exe と同じフォルダの `ChronosAC.ini`） |
| `/ac:wait` | 起動したプロセスの終了を待ち、その終了コードを返す |
| `/ac:info` | 設定と AppContainer の情報を表示するだけで、起動はしない |
| `/ac:reset` | `[Access]` で付けた許可を取り消し、AppContainer プロファイルを削除する |
| `/ac:filemanager` | Chronos を起動せずに、ファイルマネージャー（ChFiler.exe）を AppContainer の外で開く |

`/ac:` で始まる引数はコマンドラインの先頭にまとめて書きます。それより後ろの引数は、加工せずにそのまま Chronos に渡します。

```
Chronos.exe https://example.com/
Chronos.exe /ac:wait https://example.com/
```

`/ac:reset` は、Chronos を終了してから実行してください。
Chronos がまだ動いていると、プロファイルの削除が共有違反（`0x80070020`）で失敗します。

### 表示と出力

ユーザーが普段起動するプログラムなので、GUI アプリ（サブシステムは Windows）にしています。起動してもコンソールウィンドウは表示されません。
経過は、`OutputDebugString` に常に出力します（DebugView などで見られます）。標準出力には、次の場合だけ出力します。

* 標準出力がファイルやパイプにリダイレクトされている（例：PowerShell で `& .\Chronos.exe /ac:info | Out-Host`）
* コマンドプロンプトなどのコンソールから起動した（親のコンソールに出力する。ただし、コマンドプロンプトはランチャーの終了を待たないので、プロンプトの後ろに表示される）

起動に失敗した場合は、エラーの内容をメッセージボックスで表示します。ただし、標準出力がリダイレクトされている場合は、メッセージボックスを出さずに標準出力にだけ書きます（スクリプトから使う場合に止まらないようにするため）。

起動はできるものの設定どおりにならない問題がある場合は、起動した後に、まとめて 1 つのメッセージボックスで警告します（リダイレクトされている場合は、`WARN:` の行として標準出力にだけ書きます）。警告するのは、次の場合です。

* 使えないセクションやキー、知らないケイパビリティ名がある（書き間違いの可能性がある）。製品版では、開発用だけの設定も含む。ケイパビリティは、名前の代わりに SID で書けば警告しない
* 同じセクションや、`[Launcher]` の同じキーが複数ある、値が正しくない
* `ChronosConfig=` のファイルや、`[Access]` のパスが見つからない
* `[Access]` のパスに許可を付ける権限が無い、または `Modify=` のフォルダーを作成できない

許可を付ける権限が無くても、必要なアクセスがすでに許可されている場合は警告しません。たとえば、一般ユーザーは `C:\Program Files` 配下のフォルダーの許可を変更できませんが、`ALL APPLICATION PACKAGES` に読み取りが許可されているので、`Read=` なら支障がありません。

AppContainer の中で動いていることは、出力をリダイレクトして起動し、次の行で確かめられます。

```
[ChronosAC] Child token   : TokenIsAppContainer=1
[ChronosAC] Child token   : AppContainerSid=S-1-15-2-...
[ChronosAC] Child token   : IntegrityLevel=0x1000 (Low)
```

## 設定（ChronosAC.ini）

ini は UTF-8 で保存してください（BOM はあってもなくてもよい）。日本語のパスもそのまま書けます。
UTF-16 LE（BOM 付き）と Shift_JIS（システムの ANSI コードページ）の ini も読めます。
文字コードは自動で判別します。判別の結果は、`/ac:info` などの出力の `Encoding` の行で確かめられます。
Shift_JIS の内容がたまたま UTF-8 としても正しい場合は誤って判別されるので、新しく作る ini には UTF-8 を使ってください。

製品版で使えるのは、`[Launcher]` の `Capabilities` だけです。ini が無い場合は `internetClient` になります。そのほかは、次の値に固定です。

* コンテナーの名前は `Chronos.AppContainer`、起動するのは同じフォルダーの `ChronosN.exe`
* ファイルマネージャーは、同じフォルダーに `ChFiler.exe` があれば使う
* 中から読めるようにするのは、`ChronosN.exe` のフォルダーだけ。すでに読める場合（`C:\Program Files` など）は、許可を変えない

次の表の `Capabilities` 以外と、`[Access]` は、開発用だけの設定です。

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

以前の既定値は `Chronos.AppContainer.Sample` でした。そのプロファイル（`%LOCALAPPDATA%\Packages\chronos.appcontainer.sample`）が残っている場合は、`ContainerName=Chronos.AppContainer.Sample` と、当時と同じ `[Access]` を書いた ini を用意し、Chronos を終了してから、開発用のランチャーで `Chronos.exe /ac:config=<その ini> /ac:reset` を実行すると、プロファイルと付けた許可を消せます。

## Chronos の設定ファイルとダウンロード先

AppContainer の中では `%LOCALAPPDATA%` が振り替えられます。
そのため、何もしないと Chronos は `%LOCALAPPDATA%\Packages\<ContainerName を小文字にした名前>\AC\Chronos\Chronos.conf` を使い、AppContainer の外の Chronos の設定（`%LOCALAPPDATA%\Chronos\Chronos.conf`）を読みません。
製品版では、管理者が配る設定を、`ChronosN.exe` と同じフォルダーの `ChronosDefault.conf` に書きます。開発用では、次の方法も使えます。

**方法 A：AppContainer の外の設定ファイルを読ませる（`ChronosConfig=`、開発用だけ）**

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
`NativeDownloadPath=` には、次のどちらかのフォルダーを書いてください。環境変数は使えないので、実際のパスを書きます。

* `[Access]` で `Modify=` を付けた、外のフォルダー（開発用だけ）。
* AppContainer のプロファイルの中のフォルダー。例：`C:\Users\<ユーザー名>\AppData\Local\Packages\chronos.appcontainer\AC\Download`。AppContainer 専用の場所なので、`[Access]` の指定は要りません（2026-12-25 に確認）。ただし、`/ac:reset` でプロファイルを消すと、ダウンロードしたファイルも消えます。外のアプリからは読めます。

方法 A で外の設定ファイルを読ませる場合も、そのファイルに `NativeDownloadPath=` が無ければ同じエラーになります。

## ファイルマネージャー（ChFiler）

SystemGuard 版では、ファイルマネージャーを AppContainer の外で動かします。中の Chronos は名前付きパイプでランチャーに依頼し、ランチャーが ChFiler.exe を起動します。

使うには、`Chronos.exe`、`ChronosN.exe`、`ChFiler.exe` を同じフォルダーに置きます。AppContainer の中の Chronos は、`ChFiler.exe` か `SpC.exe` が同じフォルダーにあれば、SystemGuard 版として動きます。開発用で、`FileManager=` を使って `ChFiler.exe` を別の場所に置く場合は、目印として `SpC.exe` を置いてください（実行はされません）。

ダウンロードとアップロードに使うフォルダー（ルート）は、AppContainer のプロファイルの中の `AC\Files` に固定です。

* 自動で作られ、`[Access]` の指定は要りません。設定ファイルの `RootPath=` は使いません。
* `/ac:reset` でプロファイルを消すと、中のファイルも消えます。必要なファイルは先に転送してください。
* 転送先（`TransferPath=`）と受け入れ元（`UploadPath=`）は、`ChronosDefault.conf` か、`ChronosConfig=` で指定したファイルに書きます。Chronos の設定画面で変えた値は、ファイルマネージャーには反映されません。

ChFiler.exe が同じフォルダーにあれば、有効になります。開発用では、ini の `FileManager=` で別の場所を指定でき、空にすると無効になります。

* 有効な間、ランチャーは Chronos が終了するまで残り、依頼を待ちます。標準出力をパイプで受けている場合も、それまで終わりません。
* 画像と PDF は、中の Chronos のタブで開きます。それ以外のファイルは、転送してから開きます。
* 保存後の自動転送は、確認の画面を出します。確認なしで転送するには、Chronos の設定ファイルに `EnableAutoTransfer=1` を書きます。
* アップロードの自動同期は、`ChronosDefault.conf` か `ChronosConfig=` のファイルに `EnableUploadSync=1` を書くと動きます。Chronos が動いている間、画面を出さない ChFiler.exe が、受け入れ元から `AC\Files\Upload` へコピーします。受け入れ元に置いたファイルはすべて中に入るので、専用のフォルダーを指定してください。
  * 間隔は `UploadSyncInterval=`（ミリ秒）です。`EnableUploadSyncMirror=1` にすると、受け入れ元に無いファイルを `Upload` から消します。
  * 設定の変更は、Chronos を起動し直すと反映されます。
  * 結果と失敗は、`%LOCALAPPDATA%\Chronos\FileManager\` の下の `UploadSync.log` に残ります。

設計は `SourceFiles\ChFiler\APPCONTAINER.md` を参照してください。

## 開発環境で試す手順

1. `Sazabi.sln` を構成 `D64_CSG`（またはリリース版なら `R64_CSG`）、プラットフォーム `Win32` でビルドする。`ChronosN.exe` は `D32\`（`R32\`）に、ランチャーは `AppContainerLauncher\bin\Win32\Debug\`（`Release\`）に出力される。
2. `Chronos.exe` と `ChronosAC.ini` を `D32\`（`R32\`）にコピーする。
3. 必要に応じて `ChronosAC.ini` を書き換える。`Capabilities` 以外を変える場合は、`Debug\` のランチャーを使う。ダウンロードを試す場合は、`Modify=` で保存先のフォルダーを許可し、設定ファイルの `NativeDownloadPath=` にそのフォルダーを書く。
4. `Chronos.exe` または `ChronosN.exe` を起動する。
5. 終わったら、Chronos を終了してから `Chronos.exe /ac:reset` を実行する。付けたアクセス許可が取り消され、AppContainer プロファイル（`%LOCALAPPDATA%\Packages\<ContainerName>`）と `...\AC` 以下のデータが削除される。

## できること・できないこと

2026-12-21 時点で分かっていることのまとめです。括弧内は [TESTING.md](TESTING.md) の ID です。細かい経緯は、後ろの「現在の制限」と「確認できたこと」を参照してください。

### できる（確認済み）

| 機能 | 補足 |
|---|---|
| 起動とページの表示（A-1） | ブラウザー本体と GPU、レンダラー、ユーティリティの子プロセスが、すべて AppContainer の中（整合性レベル Low）で動く |
| `ChronosN.exe` の直接起動（G-9） | 同じフォルダーの `Chronos.exe` を経由して、AppContainer の中で起動し直す |
| インターネットへの接続（C-1） | `internetClient` が必要 |
| 設定の読み込みと保存（A-3） | AppContainer の中の `...\AC\Chronos\Chronos.conf` を使う |
| ドメインフィルター（B-2）、トレースログ（B-5）、コンソールログ（B-6） | |
| リダイレクトのスクリプトの編集（B-7） | 設定画面のスクリプトエディターで、`RedirectFilterScript.conf` を表示、保存できる |
| ポップアップフィルター、カスタムスクリプト（B-3） | |
| ウィンドウとタブの復元（B-4） | 異常終了（プロセスの強制終了）の後も復元できる |
| クリップボード（D-5） | 文字列と画像の、Chronos からのコピーと、Chronos への貼り付けができる。外のアプリ（Chrome）でコピーしたものも貼り付けられる。ドラッグ＆ドロップは止まる（「隔離（意図して止めているもの）」を参照） |
| リダイレクトの判定（B-3） | 対象の URL を判定して DBLC.exe を呼び出すところまでは動く。その先の既定のブラウザーの起動はできない（「できない」の表の D-1 を参照） |
| ダウンロード（A-6） | `NativeDownloadPath=` に、`Modify=` で許可したフォルダーか、AppContainer のプロファイルの中のフォルダー（許可は不要）を指定した場合 |
| 日本語入力（D-6）、フォント（D-7） | 通常環境と同じように使える |
| 音声と動画の再生、GPU 描画（D-8） | コーデック（H.264、AAC）入りの CEF で、YouTube の動画を再生できる。標準配布版の CEF には H.264 と AAC が入っていないので、YouTube では「お使いのブラウザーはサポートされていません」になる（AppContainer の影響ではない） |
| アップロード（A-8） | ファイルを開くダイアログで、`[Access]` で許可したフォルダーのファイルを送れる。ドラッグ＆ドロップでのアップロードは、Chronos 自体が対応していない |
| PDF への保存（D-4） | PDF に保存できる。印刷そのものはできない（「できない」の表を参照） |
| 二重起動（E-1） | 既存のウィンドウに URL が渡る |
| AppContainer の中と外の Chronos の同時起動（E-2） | 互いに干渉せずに動く |
| Chronos 自身による再起動（E-3） | 新しいプロセスも AppContainer の中で動く |
| 終了（E-4） | プロセスは残らない |

### 条件付きでできる

| 機能 | 条件 | 状態 |
|---|---|---|
| 外の設定ファイルを読む（G-1） | ini の `ChronosConfig=`。読めるのは `Chronos.conf` だけで、中で変えた内容は書き戻されない | 確認済み |
| フォルダーの読み書き | `[Access]` の `Read=`（読み取りと実行）、`Modify=`（書き込みも）で許可した場所だけ | 確認済み |
| イントラネットへの接続（C-2） | `privateNetworkClientServer`。PC のネットワークの種類が「プライベート」（またはドメイン）である必要がある | 確認済み（「プライベート」の LAN。ドメインは未確認） |
| ローカルホストへの接続（C-4） | 管理者が AppContainer の SID をループバックの例外に登録する（ini では指定できない）。中から外への接続だけ | 確認済み |
| プロキシ（C-5） | 手動設定、PAC、認証付きプロキシのどれも使える。プロキシがローカルホストにある場合は、ループバックの例外の登録（C-4）が必要 | 確認済み（同じ PC の Squid。別のホストのプロキシは未確認） |
| 統合 Windows 認証（C-6） | `enterpriseAuthentication`。付けないと、認証の入力画面が出る | 確認済み（ドメイン環境の Kerberos は未確認） |
| 社内 CA の証明書を使うサイト（C-8） | 不要。Windows の「信頼されたルート証明機関」に CA を登録しておく（ローカル コンピューター、現在のユーザーのどちらでもよい） | 確認済み |
| クライアント証明書（C-7） | `sharedUserCertificates` を付け、かつ秘密鍵が TPM（Microsoft Platform Crypto Provider）にある証明書だけ。付けないと、ユーザーの証明書ストアが空に見える。付けても、ソフトウェアの鍵（.p12/.pfx を普通に取り込んだもの。CryptoAPI のプロバイダーと Microsoft Software Key Storage Provider）は、中では鍵をコンテナーのプロファイル（`AC\Microsoft\Crypto\...`）で探すため見つからず、使えない。鍵のフォルダーに `Read=` を足しても変わらない（「技術メモ：クライアント証明書と TPM」を参照） | 調査用 exe で確認。Chronos でのサイトへの接続は未確認。パッケージの ID を付ければ、ソフトウェアの鍵も Chronos で使えた（「検討メモ：MSIX パッケージにする場合」を参照） |

### できない

| 機能 | 理由 | 対応の方向 |
|---|---|---|
| ローカルホストへの接続（既定、C-3） | AppContainer のループバックの分離。`privateNetworkClientServer` を付けても届かない | ループバックの例外を登録する（上の表） |
| `NativeDownloadPath=` が無いときのダウンロード（A-7） | 既定の Downloads フォルダーの取得がアクセス拒否になる | ダウンロード先の決め方を変える（今後の対応） |
| 既定のブラウザーへのリダイレクト（D-1）、URL を `ShellExecute` で開く | 起動したブラウザーも AppContainer に入り、ページを開けない。`ShellExecute` は関連付けが見つからない | 外で動くブローカー（今後の対応） |
| ダウンロード完了画面の「開く」「フォルダーを開く」（D-2） | 押しても何も起きず、失敗したことも分からない。仮に開けても、開いたアプリは AppContainer に入る | 外で動くファイルマネージャーに任せる（今後の対応） |
| カメラ（D-9） | `Capabilities=webcam` を付けても、カメラを開く段階でアクセス拒否（`0x80070005`）になる。パッケージの ID を持たない AppContainer には、Windows がカメラを許可しないためと考えられる。マイクも同じ仕組みだが未確認 | パッケージの ID を付ける（Chronos で、カメラとマイクを使えることを確認済み）か、外でカメラを扱う |
| 印刷（D-4） | 印刷のプレビューが表示されず、印刷もできない。AppContainer の中では、プリンターの一覧は取れるが、印刷に使うデバイスコンテキスト（`CreateDC`）がすべてのプリンターで作れない。ドライバーのフォルダーと `HKCU\Printers` は AppContainer から読める ACL なので、ファイルの許可では解決しない。`privateNetworkClientServer`、`enterpriseAuthentication` を足しても変わらなかった | 外で動くブローカーに印刷を依頼する、または PDF に保存して外で印刷する（PDF への保存は AppContainer の中でもできることを確認済み）。64 ビットの調査用 exe では、4 台中 2 台で `CreateDC` が成功した（2026-12-24）。32 ビットであることも関係しているが、理由は未調査 |
| ファイルサーバー（UNC パス、D-11） | 同じ PC の共有で試したところ、一覧、読み取り、書き込みのすべてが error 65（ネットワーク アクセスの拒否）になった。ケイパビリティ（`privateNetworkClientServer`、`enterpriseAuthentication`）や、`Modify=` での共有への許可では変わらなかった。ループバックの除外を付けても、ネットワーク ドライブ（`net use`）に割り当てても同じだった。同じフォルダーをローカルのパスで開くと、`Modify=` を足せば読み書きできた | **現時点では、ファイルサーバーは使えないものとして扱う**（ネットワーク ドライブも同じ）。必要な場合は、外で動くブローカーにファイルの受け渡しを依頼する。ドメインのネットワークにある別のファイルサーバーで使えると分かったら、この扱いを改める |
| LPAC（`LessPrivileged=1`、G-8） | 起動直後に `0xC0000135`（DLL が見つからない）で終了する | 使わないなら対象外 |
| Chromium のサンドボックスとの併用 | AppContainer の中ではサンドボックスの初期化で落ちる。そのため `no_sandbox` のまま使う | — |
| 新しいプロファイルでの初回起動時の `Chronos.conf` の作成（A-5） | 保存先のフォルダーが無い。2 回目の起動で作られる | `InitFunc_Settings` の修正（今後の対応） |

### 通常版、AppContainer 単体、MSIX の比較（2026-12-24）

通常版でできることを基準に、違いが出るものだけを挙げる。「AppContainer 単体」は今のランチャー方式、「MSIX」はスパース パッケージなどでパッケージの ID を付けた AppContainer（「検討メモ：MSIX パッケージにする場合」を参照）。「見込み」と「未確認」は、まだ試していないもの。

MSIX にすると、できるようになること：

| 機能 | AppContainer 単体 | MSIX |
|---|---|---|
| クライアント証明書（ソフトウェアの鍵、C-7） | ❌ TPM の鍵だけ | ✅ |
| カメラ（D-9） | ❌ | ✅ |
| マイク（D-9） | 未確認 | ✅ |

MSIX にしても、できないこと：

| 機能 | AppContainer 単体 | MSIX | 代わりの方法 |
|---|---|---|---|
| 印刷（D-4） | ❌ | ❌ 原因の `CreateDC` の失敗が変わらない | PDF に保存して外で印刷する（単体で確認済み） |
| ファイルサーバー（UNC パス、D-11） | ❌ | ❌ 同じ PC の共有で確認 | ブローカーなどで受け渡す |
| 既定のブラウザーへのリダイレクト（D-1） | ❌ | 未確認 | ブローカー |
| ダウンロード完了画面の「開く」「フォルダーを開く」（D-2） | ❌ | 未確認 | ファイルマネージャーに任せる |
| 外のアプリからのドラッグ＆ドロップ（D-5） | ❌（この方が望ましい） | 未確認（変わらない見込み） | コピーと貼り付け |
| 既定の Downloads フォルダーへの保存（A-7） | ❌ | 未確認（変わらない見込み） | `NativeDownloadPath=` と許可を設定する |

設定すれば、できること：

| 機能 | AppContainer 単体 | MSIX |
|---|---|---|
| 外のフォルダーの読み書き | ini の `[Access]` | パッケージの SID に許可を付ける（ランチャーなどが必要） |
| イントラネット（C-2）、統合 Windows 認証（C-6） | ini の `Capabilities=` | マニフェストに書く（動作は未確認） |
| ローカルホストへの接続（C-4） | 管理者がループバックの例外に登録する | 同じ見込み（SID が違うので登録し直す） |
| 外の設定ファイル（G-1） | ini の `ChronosConfig=` | 起動時の引数で渡す（仕組みは未作成） |

MSIX にすると、不便になること：

| 項目 | AppContainer 単体 | MSIX |
|---|---|---|
| ケイパビリティの変更 | ini を書き換える | マニフェストを変え、署名し直して配る |
| 配布 | ファイルを置く | 署名と、PC へのパッケージの登録が必要 |
| 署名の証明書のサブジェクトの変更 | 影響なし | 別のアプリとして扱われ、設定などが引き継がれない |

この表に無い機能は、単体では「できる」の表のとおり確認済みだが、MSIX では TESTING.md の項目をひととおり確かめる必要がある。

### 隔離（意図して止めているもの）

分離の検査用プログラムを Chronos の中から起動して確かめた結果です（2026-12-17〜18）。

| 中からの操作 | 結果 |
|---|---|
| ユーザーのファイル、ほかのブラウザーの Cookie、外の Chronos の設定の読み取り | 拒否 |
| 許可していない場所への書き込み（ユーザーのフォルダー、デスクトップ、ダウンロード、スタートアップ、`ProgramData`、`C:\`、`C:\Users\Public`） | 拒否 |
| 自動起動の登録、HKCU / HKLM へのキーの作成 | 拒否 |
| ほかのプロセスを開く、ほかのウィンドウへのメッセージ、外の名前付きオブジェクト | 拒否 |
| 資格情報マネージャーの読み取り | 拒否 |
| `cmd.exe`、PowerShell の起動 | 起動はできるが、AppContainer の中で動き、上の制限を受ける |
| 外部プロトコル（`mailto:` など）のリンク | 何も起きない（D-3）。Chronos が CEF 128 以降、外部プロトコルを開かない作りのため（AppContainer に関係なく同じ） |
| クリップボードの読み書き、画面のキャプチャ、キーボードのフック | **止めない**（AppContainer の制限の対象外） |

外からの操作で、止まるものもあります。

| 外からの操作 | 結果 |
|---|---|
| 外のアプリから Chronos へのドラッグ＆ドロップ（文字列、画像） | 止まる（D-5、2026-12-21）。中の Chronos は整合性レベル Low で動き、外のアプリ（Medium）からのドラッグ＆ドロップが届かない。通常版ではできる。ThinApp 版相当の動きとして、このままにする。外の内容を入れるときは、コピーと貼り付けを使う |

## 現在の制限

### 動作の制限

* AppContainer の外の Chronos とは、キャッシュと Cookie を共有しない。設定は、`ChronosConfig=` を使えば外のファイルを読めるが、中で変えた内容は外に書き戻されない。
* `privateNetworkClientServer` を付けなければイントラネットへの接続は遮断されるが（F-6）、イントラネットかどうかは Windows が判断する。プライベート IP アドレスでも、インターネット側と判断された接続先には `internetClient` だけで接続できる（Hyper-V の Default Switch の仮想マシンで確認）。確実に遮断する必要がある場合は、配布先のネットワークで確かめるか、ファイアウォールなどでも制限する。
* ローカルホスト（`127.0.0.1`）には接続できない（AppContainer のループバックの分離による）。`privateNetworkClientServer` を付けても接続できない。
  * AppContainer の SID をループバックの例外に登録すると、**中からローカルホストへの接続**ができるようになる。登録には管理者権限が必要なので、`ChronosAC.ini` では指定できない。インストール時などに、管理者が一度だけ登録する。
  * SID は `ContainerName` から決まる。ランチャーの `/ac:info` で確かめられる（「Container SID」の行）。

    ```powershell
    & .\Chronos.exe /ac:info | Out-Host
    ```

  * 管理者の PowerShell で、表示された SID を登録する。

    ```powershell
    CheckNetIsolation LoopbackExempt -a -p=<Container SID>
    ```

  * 登録は `/ac:reset` では消えない。不要になったら、管理者で `CheckNetIsolation LoopbackExempt -d -p=<Container SID>` を実行して消す。`ContainerName` を変えると SID も変わるので、登録し直す。
  * 許可されるのは、中から外のローカルホストへの接続だけ。AppContainer の中で待ち受けて外からの接続を受けることはできない（デバッグ用の `LoopbackExempt -is` が必要で、実行している間しか効かない）。
  * 登録すると、PC で動いているローカルのサービス（開発用のサーバー、管理用の Web 画面など）に、AppContainer の中から届くようになる。乗っ取られた Chronos からの攻撃の経路にもなるので、必要な場合に限って登録する。
* 既定のブラウザーへのリダイレクト（DBLC.exe）は動かない。
* ダウンロードしたファイルを、ほかのアプリで開くことはできない（開いたアプリも AppContainer に入るため）。
* `NativeDownloadPath=` を設定しないと、ダウンロードできない。
* 保存ダイアログを開くと、デスクトップにアクセスできないというメッセージが一度出る。閉じればそのまま保存できる。
* 新しいプロファイルでの初回起動では、`Chronos.conf` が作られない（方法 B を参照）。

### 製品として使うための制限

* ランチャーは Chronos を起動するとすぐに終了する（`/ac:wait` を付けた場合と、ファイルマネージャーが有効な場合を除く）。ファイルマネージャー以外のブローカー、プロセスの監視、終了時のプロファイルの削除は、まだ無い。
* AppContainer のプロファイルは、起動のたびに作り直さない。前回のキャッシュや Cookie が残る。
* `ChronosAC.ini` と `/ac:config=` は、ユーザーが書き換えたり指定したりできる。分離の設定を管理者が強制する仕組みは、まだ無い。
* アクセス許可は、起動のたびにユーザーの権限で付けている。ユーザーが変更できないフォルダー（`C:\Program Files` など）には付けられない。付けられず、すでに許可されてもいない場合は、起動時に警告する。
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
| カメラ（`webcam`、2026-12-21） | × | Media Foundation でカメラを開く調査用 exe をランチャーから起動した。カメラの一覧は取れたが、開く段階で `0x80070005` になった。`webcam` の有無で結果は変わらず、AppContainer の外では 1 フレーム読めた。カメラのサービス（Frame Server）のログには、外で起動したときの記録しか残らなかった。 |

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

設定画面からの保存、ウィンドウの復元、コンソールログ、スクリプトエディターは、UI からの操作が必要なため、ここでは確かめていない。その後、すべて手動で確認した（設定画面からの保存は B-1、ウィンドウの復元は B-4、コンソールログは B-6、スクリプトエディターは B-7）。

`CChronosStdioFile` への置き換えについては、その後、日本語を含むパスと内容（B-8）、読み取り専用のファイルとほかのプロセスが開いているファイル（B-9）でも、変更前と同じ動作になることを確認した（2026-12-21）。

「AppContainer の中で使えない既知フォルダー」は Downloads のほかに Documents と Desktop もあり、いずれもアクセス拒否（`0x80070005`）になる。
`%TEMP%` は `...\AC\Temp` に振り替えられる。

ネットワークの検証は、ケイパビリティの組み合わせを変えて、デバッグ版の Chronos で URL を開いて行った。
クリップボードと外部プロセスの起動は、同じ API を呼ぶ小さな調査用 exe を AppContainer の中で動かして確かめた。

### 技術メモ：クライアント証明書と TPM（2026-12-21）

AppContainer の中では、ユーザーのフォルダーがコンテナーのプロファイルに振り替えられる。ソフトウェアの鍵は本来 `%APPDATA%\Microsoft\Crypto\RSA\<ユーザーの SID>` などのファイルにあるが、中ではコンテナーのプロファイルの `AC\Microsoft\Crypto\RSA\<ユーザーの SID>` で探すため見つからない（C-7）。TPM の鍵は、この影響を受けずに使えた。TPM の鍵が使える理由は確かめていない。

「Microsoft Platform Crypto Provider」は、秘密鍵を TPM（PC に載っているセキュリティ用のチップ。Windows 11 では必須）で守るための Windows の鍵の保存先。

| | 普通の取り込み（ソフトウェアの鍵） | TPM に取り込む |
|---|---|---|
| 秘密鍵の置き場所 | ユーザーのフォルダーのファイル。Windows のユーザーの鍵で暗号化されている | TPM の鍵で暗号化した形で保存される。復号して使えるのは、その PC の TPM の中だけ |
| 署名などの計算 | PC のメモリーの上で行う | TPM の中で行う。秘密鍵そのものは TPM の外に出てこない |
| 書き出し（.pfx への書き出し） | 取り込むときに「エクスポート可能」にしていれば、書き出せる | 書き出せない。管理者でも取り出せない |

.p12 を TPM に取り込むには、`certutil -csp "Microsoft Platform Crypto Provider" -importpfx <ファイル>` を使う（AppContainer 版での動作は未確認）。

TPM に取り込んだ場合に困ること：

| 場面 | 影響 |
|---|---|
| PC の買い替え、故障、マザーボードの交換 | 鍵は移せない。新しい PC で、元の .p12 から取り込み直すか、証明書を発行し直す |
| TPM のクリア（BIOS の設定、OS の再インストールなど） | 鍵が使えなくなる |
| バックアップ | その PC からは取れない。元の .p12 を別に保管しておく必要がある |
| VDI（Azure Virtual Desktop など） | 仮想 TPM はその仮想マシンに結び付く。プールされたマルチセッションの環境ではユーザーが入るホストが毎回変わるので、FSLogix などでプロファイルを持ち回っても、別のホストでは鍵が使えない。事実上、ユーザーごとに決まった仮想マシンを使う環境でしか運用できない |

良い点：

* 秘密鍵を盗まれにくい。マルウェアがユーザーの権限で動いても、鍵のファイルをコピーして別の PC で使うことはできない（AppContainer の外でも同じ）。
* 会社で配布されるデバイスの証明書（Intune や Active Directory の証明書サービスで配るものなど）は、TPM に入れて配る設定がよく使われる。こうした証明書なら、利用者が何もしなくても使える見込みがある。

まとめ：利用者が .p12 を配って各自が取り込む運用では、TPM への取り込みは回避策の 1 つとして案内するに留める。鍵がその PC から動かせないことと、VDI のプール環境では使えないことを、あわせて説明する。

### 検討メモ：MSIX パッケージにする場合（2026-12-21）

今のランチャーの方式では、Chronos は「パッケージの ID」を持たない AppContainer で動く。MSIX にすると、ID を持つ AppContainer アプリになる。調査用の exe に ID を付けて試した（2026-12-24、「調査用 exe での結果」を参照）。Chronos 本体でも、起動とクライアント証明書を確かめた（「Chronos 本体での結果」を参照）。

#### 直ること、直らないこと

| 問題 | パッケージにすると | 根拠 |
|---|---|---|
| カメラとマイク（D-9） | 直る（Chronos で確認） | カメラを開いて、映像を 1 フレーム読めた。カメラの許可はパッケージのファミリー名ごとに管理される |
| クライアント証明書（C-7） | 直る（調査用 exe と Chronos で確認） | ソフトウェアの鍵（CryptoAPI と CNG）で署名できた。`sharedUserCertificates` は引き続き必要 |
| 印刷（D-4） | 変わらない（調査用 exe で確認） | `CreateDC` の結果は、ID の有無では変わらず、32 ビットか 64 ビットかで変わった |
| ファイルサーバー（D-11） | 変わらない（同じ PC の共有で確認） | ID を付けても error 65 のまま。別のホストの共有では未確認 |
| 既定のブラウザーで開く、他のアプリでファイルを開く | 変わる可能性がある | パッケージのアプリは、OS の仕組み（プロトコルの起動など）で外のアプリを起動できる場合がある |

#### 調査用 exe での結果（2026-12-24）

同じ exe を、AppContainer の外、今の方式（ID なし）、パッケージの ID 付きで動かして比べた。ID 付きは、AppContainer で動くアプリとしてマニフェストに書き（`uap10:TrustLevel="appContainer"`、`uap10:RuntimeBehavior="packagedClassicApp"`）、開発者モードで `Add-AppxPackage -Register` を使って登録した（スパース パッケージではなく、exe をパッケージのフォルダーに置く形）。どちらの AppContainer にも、`sharedUserCertificates`、`webcam`、`privateNetworkClientServer`、`enterpriseAuthentication` を付けた。

| 項目 | 外 | ID なし | ID 付き |
|---|---|---|---|
| ソフトウェアの鍵（確認画面を許す呼び出し） | 未測定 | 見つからない（`0x80070002`、CNG だけ測定） | **使える**（CryptoAPI と CNG のテスト用の証明書で署名できた） |
| ソフトウェアの鍵（`CRYPT_ACQUIRE_SILENT_FLAG` を付けた呼び出し） | 使える | 見つからない（`0x80070002`） | 使えない（`0x80090022`） |
| TPM の鍵 | 使える | 使える | 使える |
| カメラ | 使える | アクセス拒否（`0x80070005`） | **使える** |
| 印刷の `CreateDC`（プリンター 4 台） | 64 ビット：4 台（32 ビットは未測定） | 64 ビット：2 台、32 ビット：0 台 | 64 ビット：2 台、32 ビット：0 台 |
| UNC パス（同じ PC の共有） | 使える | error 65 | error 65 |

* ID を付けても、`sharedUserCertificates` を外すと、ユーザーの証明書ストアにテスト用の証明書が見えなかった。
* Chromium は、クライアント証明書の鍵を `CRYPT_ACQUIRE_PREFER_NCRYPT_KEY_FLAG` だけで開く（`net/ssl/ssl_platform_key_win.cc`、main ブランチで確認）。`CRYPT_ACQUIRE_SILENT_FLAG` は付けない。

#### Chronos 本体での結果（2026-12-24）

`R32` の Chronos（CEF 156.0.35）のコピーに、調査用 exe と同じマニフェストを付けて登録し、`ChronosN.exe` を直接起動した（ランチャーは使わない）。

* 起動でき、インターネットのページを表示できた。`ChronosN.exe` のプロセスはすべて AppContainer の中で動き、パッケージの ID も付いていた。
* `https://sx509.w0.dk/` で証明書の選択画面が出た。ソフトウェアの鍵（CNG）のテスト用の証明書を選ぶと、サイトに証明書の情報が表示された。
* テスト用のパッケージ（「テスト用のパッケージの作り方」を参照）で、Web ページからカメラとマイクの両方を使えた。Chronos の設定 `EnableMediaAccessPermission` が既定の `0`（禁止）のままだと、Windows の許可に関係なく使えない。`1`（確認画面を出す）に変えて確認した。
* ほかの機能は、ID 付きの Chronos ではまだ確かめていない。

#### パッケージにする方法

| 方法 | 内容 | 向き不向き |
|---|---|---|
| スパース パッケージ（外部の場所を持つパッケージ） | 今のインストールのまま、ID だけを付ける。exe は今の場所に置いたまま、小さなパッケージを登録する | 今の配布の方法を大きく変えずに試せる。試すならこれが一番手軽 |
| 完全な MSIX | Chronos 全体を MSIX にする | 配布が MSIX になる（Intune や App Installer）。MSIX のファイル システムの仮想化で書き込み先が振り替えられるので、Chronos の設定ファイルの場所などに影響する |
| Win32 app isolation | Microsoft が Win32 アプリを AppContainer で隔離するために用意した仕組み（MSIX ベース）。ファイルへのアクセスは、ユーザーがファイルを選ぶ形で仲介される | 考え方は今の取り組みに一番近い。公開されたのはプレビューで、今の提供状況は確かめていない |

#### 変わること

* コンテナーの SID は、ランチャーが付ける名前ではなく、パッケージのファミリー名から決まる。`[Access]` で ACL を付ける仕組みは、その SID に向けて付け直す必要がある。
* 使うケイパビリティ（`webcam`、`sharedUserCertificates` など）は、パッケージのマニフェストに書く。

#### 署名

パッケージには、信頼される証明書での署名が必要。製品のインストーラーの署名に使っている、公的な認証局のコード署名の証明書をそのまま使える。

| 条件 | 内容 |
|---|---|
| 証明書の用途 | 「コード署名」が含まれていること |
| ダイジェスト | SHA256 |
| 信頼 | PC が信頼する認証局につながっていること。自己署名の証明書だと、利用者の PC に信頼させる設定（管理者権限）が要る |
| `Publisher` | マニフェストの `Identity` の `Publisher` を、証明書のサブジェクト（`CN=..., O=..., L=..., C=...`）と一字一句同じにする。MSIX だけの条件 |
| 鍵の場所 | 2023 年以降のコード署名の証明書は、鍵が USB トークンなどのハードウェアにある。`signtool` で署名できているなら、MSIX でも同じように署名できる |

EV か OV かは、MSIX のインストールには関係しない。スパース パッケージも同じ条件で署名する。テストでは、開発者モードを有効にすれば署名なしで登録して試せる。

**証明書のサブジェクトが ID になる点に注意する。** パッケージのファミリー名は `Publisher` から決まり、そこからコンテナーの SID が決まる。

* 将来、証明書のサブジェクトが変わると（会社名や所在地の表記の変更など）、別のアプリとして扱われる。プロファイルの中のデータ、`[Access]` で付けた許可、カメラの許可などが引き継がれない。同じサブジェクトで更新した証明書なら問題ない。
* 更新のパッケージも、同じサブジェクトの証明書で署名する必要がある。

#### 方針とスパース パッケージでの結果（2026-12-24）

クライアント証明書またはカメラを使えることが必要なため、パッケージの ID を付ける方向で進める。リリースするものは署名するので、パッケージの署名は問題にならない。

スパース パッケージ（`uap10:AllowExternalContent`）でも、Chronos を AppContainer で動かせた。開発者モードで `Add-AppxPackage -Register <マニフェスト> -ExternalLocation <Chronos のフォルダー>` を使い、署名なしで確認した。

| 確認したこと | 結果 |
|---|---|
| `TrustLevel="appContainer"` と `RuntimeBehavior="packagedClassicApp"` | 登録でき、Chronos のすべてのプロセスが ID 付きの AppContainer で動いた |
| `TrustLevel="appContainer"` と `RuntimeBehavior="win32App"` | 登録できない（`win32App` は `mediumIL` 専用） |
| クライアント証明書（ソフトウェアの鍵）での署名、カメラ | 使えた（調査用 exe） |

`ChronosN.exe` を直接開いた場合の動き：

| exe のサイド バイ サイド マニフェスト | パッケージが登録済み | パッケージが未登録 |
|---|---|---|
| `msix` 要素なし（今のまま） | **AppContainer の外で動く** | AppContainer の外で動く |
| `msix` 要素あり | 起動を拒否される（アクセス拒否） | AppContainer の外で動く |

* `msix` 要素を埋め込むと、直接開いて隔離なしで動くのを防げる。ただし、Chronos が自分の exe を子プロセスとして起動するのも拒否され、「GPU process isn't usable」で落ちる。
* 子プロセスを、`msix` 要素の無い別の exe にすると動いた（`--browser-subprocess-path` で確認。CEF の設定では `browser_subprocess_path`）。
* この形にする場合は、Chronos 自身による再起動（E-3）も、`ChronosN.exe` を直接起動する方法では拒否されるはずなので、パッケージのアプリとして起動する方法に変える必要がある（未確認）。子プロセス用の exe は、直接開いてもブラウザーとして動かない専用のものにする。

#### テスト用のパッケージの作り方

`PackageTest\PackageTest.ps1` で、ID を付けた Chronos を今のユーザーに登録できる。`R32` の Chronos を `bin\PackageTest` にコピーして使うので、元のフォルダーは変わらない。署名をしないため、Windows の「開発者モード」をオンにしておく必要がある。テスト専用で、配布には使わない。

```powershell
.\PackageTest\PackageTest.ps1 Register                          # 登録する（-Source で別のビルドを指定できる）
.\PackageTest\PackageTest.ps1 Start -Url https://example.com/   # 起動する。スタート メニューの「Chronos (Package Test)」でもよい
.\PackageTest\PackageTest.ps1 Status                            # 登録の状態、プロファイルの場所などを表示する
.\PackageTest\PackageTest.ps1 Unregister                        # 登録を解除し、コピーとプロファイルを削除する
```

* ランチャー（`Chronos.exe`）と `ChronosAC.ini` は使わない。ケイパビリティは `PackageTest\AppxManifest.xml` に書く。
* 外のフォルダーを使う場合は、登録するときに `-Read`、`-Modify` で指定する（ini の `Read=`、`Modify=` に当たる）。`Unregister` で許可も外れる。例：`Register -Modify C:\work\share`
* ビルドし直した場合や、マニフェスト、フォルダーの許可を変えた場合は、`Unregister` してから `Register` し直す。設定も初期化される。
* Chronos の設定は既定値から始まる。カメラとマイクを試す場合は、`Status` で表示されるプロファイルの `AC\Chronos\Chronos.conf` で `EnableMediaAccessPermission=1` にする（Chronos を終了してから変える）。
* 既存の AppContainer（`Chronos.AppContainer`）とは別のプロファイルになるので、互いの設定に影響しない。

#### 残っている確認

* TESTING.md のほかの項目が、ID 付きでも同じ結果になるか
* 終了後にプロセスが残らないか（E-4）。テスト用のパッケージで、ウィンドウの無い `ChronosN.exe`（スレッドは 1 つ）が 3 つ残っていたことがある（2026-12-24）。その後 2 回、起動して閉じたときは残らなかった。原因と再現の条件は未調査
* スパース パッケージを署名して、全ユーザー向けに登録できるか（`Add-AppxPackage -Stage` と `Add-AppxProvisionedPackage`）。`C:\Program Files` にインストールした Chronos で動くか
* `ChronosN.exe` に `msix` 要素を埋め込んだ場合の、子プロセス用の exe の分離と、再起動の方法
* 今のランチャーの機能（`[Access]` の許可など）を、パッケージのコンテナーに合わせられるか

## まだ確かめていないこと

* ドメインのネットワークでの、イントラネットへの接続と遮断。「プライベート」の LAN では確認済み（C-2、F-6）
* グループポリシーの「アプリのプライベート ネットワーク範囲」で、イントラネットの範囲を指定できるか
* 別のホストにあるプロキシ、ドメイン環境での統合 Windows 認証（Kerberos）
* 別のホストのファイルサーバー（UNC パス）への接続。同じ PC の共有では、ループバックの除外を付けてもアクセスできなかった（D-11）。検証した PC のネットワークは「パブリック」だったので、プライベートまたはドメインのネットワーク（`privateNetworkClientServer` が効く前提の環境）で試す必要がある
* AppContainer ごとのファイアウォール規則（`New-NetFirewallRule -Package`）で、接続先を絞れるか
* `C:\Program Files` 配下にインストールした場合に、`Read={TargetDir}` を外しても動くか（`ALL APPLICATION PACKAGES` に読み取りが許可されているため、不要になるはず）
* Azure Virtual Desktop などのマルチセッション環境、FSLogix などのプロファイル管理との組み合わせ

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
* **保存できない場所を選んだときの警告**：ファイルの保存ダイアログで、書き込みを許可していないフォルダー（`Read=` だけのフォルダーなど）を選ぶと、保存ボタンを押しても何も応答がない（F-3）。保存できないことと、保存できる場所が分かる警告を出す。
* **ダウンロード完了画面のボタン**：「開く」「フォルダーを開く」を押しても何も起きない（D-2）。将来、AppContainer の外で動くファイルマネージャーに任せる。それまでは今の動作のままとする（2026-12-22 に決定）。外で開くとファイルが隔離の外で実行されるので、開いてよい種類や場所を限る。
* **起動時の警告の切り替え**：設定に問題があるときの警告を画面に出すかどうかを、`ChronosAC.ini` で指定できるようにする。今は、問題が直るまで、一般ユーザーの画面にも起動のたびに警告が出る。画面に出さない場合も、ログには残す。起動できない場合のエラーは、設定に関係なく表示する。
* **プロファイルのリセット**：起動時と終了時に AppContainer のプロファイルを削除して作り直す（ThinApp 版の `RemoveSandboxOnStart` / `RemoveSandboxOnExit` に相当）。リセットすると、中で変えた設定（`AC\Chronos\Chronos.conf`）も消える。これを期待する動きとし、入れた時点で TESTING.md の A-4 と B-1 の期待する結果を見直す。
* **設定の保護**：分離の設定を管理者が守る場所（`C:\Program Files` の設定ファイルや `HKLM` のポリシー）から読み、ユーザーが `/ac:config=` で変えられないようにする。アクセス許可はインストーラーで付ける。
* **隔離なしの起動を塞ぐ**：リリース版では、Shift キーでの続行と、ファイル名による判定の抜け道を無くす。隔離なしで動かす必要がある場合は、管理者のポリシーで許可したときだけにする。
* **Chronos 自身による確認**：起動時に、自分の AppContainer の名前とケイパビリティが管理者のポリシーと合っているかを確かめる。
* **多重起動**：AppContainer の中の名前付きオブジェクトは外から見えないので、二重起動の判定と URL の受け渡しを見直す。
* **ダウンロード先**：Known Folder の Downloads に頼らずに決める（AppContainer から書き込めるフォルダーを既定にする、またはランチャーで許可したフォルダーを設定で渡す）。
* **初回起動の設定ファイル**：`InitFunc_Settings` で、保存の前に `%LOCALAPPDATA%\Chronos` を作る。
* ローカルホストやイントラネットで動く業務システムを開く必要がある場合は、ループバックの例外登録とケイパビリティの設計が要る。
