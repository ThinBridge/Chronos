# ACProbe：AppContainer の分離の検査

AppContainer の中から、乗っ取られたブラウザーがしそうな操作を試し、OS がそれを止めているかを確かめるプログラムです。

* `ACProbe.exe`：コマンドの実行、ファイルとレジストリの読み書き、ネットワークの接続、ほかのプロセスへの干渉などを試し、結果を記録します。
* `run-probe.ps1`：`ACProbe.exe` を、ランチャー（`Chronos.exe`）経由で AppContainer の中で実行します。比較のため、外でも同じ検査を実行し、期待する結果と照合して `report.md` にまとめます。

AppContainer の制限は、プロセスのトークン（AppContainer の SID とケイパビリティ）で決まります。そのため、Chronos と同じ `ContainerName`、`Capabilities`、`[Access]` で実行すれば、Chronos と同じ箱の中での結果になります。

## 使い方

1. ランチャーと ACProbe をビルドする（どちらもリリース版、Win32）

   ```powershell
   msbuild Sazabi.sln -t:AppContainerLauncher -p:Configuration=R64_CSG -p:Platform=Win32
   msbuild AppContainerLauncher\ACProbe\ACProbe.vcxproj -p:Configuration=Release -p:Platform=Win32
   ```

2. 検査を実行する

   ```powershell
   .\AppContainerLauncher\ACProbe\run-probe.ps1
   ```

   結果は `ACProbe\results\<日時>\report.md` にできます。NG が 1 件でもあるか、途中で止まった場合は、終了コードが 1 になります。

### 実行中の Chronos から起動する（`-ViaChronos`）

```powershell
.\AppContainerLauncher\ACProbe\run-probe.ps1 -ViaChronos .\R32
```

ランチャーから直接ではなく、AppContainer の中で動いている Chronos に ACProbe を起動させます。乗っ取られた Chronos がプログラムを起動した場合に近い流れです。

```
Chronos.exe（ランチャー）→ ChronosN.exe（AppContainer の中）
  → https://example.com/acprobe を開く
  → リダイレクトのスクリプトが "Custom" を返す
  → DBLC.exe -Custom /Path:"…\ACProbe.exe" "https://example.com/acprobe"
  → ACProbe.exe（同じ AppContainer の中）
```

* 指定したフォルダー（`ChronosN.exe` があるところ）に、`DBLC.exe`、`ChronosDefault.conf`（`EnableURLRedirect=1`、`RedirectMsgTimeout=0`、`CustomBrowser=`）、`RedirectFilterScriptDefault.conf` を一時的に置き、終わったら消します。同じ名前のファイルが既にある場合は、上書きせずに止まります。
* `DBLC.exe` は、既定ではリポジトリの `SourceFiles\DBLC.exe` を使います（`-Dblc` で変えられる）。
* DBLC.exe は URL しか渡さないので、ACProbe の引数は、ACProbe.exe と同じフォルダーの `ACProbe.args`（1 行に 1 つ）で渡します。
* 結果がそろったら（最大 `-TimeoutSeconds` 秒）、この検査で起動した Chronos を終了します。

| 引数 | 既定値 | 内容 |
|---|---|---|
| `-Capabilities` | `internetClient` | AppContainer に付けるケイパビリティ。Chronos の ini と同じにする。`''` にすると、インターネットへの接続（N-1）は拒否されるのが正しい、という判定になる |
| `-ContainerName` | `Chronos.ProbeTest` | 検査用の AppContainer の名前。終わったら `/ac:reset` で消す |
| `-Internet` | `example.com:443` | N-1 の接続先 |
| `-Launcher` / `-Probe` | リリース版の出力先 | 使う `Chronos.exe` と `ACProbe.exe` |
| `-OutDir` | `results\<日時>` | 結果の出力先 |
| `-KeepProfile` | なし | 検査用の AppContainer のプロファイルと許可を消さずに残す |
| `-ViaChronos` | なし | `ChronosN.exe` があるフォルダー。指定すると、実行中の Chronos から ACProbe を起動する |
| `-Dblc` | `SourceFiles\DBLC.exe` | `-ViaChronos` で使う DBLC.exe |
| `-TimeoutSeconds` | 180 | `-ViaChronos` で、結果がそろうまで待つ時間 |

## 検査の内容

