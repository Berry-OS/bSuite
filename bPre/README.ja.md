# bPre

[English](README.md)

C と [luna-ui](../luna-ui) で書いたプレゼンテーション アプリです。macOS・Windows・Linux・iOS・Android・Web (WASM) を 1 つのソースから作ります。

| ファイル | 内容 |
|---|---|
| `pre.h`, `pre.c` | エンジン。スライドのモデルと編集、文字組みと描画、PPTX の読み書き、PDF 書き出し |
| `main.c` | 画面とスライド ショー。スライドは OpenGL、リボン・メニュー・ダイアログは luna-ui の HTML/CSS |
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
| macOS | 起動、編集、スライド ショー、保存と書き出し、画面の確認 |
| Web | Chrome で日本語入力、編集、ファイルを開く・保存、スライド ショー、スマホ幅のタッチ操作 |
| Windows | コンパイルとリンクまで (起動は未確認) |
| iOS | 実機用とシミュレーター用のビルドまで (起動は未確認) |
| Linux | コンパイルまで (リンクと起動は未確認) |
| Android | 未ビルド (NDK がないため) |

保存した PPTX は bPre 自身での読み直しと macOS のクイックルックで確かめました。PowerPoint と Keynote では未確認です。

Web 版は `build/web` の静的ファイルだけで動きます (約 14 MB)。ブラウザーのフォントは使えないため、BIZ UDPゴシックと
BIZ UDP明朝 (SIL Open Font License) をビルド時に取得して同梱します。ほかのアプリからの貼り付けは Ctrl/Cmd+V で行います。保存はダウンロードになります。

## 機能

- スライド: 9 種類のレイアウト、テーマ 8 種 (色とフォント)、背景 (色・グラデーション・画像)、サイズ、並べ替え、一覧表示、非表示、ノート、フッターと番号
- 図形: 基本図形・矢印・星・吹き出し・フローチャートなど (黄色いハンドルで変形)、図形につながる線、ペンと蛍光ペン。
  塗り、枠線、影、回転、反転、整列、等間隔、重なり、グループ化。位置は他の図形やスライドの中央に吸い付きます (Alt か Ctrl で切)
- 文字: フォント、サイズ、色、蛍光ペン、上付き・下付き、箇条書きと番号、行間、縦書き、段組み、あふれたら縮小、リンク (URL とスライド)
- 表 (結合、行と列、スタイル)、グラフ 7 種 (表計算からの貼り付け)、画像 (切り取り、透明度、差し替え、代替テキスト)
- 画面切り替え 11 種 (「変形」は同じ図形どうしをつなぎます)、アニメーション (開始・強調・終了、段落ごと、同時・直後、時間と遅れ)
- スライド ショー: 発表者ビュー (次のスライド、ノート、経過時間)、ペン、レーザー ポインター、黒/白の画面、番号 + Enter で移動、自動で進む
- 検索と置換、元に戻す、ズーム、タッチ操作、日本語入力
- 書き出し: PPTX、PDF (文字検索可。ノート付きも可)、PNG、アウトライン (TXT)。TXT / Markdown の見出しと箇条書きからスライドを作れます

ないもの: 自動保存と復元、動画と音声、コメント、スペル チェック、SmartArt の編集、絵文字の表示 (□ になります)、別画面への発表者ビュー (同じ画面で切り替えます)。
開いたファイルに保存できない要素があるときは、上書きする前に知らせます。

## コマンドライン

    bPre [FILE]
    bPre --convert IN OUT         # 入力 pptx, txt, md、出力 pptx, pdf, png, txt
    bPre --render IN NAME         # 全スライドを NAME-01.png … に
    bPre --shot OUT.png [FILE]    # 画面を保存して終了
