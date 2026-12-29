# b3D

[English](README.md)

[luna-ui](../luna-ui) を使った C 言語の 3D 制作アプリです。形を作り、動かし、レンダリングするまでを Blender に近い操作で行えます。Blender の Python (`bpy`) の書き方で書いた台本が動き、Blender 用の MCP サーバーもそのままつながります。
Linux、Windows、macOS、iOS、Android、Web (WASM) を同じソースから作れます。Blender のプログラムは含まず、必要ともしません。

Copyright (c) 2026 Yuichiro Nakada / MPL-2.0

![カメラから見た画面](../shots/b3D.png)
![同じ場面のレンダリング](../shots/b3D-render.png)

## 使い方

1. 追加 → 人間 で髪型、服、ポーズ、表情、動き、色、身長を選ぶと、小さな人が立ちます。スペースキーで動きます。
2. `Tab` で編集モードに入り、`1` `2` `3` で頂点、辺、面を選び分けます。`E` で押し出し、`I` で差し込み、`Ctrl+B` でベベル、`Ctrl+R` でループカットです。
3. 操作の途中で数字を打つと、その値になります。`X` `Y` `Z` で軸を決め、`F9` で最後の操作の値を変えられます。
4. `F12` でレンダリングします。

上の場面は [samples/friends.py](../samples/friends.py) で作りました。

| 操作 | |
|---|---|
| 中ドラッグ / Shift+中ドラッグ / ホイール | 回す / ずらす / 拡大縮小 (指 1 本で回し、2 本でずらす・拡大) |
| `G` `R` `S` | 移動、回転、拡大縮小 |
| `1` `3` `7` `0` (テンキー) | 前、右、上、カメラから見る |
| `Shift+D` / `X` / `A` | 複製 / 削除 / すべて選択 |
| `I` / スペース | キーフレーム / 再生 |

## 機能

- 形: 立方体、球、円柱、円錐、トーラス、モンキーなど、ベジェと NURBS のカーブ、文字、かわいい人間
- 編集: 押し出し、差し込み、ベベル、ループカット、ブリッジ、マージ、スピン、対称化、凸包、UV 展開、プロポーショナル編集、スカルプト
- モディファイアー 21 種: サブディビジョン、ミラー、配列、ベベル、厚み付け、ブーリアン、ポリゴン数削減、三角面化、スムーズ、ディスプレイス、シンプル変形、スクリュー、溶接、リメッシュ、ワイヤーフレーム、キャスト、波、辺分離、カーブ変形、シュリンクラップ、布と髪の揺れ
- マテリアル: Principled BSDF を含むシェーダーノード。値は一覧で編集し、ノードのつなぎ替えは Python で行います
- アニメーション: キーフレーム、親子、コンストレイント (トラック、位置・回転・拡縮コピー、パスに追従)
- レンダリング: CPU のパストレーサー。ポイント、サン、スポット、エリアの各ライト、空、環境画像、被写界深度、連番 PNG
- 読み込み: Blender (2.4 〜 5 の `.blend`)、glTF / GLB、VRM、VRoid Studio(`.vroid`。同じフォルダーに同じ名前で書き出した `.vrm` が必要)、FBX、OBJ、STL、PLY、3MF、COLLADA (DAE)、3DS、OFF、STEP、FreeCAD (FCStd)、bCad
- 書き出し: GLB、glTF、`.blend`、FBX、OBJ、STL、PLY、3MF、COLLADA (DAE)、OFF、PNG

保存形式 `.b3d` は gzip で圧縮した JSON です (`zcat 作品.b3d` で読めます)。形状の数値は小さくまとめて入れます。4096 頂点以上の形状の座標は Blender と同じくらいの細かさ (24 ビット) に丸め、ほかは一切変えません。同じ画像は、何度使っていても 1 回だけ入れます。1 コマずつ形状を持つアニメーションでは、面や UV など各コマで同じものは 1 回だけ、頂点は前のコマからの差だけを入れます (`"like"` が基にする形状の data の id。そのファイルは先頭が `"b3d"` でなく `"b3d2"`)。スクリプトで data を消したり並べ替えたりするときは、`"like"` が指すものを先に残してください。圧縮していない以前の `.b3d` も開けますが、新しい `.b3d` は以前の b3D では開けません。

## AI から使う (MCP)

