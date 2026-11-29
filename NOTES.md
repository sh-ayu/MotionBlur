# MotionBlur 作業メモ

- 対象インスタンス: `%LOCALAPPDATA%\LeviLauncher\Instances\マイ1.26.60.05インスタンス\mods\MotionBlur`（差し替え前の DLL は `mod-backups\MotionBlur-<日時>` に保存する）
- Git: `MotionBlur/` 単体のリポジトリ（ブランチ `main`）。リモートは `https://github.com/sh-ayu/MotionBlur`（公開）。
- 公開範囲: 公開済み（2026-11-28、最新は 2026-11-29 の `v1.0.1`）。`github.com/sh-ayu/MotionBlur`、タグ `v1.0.0`・`v1.0.1`、アセット `MotionBlur-client-windows-x64.zip`（`MotionBlur/` → `mods/MotionBlur/`）。
- アイコン: `assets/icon.png`（緑のグラデーション背景に正面から見た白い角丸の正方形（ブロック）と滑らかな残像。本家 Natural Motion Blur の「背景＋白い図形＋残像」の方向性に合わせたが、図形と配色は別物。1024×1024、`scripts/make_icon.py` で PIL 生成したオリジナル。草ブロック案・立方体案は不採用）。
- 方式: D3D12 の Present フックで直前フレームと指数合成（`w = (strength/100)^(60*dt)`）。Natural Motion Blur（Java）の蓄積モードを参考にした独自実装でコードは流用していない。D3D11 では無効。
- インスタンスの `config.json` は strength 25（実機で「50 は強すぎ」との指摘を受けて変更）。

## 2026-11-28 コードレビュー指摘 9 件の修正

- 修正: 無効化時の競合、提示キューの誤認（スワップチェーン内のキュー参照を走査して特定）、解放済みキュー参照、チャット入力中のホットキー、ModMenuBE の小数値、フェンスのタイムアウト、複数スワップチェーン、`/mblur strength` による config.json の上書き、利用不可時の status 表示。
- ビルド・テスト: `MotionBlur.dll` ビルド成功。`motionblur_tests` 全件成功。`motionblur_d3d12_smoke` 成功（別の DIRECT キューを混ぜても提示キューを特定、合成・減衰・無効時の素通し・再インストール）。D3D12 デバッグレイヤー未導入のため API 検証は未実施。
- 配置: 上記インスタンスへ配置。SHA-256 `3d4cc342c6ca8ef0fdf50e4749296c2008042eaddfa76260f2e2055c5a46ea5d` でビルド成果物と一致を確認。差し替え前の DLL はバックアップしていない（以後は `mod-backups` に保存する）。
- 起動ログでの読み込み（22:41〜22:44）: `Using the swap chain's present queue`、`Blur targets ready: 2560x1369, format 28`、無効化までエラーなし。
- ゲーム内確認: ブラーのかかり方、HUD が鮮明なまま、`/mblur off`→`on` でクラッシュなし（ユーザー確認済み）。
- 旧設定: strength 25 の既存 `config.json` をそのまま読み込めた。
- 残り: チャット入力中にトグルキーが反応しないこと（キー未設定のため未確認）、simpRec の「録画中」表示のちらつき（`/mblur off` でも続くため MotionBlur 以外の可能性が高い。MotionBlur を外して録画して切り分ける）、`normalizeConfig`/`saveStrength` の単体テスト（LeviLamina 依存のため未作成）。

## 2026-11-28 公開準備（v1.0.0）

- バージョンを 1.0.0 に統一（`manifest.json`、`xmake.lua` の modVersion、`lip.toml`、`tooth.json`）。`modmenu.json` に `icon` と `lip` を追加、ビルド時に `icon.png` を同梱。
- 追加: `lip.toml`、`tooth.json`、`CHANGELOG.md`、`README.ja.md`、README に lip での導入手順。
- ビルド・テスト: `MotionBlur.dll`（SHA-256 `762c5e1e3a61e453506671739208597dbdd78e8f99aed4c0da67be02041be5be`）ビルド成功、`motionblur_tests`・`motionblur_d3d12_smoke` 成功。コードの変更はなく、バージョン表記のみ変わった。
- 配布 ZIP: `release/MotionBlur-client-windows-x64.zip`（SHA-256 `aa611321c9e05c55aae1861f353030d40af60eee48a7edf0b4b37a584559ab56`）。中身は DLL・manifest・modmenu・icon・README 2 種・CHANGELOG・LICENSE（pdb は含めない）。DLL・manifest・modmenu・icon がビルド成果物と一致、各マニフェストのバージョンと ID が一致することを確認。
- 配置: 1.0.0 のビルドはインスタンスに未配置（インスタンスには修正後の 0.1.0 ビルドが入っている）。
- 公開: リポジトリ作成、`main` とタグ `v1.0.0`（`00b6f4e`）を push、Release `v1.0.0` に ZIP を添付（https://github.com/sh-ayu/MotionBlur/releases/tag/v1.0.0）。
- 公開 ZIP の確認: ダウンロードした ZIP の SHA-256 が手元と一致、中身 8 ファイルと manifest のバージョン 1.0.0 を確認。`lip.toml` の logo URL（raw の `assets/icon.png`）が 200 を返すことを確認。
- 残り: LeviMC の Discover による掲載の反映確認（手動 PR は出さない）。

## 2026-11-29 リリース（v1.0.1）

- 修正: GPU がまだ処理中のときにウィンドウサイズが変わると、そのセッション中ブラーが止まったままになっていた。待ちきれなければ次のフレームでリサイズを再試行する（`fix/review-fixes` の `cdfc95a` を `main` に早送りでマージ）。ユーザーがゲーム内で動作を確認済み。
- バージョンを 1.0.1 に統一（`manifest.json`、`xmake.lua` の modVersion、`lip.toml`、`tooth.json`）、CHANGELOG に追記。
- ビルド・テスト: リリースビルド成功、`motionblur_tests`・`motionblur_d3d12_smoke` 成功。
- 配布 ZIP: `release/MotionBlur-client-windows-x64.zip`。v1.0.0 の ZIP と同じ 8 ファイル。DLL・manifest・CHANGELOG のみ変わり、modmenu・icon・README・LICENSE は同一。
- 配置: インスタンスには配置していない。
- 公開: `main` とタグ `v1.0.1`（`3eddcf4`）を push、Release `v1.0.1` に ZIP を添付（https://github.com/sh-ayu/MotionBlur/releases/tag/v1.0.1）。
- 公開 ZIP の確認: ダウンロードした ZIP の SHA-256 `4173eb108e842f8beaca2d8ea3e6dd452a360820e2abcf319cfdf050378a1f1f` が手元と一致、中身 8 ファイルと manifest のバージョン 1.0.1 を確認。`lip.toml` の logo URL が 200 を返すことを確認。
- 残り: LeviMC の Discover による 1.0.1 の反映確認（手動 PR は出さない）。
