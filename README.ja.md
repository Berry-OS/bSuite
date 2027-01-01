# bSuite

## インストール

Linux（x86_64、glibc 2.28 以降）と macOS 11 以降では、次の1行でインストールできます。

```sh
curl -fsSL https://raw.githubusercontent.com/Berry-OS/bSuite/master/install.sh | bash
```

最新の[リリース](https://github.com/Berry-OS/bSuite/releases)を自分のアカウントに入れます。コマンド（`bword` など）は `~/.local/bin`、macOS のアプリは `~/Applications` に置き、Linux ではメニューにも登録します。更新も同じコマンドです。

```sh
curl -fsSL https://raw.githubusercontent.com/Berry-OS/bSuite/master/install.sh | sudo bash                    # 全ユーザー用（/usr/local、/Applications）
curl -fsSL https://raw.githubusercontent.com/Berry-OS/bSuite/master/install.sh | bash -s -- --uninstall       # 削除
```

Windows では、リリースページの zip をダウンロードして展開してください。

## Linux 版

`make -j8 bsuite` で 10 アプリ共通の実行ファイルを作ります。GCC、GNU Make、binutils、pkg-config、GLFW 3 と OpenGL の開発ファイルが必要です。bPdf 用の CATS ヘッダーは `bPdf/thirdparty/cats/` に同梱しています。

```sh
./bsuite --list
./bsuite bWord
./bsuite bSheet --eval '6*7'
./bsuite bPdf list
make check-bsuite
```

アプリ名は大文字と小文字を区別しません。実行ファイルへのリンク名でもアプリを選べます。配布時は bDesign のフォントと辞書、Luna UI のフォントも必要です。

## Windows 版と macOS 版

Linux 上で全部まとめて作れます。成果物は `dist/` に置きます。

```sh
make dist                              # Linux + Windows + macOS + HTML
make dist-windows                      # 1種類だけ（dist-linux、dist-macos、dist-html も同様）
make dist JOBS=4                       # 並列数を抑える
./_make-release.sh --windows --macos   # 組み合わせて指定
```

| 成果物 | 内容 | Linux で必要なもの |
| --- | --- | --- |
| `bsuite-日付-windows-x86_64.zip` | 8個の exe と共用の `fonts`、`data` | `mingw64-gcc`（Ubuntu は `gcc-mingw-w64-x86-64`）、`zip` |
| `bsuite-日付-macos.tar.gz` | 8個の .app（Apple Silicon / Intel 両対応、macOS 11 以降） | `clang`、`lld`、`llvm`、`curl` |
| `bsuite-日付-html.zip` | `bSuite.html` と `fonts` | Emscripten、Python 3、`zip` |
| `bsuite-日付-linux-*.tar.gz` | `bsuite` と各アプリ名のリンク（GLFW 内蔵、glibc 2.28 以降） | `zig`、`curl`、binutils、X11・OpenGL・xkbcommon・Wayland の開発ファイル |

- **Windows**：zip を展開し、`bWord.exe` などを開きます。exe は `fonts` と `data` と同じフォルダーに置いてください。
- **macOS**：初回のビルド時に macOS SDK 15.5 と rcodesign をダウンロードし、`~/.cache/bsuite/macos`（約 700 MB）に保存します。手元の SDK を使う場合は `SDKROOT` を指定します。アプリは Apple の公証を受けていないため、ダウンロードした Mac では、展開したフォルダーで `xattr -dr com.apple.quarantine *.app` を実行してから開いてください。

## RPM

rpm-build と desktop-file-utils を追加で用意し、ルートで `make rpm` を実行します。生成した RPM はこのディレクトリに置きます。`make srpm` はソース RPM を、`make dist-src` はソースアーカイブを作成します。ビルド時の一時ファイルは /tmp に置きます。

ファイルマネージャーのフォルダー内で右クリックし、「新規作成」から空の Word 文書、Excel ブック、PowerPoint プレゼンテーションを作れます。PCManFM と Dolphin では RPM を入れるだけで使えます。Nautilus、Nemo、Caja、Thunar は各ユーザーの「テンプレート」フォルダーだけを見るため、`/usr/share/templates/` のファイルをそこへコピーしてください（`install.sh` は自動でコピーします）。

RPM には /usr/bin/bsuite、各アプリの起動用リンク（bWord と bword など）、デスクトップメニュー、フォント、辞書が入ります。RPM のインストール後は `bword` や `bsuite bWord` で起動できます。

## 個別ビルドと Web 版

`make -j4 native` で各アプリを個別にビルドします。`make -j4 wasm` では各アプリの build/web にアプリ名の単一 HTML を生成します。

**スマホ向けにWebサーバーで配信する場合**は、ルートで `make -j4 web-server` を実行し、`build/server/` のHTMLファイル9個を同じ公開ディレクトリに置きます。以前の `bSuite.bin` は不要です。

`bSuite.html` は一覧だけを表示し、選んだアプリのHTMLを読み込みます。各HTMLにはフォントとプログラムが含まれ、`bWord.html` のように直接開けます。従来の `bSuite.html?app=bWord` も使えます。

10 アプリを1つの HTML にまとめるには、ルートで `make -j4 html`（または `make -j4 wasm-suite`）を実行します。ビルドには Emscripten と Python 3 が必要です。初回は日本語フォントをダウンロードします。配布するのは次の2つです。

```
build/web/bSuite.html   10 アプリ本体（約 7 MB）
build/web/fonts/        フォント（約 26 MB）
```

2つを同じ場所に置けば、ファイルをダブルクリックしても、Web サーバーで配信しても動きます。フォントは選んだアプリに必要な分だけ読み込みます。`file://` でも読めるように `.js` 形式で保存してあります。`fonts` が無い場合や版が違う場合は、足りないファイル名を表示します。フォント込みの単一 HTML が必要なときは、`make web` で作るアプリごとの HTML を使ってください。

- `bSuite.html` をブラウザーで開くと、10 アプリの一覧が表示されます。作業を保存してからブラウザーの「戻る」で一覧に戻れます。
- `bSuite.html?app=bWord` のように指定するか、ファイル名を `bWord.html` にすると、目的のアプリを直接起動できます。ほかのアプリもディレクトリ名で指定でき、大文字と小文字は区別しません。

## 夏祭りの書類

夏祭りにも、見積書とお便りは必要です。どちらもウィンドウを開かず、`--convert` だけで PDF にしたものです。

| bSheet で印刷した見積書 | bWord で印刷したお便り |
| --- | --- |
| [![均等割り付けの見出し、縦書きの区分、点線・一点鎖線・二重線の罫線がある見積書](shots/print-quote.png)](samples/festival-quote.xlsx) | [![表で組んだ題字、囲み文字、写真、番組表があるお便り](shots/print-newsletter.png)](samples/newsletter.docx) |

見積書の D20 でうちわを 500 枚に増やすと、赤い合計金額も変わります。

```sh
./bsuite bSheet --convert samples/festival-quote.xlsx 見積書.pdf
./bsuite bWord --convert samples/newsletter.docx お便り.pdf
```

`.doc`、`.docx`、`.xls`、`.xlsx` は、改行・改ページ・罫線・行の高さがほかのオフィスソフトの印刷結果に近くなるように表示します。一般的な文書の多くはほぼ同じ見た目になります。浮動配置の表、WMF の図、一部のグラフには違いが残っています。

## 表示言語

| 英語 | 日本語 |
| --- | --- |
| ![英語表示の bSheet](shots/bSheet-en.png) | ![日本語表示の bSheet](shots/bSheet-ja.png) |

10 アプリとも、システムの言語に合わせて英語か日本語で表示します。`LUNA_LANG=en` または `LUNA_LANG=ja` で切り替えられます。訳は各アプリの `lang.csv` にあり、列を足してビルドし直すと別の言語を追加できます。

## 3D のアプリ

- [**bCad**](bCad/README.ja.md) — 寸法で形を決める 3D CAD です。スケッチから立体を作り、どの手順にも戻って直せます。ねじ山、板金と展開図、組立と干渉チェック、寸法入りの図面に対応します。STEP、FreeCAD、STL、OBJ、FBX、`.blend`、DXF を読み込み、STEP、STL、3MF、GLB、PDF、DXF などに書き出します。
- [**b3D**](b3D/README.ja.md) — Blender に近い操作で、モデリング、アニメーション、レンダリングができます。Blender 用の Python スクリプト（`bpy`）が動き、[blender-mcp](https://github.com/ahujasid/blender-mcp) もそのままつながります。髪や服は重力と風で揺れます。Linux と Windows では GPU で描画を速くします。`.blend`、FBX、OBJ、STL、bCad のファイルも開けます。

```sh
./bsuite bCad --convert samples/bearing-block.bcad block.glb
./bsuite b3D --python samples/friends.py --save friends.b3d
./bsuite b3D --convert friends.b3d friends.png --samples 32
./bsuite b3D --convert friends.b3d wave_####.png --frames 1-24     # 動画用の連番画像
```

## 春音と桜の港

島のラジオ局「Radio Aoi」の春音（はるね）が、桜の下からフェリーの汽笛を届けます。

| bIllust で編集できる SVG | bPhoto で開く PNG |
| --- | --- |
| [![桜の髪飾りをつけた春音とマイク](samples/harune.svg)](samples/harune.svg) | [![春の瀬戸内海を背に中継する春音](samples/harune.png)](samples/harune.png) |

SVG は髪飾りや瞳、ヘッドホンの花びらを個別に選んで色を変えられます。

## MCP

Linux 版の bSuite を、MCP クライアントから標準入出力（stdio）経由で操作できます。Python 3.10 以上と、ビルド済みの `./bsuite` またはインストール済みの `bsuite` を用意し、リポジトリのルートで次のコマンドを実行します。

```sh
python3 -m venv "$HOME/.local/share/bsuite-mcp"
"$HOME/.local/share/bsuite-mcp"/bin/python -m pip install -r mcp/requirements.txt
"$HOME/.local/share/bsuite-mcp"/bin/python mcp/test_stdio.py
```

クライアントの設定例です。`/home/user` と `/path/to/bSuite` を実際の絶対パスに置き換えてください。

```json
{
  "mcpServers": {
    "bsuite": {
      "command": "/home/user/.local/share/bsuite-mcp/bin/python",
      "args": ["/path/to/bSuite/mcp/server.py", "--root", "/path/to/bSuite/samples"]
    }
  }
}
```

| ツール | 依頼の例 |
| --- | --- |
| `list_files` | 作業フォルダー直下のファイルを一覧にして |
| `preview` | harune.svg を画像で見せて。bearing-block.bcad を正面から見せて。図面も見せて |
| `convert` | bIllust で harune.svg を春音.png に書き出して |
| `evaluate` | rundown.xlsx の SUM(D5:D14) を計算して |
| `pdf_info` | blue-hour.pdf のページ数と用紙サイズを教えて |
| `cad_create` | 60×40×5 mm の板の四隅に M4 の通し穴をあけた部品を plate.bcad に作って |
| `cad_info` | bearing-block.bcad の質量は？ 幅を 100 mm にしたら？ swing-arm.bcad に干渉はある？ |
| `cad_format` | `.bcad` の書き方（`cad_create` の前にクライアントが読みます） |

`convert` は b3D、bCad、bDesign、bIllust、bPhoto、bPre、bSheet、bWord に対応します。入力は `--root` からの相対パスで指定します。出力は直下に新規作成し、同名ファイルがあれば中止します。各アプリは起動したユーザーの権限で動くため、信頼できる文書だけを置いたフォルダーを指定してください。

### Linuxでほかのプログラムに組み込む

`make -j4 libbsuite` で `build/bsuite/libbsuite.a` を作れます。
`bsuite.h` をインクルードし、アーカイブの後に `-lglfw -lGL -lm -pthread -ldl` を指定してリンクします。
`bsuite_has_app(name)` で対応を確認し、`argv[0]` にアプリ名を渡して
`bsuite_main(argc, argv)` を呼びます。各エディターはプロセスごとに1回だけ起動します。
複数ウィンドウを開く場合は、スレッドや画面の初期化前にforkし、子で呼び出してください。
