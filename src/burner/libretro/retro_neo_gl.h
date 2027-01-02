#ifndef RETRO_NEO_GL_H
#define RETRO_NEO_GL_H

#include "libretro.h"

// OpenGL renderer for the Neo Geo sprite layers (burn/drv/neogeo/neo_layers.h)
//
// For each layer: unscaled palette indices -> palettized offscreen texture -> FXAA, SMAA or Spectrum 512 -> scaled to its size on
// screen with FSR1 (EASU, then RCAS) -> blended on the frame.

enum { NEO_AA_OFF = 0, NEO_AA_FXAA, NEO_AA_SMAA, NEO_AA_SPECTRUM };
enum { NEO_UI_OFF = 0, NEO_UI_AA, NEO_UI_AA_FSR };
enum { NEO_FSR_OFF = 0, NEO_FSR_ZOOMED, NEO_FSR_ALL };

struct NeoGLOptions {
	bool bEnabled;			// read when the game is loaded
	int nScale;				// output resolution, multiple of the native one
	int nAa;				// antialiasing: none, FXAA, SMAA, Spectrum 512
	int nSmaa;				// SMAA preset, 1-4: low, medium, high, ultra
	bool bEnds;				// antialiasing blends toward the shade found at the end of an edge
	bool bThin;				// smooth both sides of outlines one pixel wide
	bool bLinear;			// mix colours as light: antialiasing, shrinking, and drawing the layers on each other
	int nFsr;				// layers using FSR1: none, shrunk by the game, all the ones that get resized
	int nUi;				// filters for the fix layer
	float fSharpness;		// RCAS attenuation in stops, 0 = sharpest, < 0 = no RCAS
	bool bShowLayers;		// debug: tint each layer
	bool bFrameGen;			// games running at half the frame rate: replace the repeated pictures
	bool bDebugKeys;		// keypad keys change the antialiasing method
};

extern NeoGLOptions NeoGLOpt;

bool NeoGLRequest(retro_environment_t environ_cb);	// from retro_load_game() only
void NeoGLRelease();
bool NeoGLActive();
int NeoGLScale();
// draws the last emulated frame. pImage is the regular 32 bits frame, shown if the layers can't be
void NeoGLPresent(retro_video_refresh_t video_cb, const void* pImage, int nWidth, int nHeight, int nPitch);

#endif
