FinalBurn Neo (Neo Geo Next-Gen) - RetroArch core for Neo Geo games
=======================================================================

The Neo Geo has no background layers, everything is made of sprites. This core
groups the sprites that connect to each other and share the same zoom into
layers. FXAA, SMAA or Spectrum 512 runs on each grouped layer, not on the whole
screen, and scaled layers go through FSR1. The filtering and scaling run on the
GPU.

WHY NOT A NORMAL FXAA/SMAA SHADER?
  A shader runs on the finished screen, and that's too late for scaled sprites.

  The Neo Geo shrinks sprites by skipping rows and columns of pixels. By the
  time the screen is finished, those pixels are gone and the outlines are
  broken into uneven steps. FXAA and SMAA look for clean, regular edges, so
  they can't smooth these properly, and they can't bring back lost pixels.
  The jagged pattern also changes with every zoom step, so it shimmers.

  On the finished screen, sprites and background are also one flat picture, so
  a shader can't tell which edge belongs to what, and it filters the UI too.

  This core does it in the right order: it takes each layer at its original
  size, with all its pixels, antialiases it, and only then scales it.

It installs next to the regular FinalBurn Neo core and doesn't replace it.

NEEDS
  - Windows 10 or later, 64-bit, and 64-bit RetroArch
  - A GPU with OpenGL 3.3
  - Your own game ROMs and neogeo.zip (not included)

INSTALL
  1. Close RetroArch
  2. Drag the "cores" and "info" folders from the zip into your RetroArch
     folder, the one with retroarch.exe
  3. In RetroArch, set Settings > Drivers > Video to "glcore", and restart it
  4. Load Core > Arcade (FinalBurn Neo) (Neo Geo Next-Gen), then load a game

  If the core isn't offered for a game, check that the .info file is there and
  restart RetroArch. A game added to a playlist keeps the core it was added
  with: change it with "Set Core Association".

OPTIONS (Quick Menu > Core Options > Antialiasing Settings)
  Antialiasing support (restart)      Turns all of this on or off. Off, you get
                                      the original picture, unfiltered at 1x.
                                      Reload the game to apply it
  Output scale                        1x (default) to 8x
  Antialiasing method                 FXAA (default), SMAA low, medium, high or
                                      ultra, Spectrum 512, or disabled.
                                      Spectrum 512 is based on the one of the
                                      Atari ST paint program
  Edges tuning                        Avoids dark spots on artwork that's
                                      already smooth. On by default. Only for FXAA
                                      and SMAA, Spectrum 512 always does it
  Smooth thin outlines                Smooths both sides of outlines one pixel
                                      wide, common on small characters. On by
                                      default. Not used by Spectrum 512
  Linear blending                     Mixes colors as light when antialiasing
                                      sprites, shrinking them and drawing them
                                      over each other. Disabled, mixed pixels come
                                      out darker. On by default
  Upscaling for higher resolutions    FSR1 (default, smooth) or nearest (blocky
                                      pixels). Hidden at 1x. The third choice
                                      is nearest, except for sprites the game
                                      shrinks, which are smoothed
  Filter the UI                       Also filters scores, text and some life
                                      bars. Antialiasing is on by default
  Sharpening                          Sharpens shrunk sprites at all scales,
                                      layers at scales higher than 1x
  Debug Mode                          Tints each layer with its own color
  Debug keys                          Changes the antialiasing method with the
                                      keypad: 0 = none, 1 = FXAA, 2 = SMAA ultra,
                                      3 = Spectrum 512. Off by default
  Experimental 60FPS for Metal Slug   Metal Slug games run at 30FPS. This uses
  Games                               FlowScale to interpolate between frames
                                      and display a smoother 60FPS. It also runs
                                      the emulated CPU at 200% and adds one frame
                                      of lag. Off by default

  Per game: Core Options > Manage Core Options > Save Game Options.
  If a game runs slowly, lower the output scale.

ROM SETS
  A zip named after another version of the game is recognized by its contents.
  A file with the expected name and size but another checksum is accepted, with
  a warning in the log.

KNOWN ISSUES
  - With FXAA, a faint dotted column can show at the right edge of the screen
  - Not tested: Neo Geo CD, save states, run-ahead, GPUs other than Intel

LICENSE
  Based on FinalBurn Neo, https://github.com/finalburnneo/FBNeo
  Non-commercial use only, see license.txt.
