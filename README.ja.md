# MotionBlur

[English README](README.md)

Minecraft統合版（Windows、LeviLaminaクライアント）向けの、フレームレートに左右されないモーションブラー。

画面に表示する直前に、今のフレームと1つ前のフレームを混ぜる。動かないもの（視点を回しているときのHUD、止まっている景色）はくっきりしたままで、動くものにだけ残像が付く。混ぜる割合はフレーム時間で補正するので、240 FPSでも60 FPSと同じ長さの残像になる。

- クライアントだけで動く。パケットを送らず、ワールドも変えないので、どのサーバーでも使える。
- Direct3D 12専用（Windowsの既定の描画方式）。Direct3D 11ではログに警告を出して何もしない。
- 既定では、メニュー・チャット・インベントリにはブラーをかけない（`onlyWhilePlaying`）。

## 導入

Minecraft統合版 1.26.60 と LeviLamina クライアント 26.60 が必要。

```
lip install github.com/sh-ayu/MotionBlur
```

または [Releases](https://github.com/sh-ayu/MotionBlur/releases) から `MotionBlur-client-windows-x64.zip` をダウンロードして、中の `MotionBlur` フォルダをインスタンスの `mods` フォルダに入れる。

## 設定

`mods/MotionBlur/config/config.json`（保存すると自動で読み込み直す。ModMenuBEからも変更できる）

| キー | 既定値 | 内容 |
|---|---|---|
| `enabled` | `true` | ブラーのオン・オフ |
| `strength` | `50` | 60 FPS時に前のフレームを残す割合（0〜90%）。大きいほど残像が長い |
| `onlyWhilePlaying` | `true` | HUDが表示されているときだけブラーをかける |
| `toggleKey` | `"none"` | 切り替えキー。例 `F10`、`Ctrl+Shift+M` |
| `showToggleMessages` | `true` | 切り替えたときにチャットに表示する |

## コマンド

`/mblur`（または `/motionblur`）：`status`、`on`、`off`、`toggle`、`strength <0-90>`、`reload`、`help`。
コマンドは自分のクライアントで処理し、サーバーには送らない。

## ライセンス

MIT。Java版の Natural Motion Blur の蓄積モードを参考にしたが、コードや素材は使っていない。アイコンはこのリポジトリの `scripts/make_icon.py` で作ったオリジナル。
