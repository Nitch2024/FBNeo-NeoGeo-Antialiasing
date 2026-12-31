# FinalBurn Neo (Neo Geo Antialiasing)

A RetroArch core for Neo Geo games, based on [FinalBurn Neo](https://github.com/finalburnneo/FBNeo) and its [libretro port](https://github.com/libretro/FBNeo).

**SNK vs. Capcom - SVC Chaos**, full screen at 1x

| Original | FXAA |
| --- | --- |
| ![SNK vs. Capcom - SVC Chaos, original](https://raw.githubusercontent.com/Nitch2024/FBNeo-NeoGeo-Antialiasing/gh-pages/img/svc_original.png) | ![SNK vs. Capcom - SVC Chaos, FXAA](https://raw.githubusercontent.com/Nitch2024/FBNeo-NeoGeo-Antialiasing/gh-pages/img/svc_fxaa.png) |

**[See all 109 games](https://nitch2024.github.io/FBNeo-NeoGeo-Antialiasing/)**

## Why not a normal FXAA/SMAA shader?

A post-process shader runs on the finished screen, and that's too late for scaled sprites.

- **Pixels are already lost.** The Neo Geo shrinks sprites by skipping rows and columns of pixels. On the finished screen those pixels are gone and the outlines are broken into uneven steps. FXAA and SMAA look for clean, regular edges, so they can't smooth these properly, and they can't bring back lost pixels. The jagged pattern also changes with every zoom step, so it shimmers.
- **Everything is one flat picture.** A shader can't tell which edge belongs to a character, the background or the UI, so it mixes them and filters all of it.

The order has to be the other way around: antialias each layer at its original size, with all its pixels, and only then scale it.

## How it works

The Neo Geo has no background layers: everything is made of sprites. This core groups the sprites that connect to each other and share the same zoom into layers, then, on the GPU:

1. Draws each grouped layer at its original size into an offscreen texture
2. Runs FXAA or SMAA on the grouped layer, not on the whole screen
3. Scales the layer to its size on screen, with FSR1 or nearest

It installs next to the regular FinalBurn Neo core. No ROMs or BIOS files are included.

**[See the comparison](https://nitch2024.github.io/FBNeo-NeoGeo-Antialiasing/)**: 109 games, original and FXAA, full screen at 1x.

## Install

See [readme.txt](release/readme.txt) for the installation, options and known issues.

## Build (Windows)

In an MSYS2 CLANG64 shell with clang, make and perl:

```sh
cd src/burner/libretro
make generate-files SUBSET=neogeo
make platform=win SUBSET=neogeo CC=clang CXX=clang++ -j8
```

This makes `fbneo_neogeo_antialiasing_libretro.dll`.

## Where things are

| File | What it does |
|---|---|
| `src/burn/drv/neogeo/neo_layers.cpp` | Groups sprites into layers |
| `src/burner/libretro/retro_neo_gl.cpp` | Draws the layers with OpenGL 3.3 |
| `src/burner/libretro/neo_gl/` | FXAA, SMAA and FSR1 shaders |

## License

FinalBurn Neo is for non-commercial use only, see [license.txt](src/license.txt). SMAA and FSR1 are under the MIT license. The original readme is in [README-FBNeo.md](README-FBNeo.md).
