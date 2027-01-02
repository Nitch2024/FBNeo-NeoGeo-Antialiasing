# FBNeo NeoGeo NextGen

**Experience your favorite Neo Geo games like never before, with best-in-class antialiasing and frame generation that elevate the look and feel while respecting the original art direction and visuals of the games.**

- **Sprite antialiasing:** FXAA, SMAA or Spectrum 512 on the sprites themselves, not on the finished screen
- **Improved scaling:** sprites shrunk by the game keep their details, and FSR1 takes them up to 8x
- **Frame generation:** Metal Slug games, made to run at 30FPS, display a smoother 60FPS (experimental)

**[Download the latest version](https://github.com/Nitch2024/FBNeo-NeoGeo-NextGen/releases/latest)** for RetroArch on Windows 64-bit. It's called "FinalBurn Neo (Neo Geo Next-Gen)" in RetroArch.

Based on [FinalBurn Neo](https://github.com/finalburnneo/FBNeo) and its [libretro port](https://github.com/libretro/FBNeo).

<table>
<tr><th width="50%">Original</th><th width="50%">FXAA</th></tr>
<tr>
<td><img src="https://raw.githubusercontent.com/Nitch2024/FBNeo-NeoGeo-NextGen/gh-pages/img/svc_original_large.png" width="100%" alt="SNK vs. Capcom - SVC Chaos, original"></td>
<td><img src="https://raw.githubusercontent.com/Nitch2024/FBNeo-NeoGeo-NextGen/gh-pages/img/svc_fxaa_large.png" width="100%" alt="SNK vs. Capcom - SVC Chaos, FXAA"></td>
</tr>
</table>

**[See all 109 games](https://nitch2024.github.io/FBNeo-NeoGeo-NextGen/)**

## Why not a normal FXAA/SMAA shader or Lossless Scaling?

They both work on the finished screen, and that's too late.

- **Pixels are already lost.** The Neo Geo shrinks sprites by skipping rows and columns of pixels. On the finished screen those pixels are gone and the outlines are broken into uneven steps. FXAA and SMAA look for clean, regular edges, so they can't smooth these properly, and they can't bring back lost pixels. The jagged pattern also changes with every zoom step, so it shimmers. The order has to be the other way around: antialias each layer at its original size, with all its pixels, and only then scale it.
- **Everything is one flat picture.** A shader can't tell which edge belongs to a character, the background or the UI, so it mixes them and filters all of it.
- **Frame generation has to come before the UI and CRT effects.** Lossless Scaling only sees the final picture, with the UI and the CRT shader already in it. Scores and text get mixed up with the motion behind them, and scanlines and masks, which should stay still, get moved along with the sprites. This core generates the frame from the sprites alone, then draws the UI on top, and RetroArch applies the CRT shader last.

## How it works

The Neo Geo has no background layers: everything is made of sprites. This core groups the sprites that connect to each other and share the same zoom into layers, then, on the GPU:

1. Draws each grouped layer at its original size into an offscreen texture
2. Runs FXAA, SMAA or Spectrum 512 on the grouped layer, not on the whole screen
3. Scales the layer to its size on screen, with FSR1 or nearest
4. Interpolates frames with FlowScale (Metal Slug games, optional)
5. Adds the UI on top

Sprite colors are mixed in linear space when antialiasing, shrinking and drawing the layers over each other (optional, on by default).

## Install

[Download the zip](https://github.com/Nitch2024/FBNeo-NeoGeo-NextGen/releases/latest) and extract its folders into your RetroArch folder. More help and all the options are in [readme.txt](release/readme.txt).

## Build (Windows)

In an MSYS2 CLANG64 shell with clang, make and perl:

```sh
cd src/burner/libretro
make generate-files SUBSET=neogeo
make platform=win SUBSET=neogeo CC=clang CXX=clang++ -j8
```

This makes `fbneo_neogeo_nextgen_libretro.dll`.

## Where things are

| File | What it does |
|---|---|
| `src/burn/drv/neogeo/neo_layers.cpp` | Groups sprites into layers |
| `src/burner/libretro/retro_neo_gl.cpp` | Draws the layers with OpenGL 3.3 |
| `src/burner/libretro/neo_gl/` | FXAA, SMAA, Spectrum 512, FSR1 and frame generation shaders |

## License

FinalBurn Neo is for non-commercial use only, see [license.txt](src/license.txt). SMAA, FSR1 and [FlowScale](https://github.com/ForetSereine/flowscale-improved) are under the MIT license. The Spectrum 512 antialiasing comes from [SP512AA](https://github.com/Nitch2024/SP512AA), based on the ANTI-ALIAS button of Spectrum 512 (Atari ST, 1987) by Boris Tsikanovsky (Trio Engineering). The original readme is in [README-FBNeo.md](README-FBNeo.md).
