# bIllust

[English](README.md)

C と [luna-ui](../luna-ui) で書いたベクター描画アプリです。
macOS・Windows・Linux・iOS・Android・Web (WASM) を 1 つのソースから作ります。

Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.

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
| macOS | 起動、作図、編集、上書き保存、画面の確認、無作為操作 (ファイル選択の画面は未確認) |
| Web | Chrome で作図、日本語の入力、保存と書き出し、スマホ幅のタッチ操作 (ファイルを開く操作は未確認) |
| Windows | コンパイルとリンクまで (起動は未確認) |
| iOS | 実機用とシミュレーター用のビルドまで (起動は未確認) |
| Linux | コンパイルまで (リンクと起動は未確認) |
| Android | 未ビルド (NDK がないため) |

Web 版は `build/web` の静的ファイルだけで動きます (約 14 MB)。BIZ UDPゴシックと BIZ UDP明朝 (SIL Open Font License) を同梱します。

## 機能

- 描く: ペン、鉛筆、塗りブラシ、消しゴム、はさみ、直線、長方形、楕円、多角形、星、アンカーの追加・削除・変換
- 塗りと線: 単色、線形・円形グラデーション、破線、線端、角、線の位置、矢印、不透明度、描画モード
- 文字: ポイント文字、文字枠、パス上文字、縦組み、アウトライン化
- 組み合わせ: パスファインダー、シェイプ形成、クリッピングマスク、複合パス、ブレンド、リピート、オフセット、単純化、画像トレース
- 効果: ドロップシャドウ、光彩、ぼかし
- 整理: レイヤー、グループ、整列、スマートガイド、グリッド、複数のアートボード、履歴

保存形式は SVG です。bIllust だけの情報は `data-b-*` 属性に入ります。扱えない要素がある SVG では、上書きの前に知らせます。
「書き出し」は SVG / PDF / PNG / JPEG で、文字は輪郭になります。編集を続けるファイルは「保存」で残してください。

    billust --convert 入力 出力 [倍率]     # svg svgz png jpg gif bmp → svg pdf png jpg

## まだないもの

3D、メッシュ、遠近グリッド、`.ai` と PDF の読み込み、定規とガイド線、自動保存と復元。
大きく縮小した画面に細かい破線が大量にあると、描画に数秒かかることがあります。

## ファイル

`app.c` 画面と操作、`doc.c` 図形の計算と文書、`draw.c` 文字と描画、`file.c` 入出力、`il.h` 共通の宣言、`test.c` テスト
