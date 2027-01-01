# bPdf

[English](README.md)

PDF のツール集・ビューアー・エディターです。C と [luna-ui](../luna-ui) だけで書かれ、macOS / Windows / Linux / iOS / Android とブラウザー(WebAssembly)で動きます。
処理はすべて端末の中で行います。通信するコードは入っておらず、Web 版も CSP で外部への送信を禁止しています。

- **ツール 68 種**: 結合・分割・並べ替え・N-up・小冊子・ページ番号・透かし・スタンプ・墨消し・フォーム入力・画像/テキスト/Markdown/EPUB 等との変換・圧縮・修復・AES-256 暗号化など。一覧は `build/bpdf-cli list`
- **エディター**: 閲覧、検索、文字のコピー、マーカー・図形・ペン・文字・画像/署名、ページの回転・移動・複製・削除、取り消し
- **ワークフロー**: ツールをつないで一括実行。手順はテキストで保存できます(パスワードは保存しません)
- 日本語 / 英語、ライト / ダーク、スマートフォンの幅とタッチに対応

## 文字の選択とコピー

最初に選ばれている手のひらツールのまま、文字の上をドラッグすると選択できます。文字のない所をドラッグするとスクロールします。ダブルクリックで単語、トリプルクリックで行を選び、Shift+クリックで範囲を広げます。画面の端を越えてドラッグすると次のページへ続きます。Ctrl+A で文書全体の文字を選択し、Ctrl+C でコピーします（Mac は ⌘）。右クリックのメニューでは、選択範囲・全文・ページのコピーと、選択した文字へのマーカー・下線・取り消し線ができます。タッチ画面では長押しします。スキャンした PDF には選択できる文字がありません。

## PDF フォームへの入力

エディターで PDF を開き、手のひらツールで薄紫色の欄をクリックします。その場で文字を入力し、Enter または欄外のクリックで確定します。複数行の欄では Enter で改行し、Ctrl+Enter（Mac は ⌘+Enter）で確定します。Esc で変更を取り消せます。Tab と Shift+Tab で同じページの文字欄や選択欄を移動できます。チェックボックスやラジオボタン、選択肢はクリックして選びます。「保存」で入力内容を PDF に書き込みます。薄紫色の目印は保存されません。

対象は AcroForm の文字欄、チェックボックス、ラジオボタン、単一選択欄です。スキャンした用紙など、入力欄がない PDF には「文字を入れる」を使えます。

## EPUB

- **EPUB → PDF**: EPUB 2 / 3 の本文を読む順に並べ、目次(nav / NCX)をしおりに、書名・著者・言語を文書情報にします。表紙の画像、ルビ(読みは本文に入れません)、`%20` などを含むファイル名にも対応しています
- **PDF → EPUB**: 文字を段落と見出しに分けたリフロー型と、ページを画像にした固定レイアウト型(右とじも可)を選べます。目次はしおりから、しおりがなければ大きな文字の見出しから作ります。文字のない PDF は自動で画像になります
- エディターで EPUB を開くと、PDF に変換して表示します。保存すると PDF になります。読むだけなら、変換せずに開く [bEpub](../bEpub/README.ja.md) が向いています

## ビルド

| | |
|---|---|
| `make` | macOS は `build/bPdf.app`、Linux は `build/bpdf`(GLFW 3 と OpenGL が必要) |
| `make web` / `make serve` | `build/web`(Emscripten が必要。初回に Noto Sans JP を取得) |
| `make win` | `build/win/bpdf.exe`(MinGW-w64、または `WIN_CC="zig cc -target x86_64-windows-gnu"`) |
| `make ios` | `build/ios/bPdf.app`(Xcode が必要) |
| `make android` | `build/android/bPdf.apk`(SDK・NDK・JDK が必要、Android 9 以降) |
| `make cli` / `make test` | コマンドライン版 / 全ツールのテスト |

Linux のファイル選択は zenity か kdialog を使います。無くてもドロップで開けます。

## コマンドライン

GUI と同じ実行ファイルに、ツール名を付けて呼びます。

```sh
bpdf merge -o all.pdf a.pdf b.pdf
bpdf help watermark
bpdf watermark text="社外秘" -o out.pdf in.pdf
bpdf workflow -o outdir steps.txt *.pdf     # 1 行に 1 ツール: compress / encrypt user=x again=x
```

## ファイル

| | |
|---|---|
| `bpdf_core.c` / `.h` | エンジンとツールの表 `bp_tools[]`。1 行足すと GUI・CLI・ワークフローすべてに現れます |
| `bpdf.c` | 画面、各 OS のファイル操作、コマンドライン |
| `web.html` | Web 版のページ |
| `thirdparty/cats/` | PDF・SVG・画像・フォントの処理 (cats-codec)。別の場所のものを試すときは `make CATS=/path/to/luna-apps` |
| `Makefile` | ビルド。Info.plist などの付属ファイルもここから生成 |
| `test.sh` | テスト |

## できないこと

OCR、PDF/A 変換、文字のアウトライン化、フォームの新規作成、リニアライズ、HEIC / WebP / DjVu / XPS / MOBI / RTF。
EPUB のスタイルシートと縦書きは再現しません。DRM で保護された EPUB は読めません。
Office 形式との変換は文字と表が中心で、レイアウトの再現はしません。JPEG 2000 / JBIG2 / CCITT の画像は表示できません。

## ライセンス

Copyright (c) 2026 Yuichiro Nakada / MPL-2.0。Web 版に入る Noto Sans JP、Inter、Fira Code は SIL Open Font License です。