Blender 用の [blender-mcp](https://github.com/ahujasid/blender-mcp) が手を加えずにつながります。

1. b3D の 編集 → MCP サーバー で、サーバーを始めます。
2. `claude mcp add blender -- uvx blender-mcp`

画面を開かずに使うときは、b3D 自身が MCP サーバーになります。

    claude mcp add b3d -- b3d --mcp 作品.b3d

使える道具は `execute_blender_code` `get_scene_info` `get_object_info` `get_viewport_screenshot` `render_image` `bpy_api_lookup` `describe_node_type` です。

サーバーは始めるまで動かず、このコンピューターの中 (127.0.0.1:9876) だけで待ちます。ただし、つながった相手は Python を実行でき、あなたと同じ権限でファイルを読み書きできます。使わないときは止めてください。

[bSuite の MCP サーバー](../README.ja.md#mcp)の `preview` と `convert` も b3D に対応しています。こちらは台本を実行しません。

## Python

編集 → Python スクリプト か、コマンドラインで動かします。Python 3 が必要です (場所は `B3D_PYTHON` で指定できます)。Web、iOS、Android では使えません。

    import bpy
    bpy.ops.object.human_add(hair="twin", outfit="dress", pose="wave", face="smile", motion="wave", height=1.6)

`human_add` は b3D だけの命令です。hair は `short bob long twin pony`、outfit は `tee dress hoodie`、pose は `stand wave banzai walk sit`、face は `smile open wink calm`、motion は `none walk wave bounce` です。

`character="mai"` で舞雪 (まい) になります。輪郭線と髪の艶も付きます。pose は `chest stand hands wave banzai walk sit`、face は `open happy shy surprise puru smile wink calm`、motion は `none walk wave bounce puru` です。`hand_r` と `hand_l` で手の形を選べます: `relaxed fist hold flat open` (力を抜く・にぎる・つまむ・そろえる・ひらく)。outfit は `casual` (私服) と `sailor` (セーラー服) です。

    bpy.ops.object.human_add(character="mai", pose="chest", face="happy")

髪・スカート・カーディガン・袖には `CLOTH` モディファイアー(布と髪の揺れ)が付いています。重力で垂れ、動くと遅れて付いてきて揺れ戻り、体には食い込みません。どのメッシュにも使えます。作った形が、静かに垂れているときの形です。`pin_top` と `pin_bottom` (高さの 0〜1) で、固定する所と自由に動く所を決めます。

    m = o.modifiers.new("Cloth", "CLOTH")
    m.stiffness, m.damping, m.wind = 8, .4, (.5, 0, 0)

歩く脚のまわりのスカートには `use_fit` を付けます。どの点も `frame_start` のときにいた側(脚やカバンの外側)に留まるので、本編の数コマ前から、まっすぐ立った姿で始めてください。`frame_start` から順に一度だけ計算して保存するので、どのコマを単独で描いても同じ結果です。Blender の布とは違い、頂点グループと自分自身との衝突はなく、当たるのは同じ人物 (同じ親) の部品だけです。

    bpy.context.scene.view_settings.view_transform = "Standard"    # 絵の色に近くなります

`bpy.data`、`bpy.context`、`bpy.ops`、`bmesh`、`mathutils` のうち、上の機能にあたる部分が動きます。Blender の台本がすべて動くわけではありません。

### VRoid Studio のキャラクター

`.vrm`(0.x と 1.0)は、ほかの形式と同じように開けます。輪郭線の付いた絵のような質感で、服ごとに別のオブジェクトになり、腕を下ろして立ちます。b3D には骨がないので、ポーズと表情は読み込むときに選びます。

    bpy.ops.import_scene.vrm(filepath="mai.vrm", pose="chest", face={"happy": .3, "aa": .5}, height=1.64)
    bpy.ops.import_scene.vrm(filepath="mai.vrm", pose={"base": "stand", "head": (0, 20, 0), "rightFingers": (0, 0, 60)})

pose は `t a stand wave chest sit`、または VRM の骨の名前ごとの角度(度。本人の左・上・正面の軸まわり)。`leftFingers` や `rightThumb` は指をまとめて曲げます。face は VRM の表情の名前か、形ひとつずつの名前(`Fcl_MTH_Joy` など)。`outline=False` で輪郭線なし、`light`(0〜1、ふつうは .7)は自分で光る割合です。髪・スカート・袖は、再生するとはじめから揺れます。ファイルの揺れ骨(スプリングボーン)に付いた部分へ、`CLOTH` モディファイアが自動で付くためです。`wind`(m/s、ふつうは 2)はそよ風の強さ、`sway=False` で揺れなしです。

モジュール `vroid` は、VRoid Studio 2 の `.vroid` を VRoid Studio なしで書き換えます。スライダー・色・絵を変え、別のモデルからパーツを移せます。

    import vroid
    m = vroid.VRoid("a.vroid")
    print(m.dump())                                        # すべてのパーツと設定
    m["Hair"]["OverlayColor"] = "#3e3536"                  # 髪全体の基本色
    m["Onepiece"]["SkirtLength"] = 80                      # 服は 0〜100、体と顔は 0〜1
    m["Shoes"].set_image("MainImage", "shoes.png")
    m.put(vroid.VRoid("b.vroid")["Iris"])                  # 同じ種類のものと入れ替え
    m["Shoes"].save("shoes.vroidcustomitem", name="靴")    # VRoid Studio の「インポート」や put() で読めます
    m.save("c.vroid")

`put(part, another=True)` はアクセサリーをもう一つ足し、`place(bone, location, rotation, scale)` は位置を変えます。`.vrm` にするには、`.vroid` を VRoid Studio で開いて書き出します。`.vroid` の形式は公開されていないので、元のファイルは残しておいてください。

## コマンドライン

    b3d --convert 作品.b3d 作品.glb 作品.png --size 1280x720 --samples 128
    b3d --convert 部品.FCStd 部品.glb         # ライトのないファイルは、画像にするときだけ照明を足す
    b3d --convert 作品.b3d cut_####.png --frames 1-96      # 連番。前のコマの光を使い回すので、1 枚ずつ描くよりずっと速い (--alone で使い回さない)
    b3d --convert 作品.b3d 作品.png --device cpu           # GPU を使わない

OpenGL 4.3 が使える Linux と Windows では、ノードの質感も含めて光の計算をすべて GPU (複数あれば全部) が行い、CPU は次のコマの準備と前のコマの仕上げだけをします。絵は同じです。新しい構成のマテリアルは、GPU 用のプログラムを作るため初回だけ数秒かかります。CPU のスレッドは、連番では実コアの数、1 枚の絵では全部を使います。`--threads 24` のように変えられます (GPU がないときは多いほうが速いことがあります)。macOS・スマートフォン・Web では CPU だけで描きます。スクリプトでは `scene.cycles.device = 'CPU'` か `'GPU'` (最初はこちら) で選べます。
    b3d --info 作品.b3d                       # 中身を JSON で
    b3d --python 台本.py --save 作品.b3d
    b3d --mcp [作品.b3d]                      # 標準入出力の MCP サーバー
    b3d --serve [ポート] [作品.b3d]           # blender-mcp がつながるサーバー、画面なし

## できないこと

- `.blend`・FBX・COLLADA の全部の読み書き。形、親子、色、画像、ミラー、サブディビジョンは移せますが、アニメーション、ライト、カメラ、ボーン、カーブ、文字、シェーダーノードは移せません。Blender との間でアニメーション、ライト、カメラも渡すときは `.glb` を使います
- アーマチュアとスキニング、シェイプキー、剛体、流体、ほかの物に掛かる布、パーティクル、ジオメトリノード、グリースペンシル、コンポジター、ドライバー、頂点グループ
- ノードを線でつなぐ画面、動画ファイルの書き出し、テクスチャのベイク
- 2 つ以上の UV と頂点カラー、カスタム法線、ボリューム、異方性。ディスプレイスメントノードと RGB カーブは効果がなく、SSS は拡散反射で近似します

## ビルド

    make            # このコンピューター用 (Linux は GLFW 3 が必要)
    make windows    # MinGW-w64
    make web        # Emscripten。build/web/b3D.html の 1 ファイル
    make ios-sim    # Xcode。実機は make ios IOS_SIGN_IDENTITY=...
    make android ANDROID_SDK_ROOT=... ANDROID_NDK_ROOT=...
    make install PREFIX=$HOME/.local   # Linux: b3d コマンドと、.b3d・.vrm・.fbx・.obj・.stl などの関連付け
    make test       # 形、モディファイアー、ファイル、人間、光の検査 (ASan / UBSan)

| | 確認したこと |
|---|---|
| Linux | 編集、スカルプト、再生、レンダリング、保存と読み込み、Python、コマンドライン。blender-mcp 2.7.0 の接続 |
| Web | Chrome で起動、表示、人間の追加、レンダリング |
| Windows | Wine で起動、表示、人間の追加、Python の実行 (実機は未確認) |
| macOS / iOS / Android | 未ビルド (Xcode と NDK がないため) |

ソースは `scene.h` と `scene.c` (形、ファイル、レンダラー)、`b3d.c` (画面、コマンドライン)、`bpy.py` (Python と MCP)、`test.c` です。STEP、FreeCAD、ブーリアンには [bCad](../bCad) の `cad.c` を使います。
