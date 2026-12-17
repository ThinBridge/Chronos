Chronosの開発の手引き
=====================

 * 開発には Visual Studio 2022が必要です。
   * `Desktop Development with C++ > C++ CMake tools for Windows` を選択
   * `Desktop Development with C++ > C++ MFC for latest ...` を選択
 * Windows SDK 10.0.26100.0の事前インストールが必要です。
   * Visual Studio Installerからインストール可能です。

## ビルド手順

 1. このレポジトリをローカルにクローンする。
 2. スタートメニューから開発者コマンドプロンプト（Developer Command Prompt for VS 2022）を開き`setup-cef.bat`を実行する。
    * この段階で以下のディレクトリが作成される。
      - `D32`: デバッグ版の実行ファイル一式（CEFから抽出＋Chronos固有のビルド済みバイナリが置かれる）
      - `R32`: リリース版の実行ファイル一式（CEFから抽出＋Chronos固有のビルド済みバイナリが置かれる）
      - `lib`: デバッグ版のコンパイルに必要なライブラリ（CEFから抽出）
      - `rlib`: リリース版のコンパイルに必要なライブラリ（CEFから抽出）
      - `include`: CEFのヘッダファイル（CEFから抽出）
 3. Visual Studio 2022でプロジェクト（Sazabi.sln）を開く。
 4. 構成を「R64_CSG」（リリース版）または「D64_CSG」（デバッグ版）から選択する。
 5. メニューから「Local Windows Debugger」を実行する。

## 実行ファイルの構成（CEFサンドボックス）

CEF 138以降、Windowsのサンドボックスは CEF 付属の `bootstrap.exe` が提供します。
`bootstrap.exe` は自身と同じ名前のDLL（`ChronosN.exe` なら `ChronosN.dll`）を読み込み、
ブラウザプロセスとすべてのサブプロセス（レンダラー、GPUなど）で `RunWinMain()` を呼び出します。
このため、ChronosはビルドするとD32/R32に以下のファイルを生成します。

 * `ChronosN.exe`: `bootstrap.exe` のコピー。ビルド後処理（`tools/setup-bootstrap-exe.ps1`）で
   Chronosのアイコン・バージョン情報・マニフェストに差し替えている。
 * `ChronosN.dll`: `subprocess/ChronosSubprocess.vcxproj`。サブプロセスを処理し、
   ブラウザプロセスでのみ `ChronosApp.dll` を読み込む。サンドボックス内ではuser32/gdi32などが
   使えないため、MFCに依存させないこと。
 * `ChronosApp.dll`: `Sazabi.vcxproj`。Chronos本体（MFCアプリケーション）。

`ChronosN.exe` を別名で配置する場合は、DLLも同じ名前で配置する必要があります
（例: `Chronos.exe` と `Chronos.dll`）。`ChronosApp.dll` は共通です。
また、配置先フォルダには「ALL RESTRICTED APPLICATION PACKAGES」（`S-1-15-2-2`）に
読み取りと実行の権限が必要です（`C:\Program Files` 配下は既定で付与されています）。

### JavaScript拡張関数（ChronosExt_*）

レンダラーはサンドボックス内で動作するため、ダイアログはブラウザプロセスで表示します。
このため `ChronosExt_DlgLogin` と `ChronosExt_DlgPWChange` は `Promise` を返します。
OKの場合は入力値のJSON文字列で、キャンセルの場合は `undefined` で解決されます。

```js
ChronosExt_DlgLogin(text, caption, ChronosExtParentWnd).then(function (json) {
  if (json) { var data = JSON.parse(json); }
});
```

## Chromiumのバージョンの更新手順

 1. `setup-cef.bat`に記載されている`CEFVER`を更新する。
    * https://cef-builds.spotifycdn.com/index.html#windows32 に掲載されている「Windows 32」且つ「minimal」のものを使用する。
 2. スタートメニューから開発者コマンドプロンプト（Developer Command Prompt for VS 2022）を開き`setup-cef.bat`を再実行する。
 3. Chronosのバージョンを上げる。
    * CEF（Chromium）のメジャーバージョンをChronosのバージョンの3桁目に反映する。
      たとえば、Chromium 96ベースのCEFであれば、Chronosのバージョンは x.x.96.x となる。
    * Visual Studio 2022でプロジェクト（Sazabi.sln）を開き、リソースビューの「Sazabi」から
      「Sazabi.rc」→「Version」→「VS_VERSION_INFO」と「VS_VERSION_INFO[英語]」のそれぞれについて
      「FILEVERSION」と「PRODUCTVERSION」の箇所を変更して保存する。
      （それ以外の箇所は自動的に追従するため、特に変更の必要はない。）
 4. Visual Studio上でChronosをビルドする。

## Chromiumのバージョンを確認する方法

 1. Chronosを起動し、ツールバーからヘルプ > システム情報を選択する。
 2. ダイアログの「CEF Version Information」を選択する。
 3. CEFの欄のバージョンを確認する。
