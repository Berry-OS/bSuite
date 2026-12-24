# bSuite

## Linux 版

`make -j8 bsuite` で7アプリ共通の実行ファイルを作ります。GCC、GNU Make、binutils、pkg-config、GLFW 3 と OpenGL の開発ファイルが必要です。bPdf 用の CATS ヘッダーはソースアーカイブに同梱します。開発ツリーで自動検出できない場合は `make SUITE_CATS=/path/to/luna-apps/cats bsuite` のように指定してください。

```sh
./bsuite --list
./bsuite bWord
./bsuite bSheet --eval '6*7'
./bsuite bPdf list
make check-bsuite
```

アプリ名は大文字と小文字を区別しません。実行ファイルへのリンク名でもアプリを選べます。配布時は bDesign のフォントと辞書、Luna UI のフォントも必要です。

## RPM

rpm-build と desktop-file-utils を追加で用意し、ルートで `make rpm` を実行します。生成した RPM はこのディレクトリに置きます。`make srpm` はソース RPM を、`make dist-src` はソースアーカイブを作成します。ビルド時の一時ファイルは /tmp に置きます。

RPM には /usr/bin/bsuite、各アプリの起動用リンク（bWord と bword など）、デスクトップメニュー、フォント、辞書が入ります。RPM のインストール後は `bword` や `bsuite bWord` で起動できます。

## 個別ビルドと Web 版

`make -j4 native` で各アプリを個別にビルドします。`make -j4 wasm` では各アプリの build/web にアプリ名の単一 HTML を生成します。

7アプリを1ファイルにまとめるには、ルートで `make -j4 html`（または `make -j4 wasm-suite`）を実行します。ビルドには Emscripten と Python 3 が必要です。初回は日本語フォントをダウンロードします。配布するのは `build/web/bSuite.html` だけです。

- `bSuite.html` をブラウザーで開くと、7アプリの一覧が表示されます。作業を保存してからブラウザーの「戻る」で一覧に戻れます。
- `bSuite.html?app=bWord` のように指定するか、ファイル名を `bWord.html` にすると、目的のアプリを直接起動できます。ほかのアプリもディレクトリ名で指定でき、大文字と小文字は区別しません。
