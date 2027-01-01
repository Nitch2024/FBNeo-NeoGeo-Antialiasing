#ifndef NEO_LAYERS_H
#define NEO_LAYERS_H

// Neo Geo sprite layers
//
// The hardware has no tilemap layers besides the fix layer: backgrounds and big objects are built from
// 16 pixels wide sprite strips. This rebuilds layers out of the strips, so each one can be filtered as a
// whole picture *before* the hardware shrinking is applied to it:
//
//  - strips belong to the same layer when their edges connect exactly and their zoom factor is the same
//    (there are only 16 horizontal zoom steps, so games mix two consecutive ones in a chain of attached strips
//    to get something in between. This is still a single picture, and stays in one piece)
//  - two shrunk halves of a picture may overlap by a pixel or two, because their positions are rounded. They're
//    joined too when they're level with each other
//  - a strip only joins a lower layer when nothing drawn in between overlaps it (draw order is preserved)
//
// Layers are stored unscaled, as palette indices, in one atlas per frame. They're isolated from each other
// by a transparent gutter, so a filter running over the atlas never mixes two layers.

#include <vector>

#define NEO_LAYER_ATLAS_WIDTH	2048
#define NEO_LAYER_ATLAS_HEIGHT	8192
#define NEO_LAYER_GUTTER		8

// atlas texel: bits 0-11 palette index (0 in the low nibble = transparent), bits 12-13 opacity
#define NEO_LAYER_OPACITY_SHIFT	12
// bit 14: belongs to another layer, the filters see it but it's not drawn
#define NEO_LAYER_BORROWED		0x4000

// A rectangle of the screen (native pixels) showing a rectangle of the atlas
struct NeoLayerQuad {
	INT32 x, y, w, h;			// screen
	INT32 u, v, uw, vh;			// atlas, unscaled (vh == 0: the line v is repeated)
	INT32 nZoomLine;			// line of the y zoom table matching y
	INT32 nXZoom;
};

struct NeoLayer {
	INT32 nSlice;
	INT32 nXZoom, nYZoom;		// 0x0f, 0xff = full size (nXZoom: lowest one of the quads)
	INT32 u, v, w, h;			// atlas
	INT32 nFirstQuad, nQuads;
	INT32 nStrips;
	bool bBlends;				// has see-through tiles
	bool bShared;				// has the picture and the quads of a layer of an earlier slice
};

// Part of the screen drawn with the same sprite ram and palette (raster effects split the screen)
struct NeoLayerSlice {
	INT32 nStart, nEnd;			// screen lines
	INT32 nPalette;
	INT32 nFirstLayer, nLayers;
};

struct NeoLayerFrame {
	bool bValid;				// false: something didn't fit, use pBurnDraw instead
	INT32 nWidth, nHeight;
	UINT32 nBackground;
	std::vector<NeoLayerSlice> Slices;
	std::vector<NeoLayer> Layers;
	std::vector<NeoLayerQuad> Quads;
	std::vector<UINT32> Palettes;	// 4096 colours each
	std::vector<UINT16> Atlas;		// NEO_LAYER_ATLAS_WIDTH * nAtlasHeight
	INT32 nAtlasHeight;
	UINT32 nSerial;				// changes with anything but the text
	UINT64 nMoves;				// hash of the places of the sprites. Their tiles can animate on every frame, even when the game is slower
	bool bText;
	std::vector<UINT32> Text;		// fix layer, transparent where the top byte isn't 0
};

struct NeoStrip {
	INT32 nBank;
	INT32 x, y;					// x: signed screen position, y: sprite line (0 - 511)
	INT32 nXZoom, nYZoom;
	INT32 nSize;				// in tiles, > 0x20 = full wrap
	bool bChained;				// attached to the previous strip
};

static inline UINT64 NeoHash(UINT64 h, const void* pData, size_t nBytes)
{
	const UINT8* p = (const UINT8*)pData;
	UINT64 k[4] = { h, h ^ 0x9e3779b97f4a7c15ULL, h + 0x632be59bd9b4e019ULL, ~h };
	for (; nBytes >= 32; nBytes -= 32, p += 32) {
		UINT64 d[4];
		memcpy(d, p, 32);
		for (INT32 i = 0; i < 4; i++) { k[i] = (k[i] ^ d[i]) * 0x9fb21c651e98df25ULL; k[i] ^= k[i] >> 32; }
	}
	for (; nBytes; nBytes--, p++) k[0] = (k[0] ^ *p) * 0x100000001b3ULL;
	for (INT32 i = 1; i < 4; i++) { k[0] = (k[0] ^ k[i]) * 0x9fb21c651e98df25ULL; k[0] ^= k[0] >> 29; }
	return k[0];
}

struct NeoSpriteSource {
	const UINT8* pROM;
	const UINT8* pAttrib;
	UINT32 nTileMask;
	INT32 nFrame04, nFrame08;
};

extern bool bNeoLayersEnabled;
extern INT32 nNeoLayersFallback;	// frames left to draw with the regular renderer too, because the layers don't work
extern NeoLayerFrame NeoLayersFrame;

void NeoLayersBeginFrame(UINT32 nBackground);
void NeoLayersBeginSlice(const NeoSpriteSource* pSource);
void NeoLayersAddStrip(const NeoStrip* pStrip);
void NeoLayersEndSlice();
void NeoLayersEndFrame();		// before using NeoLayersFrame
void NeoLayersForget();			// the tiles changed
void NeoLayersRenderText();
void NeoLayersExit();

bool NeoGameStarted();			// false while the BIOS starts and plays its animation

#endif
