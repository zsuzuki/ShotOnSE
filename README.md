# ShotOnSE

macOS向けの小さなC++20 SE再生ライブラリです。

- 16-bit PCM WAVをメモリに読み込む
- `SoundPlayer::play()` でSEを再生する
- 同じSEを重ねて鳴らせる
- 立体音響やストリーミング再生は扱わない

## Build

```sh
cmake -S . -B build
cmake --build build
```

## Sample

```sh
./build/play_se
```

サンプルは `resources/se/attack01.wav` と `resources/se/hit01.wav` を読み込んで再生します。

## Sample Audio License

`resources/se/attack01.wav` と `resources/se/hit01.wav` は作者が自前で録音したサンプル音源です。
これらのサンプル音源は著作権フリーとして利用できます。

## Code License

コードはMIT Licenseで利用できます。詳細は `LICENSE` を参照してください。

## Usage

```cpp
#include "ShotOnSE/ShotOnSE.hpp"

auto attack = shotonse::SoundBuffer::loadWav("resources/se/attack01.wav");

shotonse::SoundPlayer player;
player.play(attack);
player.play(attack, 0.5f);
```

`SoundBuffer` はPCMデータを保持します。ゲーム側では起動時やシーンロード時にSEを読み込んでおき、攻撃、ヒット、足音などのタイミングで `play()` を呼びます。
