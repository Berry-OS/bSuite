# bWord

[English](README.md)

C と [luna-ui](../luna-ui) で書いたワープロです。macOS・Windows・Linux・iOS・Android・Web (WASM) を 1 つのソースから作ります。

| ファイル | 内容 |
|---|---|
| `word.h`, `word.c` | エンジン。文書モデルと編集、レイアウト (禁則・両端揃え・ページ割り)、DOCX / RTF / HTML / Markdown / TXT の読み書き、Pages の読み込み、PDF 書き出し |
| `main.c` | 画面、自動保存と復元。紙面は OpenGL、リボン・メニュー・ダイアログは luna-ui の HTML/CSS |
| `test.c` | エンジンのテスト (`make test`、ASan / UBSan つき) |

`../luna-ui` は bSuite 共通のライブラリです。別の場所を使う場合は `make UI=PATH` でビルドします。

## ビルド

    make            # このコンピューター用 (macOS の .app、Linux は GLFW 3 が必要、または Windows)
    make run        # macOS: ビルドして開く
    make windows    # MinGW-w64、または WINDOWS_CC="zig cc -target x86_64-windows-gnu"
    make web        # Emscripten。make web-run で http://localhost:8000/ に公開
    make ios-sim    # Xcode。実機は make ios IOS_SIGN_IDENTITY=...
    make android ANDROID_SDK_ROOT=... ANDROID_NDK_ROOT=...
    make test

| | 確認したこと |
|---|---|
| macOS | 起動、編集、保存、画面の確認 |
| Web | Chrome で日本語入力、貼り付け、ファイルを開く・保存、スマホ幅のタッチ操作 |
| Windows | コンパイルとリンクまで (起動は未確認) |
| iOS | シミュレーター用のビルドまで (起動は未確認) |
| Linux | コンパイルまで (リンクと起動は未確認) |
| Android | 未ビルド (NDK がないため) |

Web 版は `build/web` の静的ファイルだけで動きます (約 13 MB)。ブラウザーのフォントは使えないため、BIZ UDPゴシックと
BIZ UDP明朝 (SIL Open Font License) をビルド時に取得して同梱します。ほかのアプリからの貼り付けは Ctrl/Cmd+V で行います
(ページはボタンからクリップボードを読めません)。保存はダウンロードになります。

## 機能

- 文字: フォント、サイズ、太字、斜体、下線、取り消し線、上付き・下付き、色、蛍光ペン
- 段落: 配置、行間、間隔、インデント (ルーラーで調整)、箇条書き、段落番号、改ページ
- スタイル: 表題・見出しなど。選択に合わせて更新
- 表: 行と列の追加・削除、結合・解除、塗りつぶし、罫線、見出し行の繰り返し
- 画像、リンク、脚注、目次、記号、日付、ヘッダーとフッター (ページ番号)
- 段組み (文書全体、段の間の線)、コメント (挿入・編集・削除・次へ。DOCX に保存され、PDF には出ません)
- 変更履歴 (Ctrl/Cmd+Shift+E で記録、承諾・元に戻す、前へ・次へ)。文字と段落の挿入・削除が対象で、書式と表の構造の変更は記録しません。
  他の人が挿入した文字を削除すると、両方の印が残ります。「元に戻す」で挿入の状態に、「すべて元に戻す」で挿入前に戻ります。
  DOCX と PDF には印つきで、RTF / HTML / Markdown / TXT には承諾後の形で保存します
- Markdown (.md): 見出し、強調、打ち消し、コード、リンク、画像、表、チェックリスト、番号と箇条書き、引用、脚注。
  HTML タグ、フロントマター、コードの言語名、読み込めない画像は、元の記述のまま残ります。改行位置などの書き方は整え直します。
  新しく入れた画像はファイルの中に埋め込みます (data URI)
- Apple Pages (.pages、2013 年以降の形式) の読み込み: 本文、スタイル、箇条書き、表、画像、リンク、脚注、ヘッダー、用紙設定。
  保存は Word 形式になります (Pages で開けます)。テキストボックスと自由に置いた図は、本文の後にまとめて並べます。
  公開されていない形式のため、読み取れない要素が残ることがあります。`.pages` のファイル自体は書き換えません
- 入力中の自動書式: 行頭の `# ` `## ` `### ` `> ` `- ` `1. `、`**太字**`、`` `コード` ``。Ctrl/Cmd+Z で入力した文字に戻ります
- 作成者名 (「校閲」タブ)。これから付けるコメントと変更履歴の名前で、付け済みのものは変わりません。
  保存先: macOS / iOS `~/Library/Application Support/bWord/`、Windows `%APPDATA%\bWord\`、Linux `~/.config/bword/`、Web `localStorage`
- 自動保存と復元: 保存していない変更を 10 秒ごとと、ほかのアプリやタブに移ったときに控えておき、異常終了のあと次の起動で復元できます。
  元のファイルは書き換えません。控えは作成者名と同じ場所の `recovery` フォルダー (Web はブラウザーの IndexedDB) に置き、保存するか
  「保存しない」を選ぶと消えます。共用のパソコンの Web 版では、閉じたタブの内容がブラウザーに残る点に注意してください
- 用紙サイズ、向き、余白、検索と置換、文字カウント、ズーム、タッチ操作、日本語入力

ないもの: 差し込み印刷、数式、フィールド、索引、セクションごとの段組み。開いたファイルに保存できない要素が
あるときは、上書きする前に知らせます。

## コマンドライン

    bWord [FILE]
    bWord --convert IN OUT        # docx, rtf, html, md, txt。入力は pages、出力は pdf も可
    bWord --shot OUT.png [FILE]   # 画面を保存して終了
