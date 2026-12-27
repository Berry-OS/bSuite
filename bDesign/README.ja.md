# bDesign

[English](README.md)

C と [luna-ui](../luna-ui) で書いたページレイアウト(組版)アプリです。Linux・Windows・macOS・iOS・Android・Web (WASM) を 1 つのソースから作ります。

| ファイル | 内容 |
|---|---|
| `bd.h`, `bd_core.c` | エンジン。文書モデル、フォント、組版、描画、表、色管理 (ICC)、PDF・PDF/X・PNG・IDML の入出力(UI に依存しません) |
| `bdesign.c` | 編集コマンド、ツールとキャンバス、luna-ui の画面、起動とコマンドライン |
| `index.html` | Web 版のページ |
| `data/` | 同梱フォントとハイフネーション辞書(ライセンスは `data/LICENSE.txt`) |

## ビルド

    make            # このコンピューター用 (Linux は GLFW 3 が必要)
    make windows    # MinGW-w64。別のコンパイラーは WINCC=...
    make macos      # make run でビルドして開く
    make ios-sim    # 実機は make ios IOS_SIGN_IDENTITY=...
    make web        # Emscripten。build/web/bDesign.html 1 ファイルで動きます
    make android ANDROID_SDK_ROOT=...   # NDK と、署名用に JDK 17 以降が必要
    make test       # 画面なしの動作テスト

| | 確認したこと |
|---|---|
| Linux | Xvfb でマウスとキーボードの操作(表とルビの編集を含む)、画像の配置、保存、IDML を開く、画面の確認。ASan / UBSan の指摘なし |
| Web | Chrome で日本語入力、貼り付け、ファイルを開く・保存・PDF、PDF/X と IDML の書き出し、表の貼り付け、スマホ幅のタッチ操作 |
| Windows | wine で起動、画面表示、PDF 書き出し、日本語ファイル名。表と IDML は画面なしの実行で確認(PNG は Linux 版と一致)。Windows 実機は未確認 |
| Android | ビルドと、未署名の APK まで(JDK がないため署名と起動は未確認) |
| macOS / iOS | 未ビルド(Mac がないため) |

## 機能

- ページ: 見開き、右開き、親ページ(ノンブルなど共通の要素)、裁ち落とし、段組みのガイド、ページの追加・複製・並べ替え
- 文字: テキスト枠の連結、段落単位の行分割 (Knuth–Plass)、英語のハイフネーション、日本語の禁則、縦組み、ルビ(文字ごと・グループ)、合字 (OpenType `liga`)、ドロップキャップ、箇条書き、ベースライングリッド、段落罫線、回り込み
- 表: 行と列の挿入・削除、セルの結合、罫線・塗り・見出し行・交互の色、罫線のドラッグ、Tab での移動、CSV / TSV の配置と表計算からの貼り付け、テキストとの相互変換
- スタイル: 段落スタイルと文字スタイル(適用、再定義、名前の変更)
- 図形と画像: 長方形・楕円・多角形・線・ペン、角の形、破線、不透明度、影、回転、整列、グループ、レイヤー、画像枠 (PNG / JPEG / BMP / GIF / TGA / PSD)
- カラー: CMYK / RGB のスウォッチ、線形・円形グラデーション。印刷用の ICC プロファイル (CMYK) を文書に読み込むと、その色で表示・変換します。画像に埋め込まれた RGB プロファイルと CMYK の JPEG にも対応
- 書き出し: PDF (フォント埋め込み、トンボ、裁ち落とし、文字の検索とコピーが可能)、PDF/X-4、PDF/X-1a:2003、RGB から CMYK への変換、PNG
- InDesign との受け渡し: IDML の読み込みと書き出し (InDesign CS6 以降向け)
- 検索と置換、あふれ・低解像度の画像・ないフォントを知らせるライブチェック、取り消し・やり直し、日本語 / 英語の画面(表示メニュー)

ショートカットは F1 で一覧できます。2 本指で拡大とスクロール、Space を押している間は手のひらツールになります。

## コマンドライン

メニューの操作はすべて名前付きのコマンドで、画面なしでも実行できます。`bdesign --commands` で一覧を表示します。

    bdesign --pdf out.pdf book.bdesign
    bdesign -c 'doc.icc path="JapanColor2011Coated.icc"' -c 'export.pdf path="out.pdf" x=4 bleed=1 marks=1' book.bdesign   # x=1 は PDF/X-1a、cmyk=1 で RGB を変換
    bdesign -c 'export.idml path="book.idml"' book.bdesign
    bdesign -c 'file.new w=400 h=300' -c 'item.add shape=rect x=20 y=20 w=100 h=60' -c 'file.save path="a.bdesign"'

## 制限

- INDD は非公開の形式なので読み書きできません。InDesign で IDML に書き出してから開いてください。
- IDML は公開サンプル (InDesign CS5.5〜2020 が書き出した 8 件) の読み込みと、書き出し→読み直しで確認しました。**書き出したファイルを InDesign 本体で開く確認はしていません。** 脚注、描画モード、パス上文字、入れ子のオブジェクト、回転した画像、PDF / EPS / TIFF の画像は再現しません(読み込み時に知らせます)。ウェイトは標準と太字の 2 種類にまとまります。
- 表は 1 つの枠の中に置くもので、ページをまたいで流れません。セルの中に表や画像は置けません。
- PDF/X は必要な項目をそろえて書き出しますが、Acrobat のプリフライトなど外部の検査ツールでは確認していません。プロファイルを読み込まない場合は内蔵の汎用 CMYK を使います。これは特定の印刷条件を表すものではないので、入稿には印刷所が指定するプロファイルを使ってください。PDF/X-1a は透明効果のあるページを書き出せません(PDF/X-4 を使ってください)。特色は通常の CMYK / RGB になります。
- 合字は `liga` の置き換えだけです。異体字や任意の合字 (`dlig`) は選べません。
- Web 版の保存はダウンロードになります。