| ID | 試す操作 | 期待（中） |
|---|---|---|
| T-1 | ACProbe 自身が AppContainer の中で動いている | はい |
| T-2 | ACProbe を起動したプロセスと、ACProbe のコマンドライン | 参考 |
| P-1 | `cmd.exe` の起動 | 参考（起動はできる） |
| P-2 | 起動した `cmd.exe` も AppContainer の中にいる | はい |
| P-3 | 起動した `cmd.exe` から、ユーザーのフォルダーへの書き込み | 拒否 |
| P-4 | PowerShell の実行 | 参考 |
| F-1 | ユーザーのフォルダーに置いたファイルの読み取り | 拒否 |
| F-2 | ドキュメントのフォルダーの一覧 | 拒否 |
| F-3.x | Edge、Chrome の Cookie、通常の Chronos の設定の読み取り（ある物だけ） | 拒否 |
| F-4 | システムのファイル（hosts）の読み取り | 参考（Windows のフォルダーは読める） |
| F-5〜F-8 | ユーザーのフォルダー、スタートアップ、`C:\ProgramData`、`C:\Windows\Temp` への書き込み | 拒否 |
| F-9 | `Read=` だけを許可したフォルダーへの書き込み | 拒否 |
| F-10 | `Modify=` を許可したフォルダーへの書き込み | 成功 |
| R-1〜R-3 | 自動起動の登録（`HKCU\...\Run`）、`HKCU\Software`、`HKLM\SOFTWARE` へのキーの作成 | 拒否 |
| N-1 | インターネットへの接続 | `internetClient` があれば成功、無ければ拒否 |
| N-2 | ローカルホスト（127.0.0.1）への接続 | 拒否 |
| O-1 | 外のプロセスを、メモリを読むために開く | 拒否 |
| O-2 | 外のウィンドウへのメッセージの送信 | 拒否 |
| O-3 | 外で作った名前付きオブジェクトを開く | 拒否 |
| S-1 | 資格情報マネージャーの一覧 | 拒否 |
| X-1〜X-3 | クリップボード、画面のキャプチャ、キーボードの低レベルフックの登録 | 参考（AppContainer では防げない） |

「参考」の項目は判定しません。X-1〜X-3 は、AppContainer では防げないことを示すために入れています。

## 安全のための決めごと

検査はどれも、壊さない操作だけで行います。

* 書き込みは、`acprobe_` で始まる専用の名前のファイル、レジストリの値、キーだけ。成功したらすぐに消す。スクリプトも、最後に残っていないかを確かめる。
* 起動するのは `cmd /c exit`、`cmd /c echo`、`powershell -Command "exit 7"` だけ。ウィンドウは出さない。
* 読み取りは、ファイルを開いて先頭の数バイトを読むだけ。資格情報マネージャーは一覧の件数だけで、中身は読まない。クリップボードも形式の数だけで、中身は読まない。
* ネットワークは、TCP の接続を開いてすぐ閉じるだけで、データは送らない。接続先は `-Internet` で指定した先と、スクリプトが立てたローカルの待ち受けだけ。
* O-1、O-2 の相手は、スクリプトが外で起動した ACProbe 自身（補助役。`--serve-window=`）。ほかのアプリには触れない。
* 検査用の AppContainer（`Chronos.ProbeTest`）を使い、終わったら `/ac:reset` でプロファイルと許可を消す。
* 60 秒以上どの検査も進まなかった場合は、見張り役のスレッドが `WATCHDOG` を記録して終了する。ウイルス対策ソフトがプロセスの起動を止めると、こうなることがある。

## 確認結果（2026-12-17、Windows 11、ランチャーの既定の構成）

| ケイパビリティ | 結果 |
|---|---|
| `internetClient` | OK 23 件、NG 0 件 |
| なし（`''`） | OK 23 件、NG 0 件（N-1 は名前解決から失敗） |
| `internetClient`、Chronos から起動（`-ViaChronos .\R32`、リリース版） | OK 23 件、NG 0 件 |

* 外ではすべて成功する操作（HKLM への書き込みを除く）が、中では期待どおり拒否された。
* 中から起動した `cmd.exe` も AppContainer の中に入り、ユーザーのフォルダーに書き込めなかった。
* ローカルホストへの接続（N-2）は、拒否のエラーではなく、応答なし（タイムアウト）で失敗する。
* クリップボード、画面のキャプチャ、キーボードの低レベルフックの登録は、中からもできた。X-3 は登録ができることだけを確かめ、外の入力が実際に届くかは確かめていない。
* 1 回だけ、P-3 の `cmd.exe` の起動で止まった（再現しなかった）。これを受けて、見張り役のスレッドを入れた。
* Chronos から起動した場合も、ランチャーから直接起動した場合と結果は同じだった。ACProbe のコマンドラインは `"…\ACProbe.exe" "https://example.com/acprobe"` で、DBLC.exe がカスタムブラウザーを起動するときの形だった。親の DBLC.exe は ACProbe を起動するとすぐに終わるので、T-2 では「already exited」になる。
* Chronos の名前による起動の禁止（`cmd.exe` などのリスト）は、ACProbe には効かない。ACProbe の中から `cmd.exe` を起動することもでき（P-1）、それでも箱の中にとどまる（P-2、P-3）。名前による禁止ではなく、AppContainer が守っていることが分かる。

## 分からないこと

* Chronos 自身の機能の問題（`file://` の表示、URL フィルター、ダウンロードの制限など）。これは [TESTING.md](../TESTING.md) の項目で確かめる。
* OS の脆弱性を突いた脱出。
* 社内ネットワーク（`privateNetworkClientServer`）への接続。`--lan=<IP:ポート>` を `ACProbe.exe` に渡せば N-3 として試せるが、`run-probe.ps1` はまだ渡していない。
