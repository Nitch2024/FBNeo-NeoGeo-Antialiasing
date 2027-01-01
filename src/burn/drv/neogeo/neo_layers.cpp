#include "neogeo.h"
#include "neo_layers.h"

#include <algorithm>

// Neo Geo sprite layers, see neo_layers.h

bool bNeoLayersEnabled = false;
INT32 nNeoLayersFallback = 0;
NeoLayerFrame NeoLayersFrame;

// lines kept around a slice, and columns kept around the screen, so filters have valid neighbours
static const INT32 MARGIN = 16;
static const INT32 THIN_MARGIN = 3;

struct LayerStrip {
	NeoStrip s;
	INT32 u, v;					// position in the layer, unscaled
};

struct BuildLayer {
	std::vector<LayerStrip> Strips;
	INT32 x0, x1;				// screen bounds
	bool bMixed;				// uses several horizontal zoom factors
};

// consecutive screen lines showing consecutive lines of a strip
struct Segment {
	INT32 nLine;				// relative to the window
	INT32 nCount;
	INT32 nZoomLine;			// first line in the zoom table
	INT32 nTile;				// 0 or 0x10
	bool bRepeat;				// past the end of the shrunk strip, the last line is repeated
};

// strips with the same position, size and place in the layer show the same lines
struct Row {
	INT32 y, nSize, v;
	std::vector<INT32> Members;
	std::vector<Segment> Segs;
	std::vector<INT32> SegV;
};

static NeoSpriteSource Source;
static std::vector<BuildLayer> Build;
static INT32 nBuildCount;
static INT32 nWindowStart, nWindowEnd;
static bool bNewChain;			// a strip of the current chain was culled

static INT32 nShelfU, nShelfV, nShelfH;

// What a slice was made from, and how full the frame was before it. A frame starting with the same slices as the last one
// (games often show each picture twice) keeps them
struct SliceState {
	UINT64 nHash, nMoves;
	size_t nLayers, nQuads, nPalettes;
	INT32 nShelfU, nShelfV, nShelfH, nAtlasHeight;
};

static std::vector<SliceState> States;
static INT32 nSliceCount;
static bool bSame;				// all the slices so far are
static bool bForget = true;

static UINT64 nStripsHash;		// of the slice
static UINT64 nMovesHash;		// only the places

// Drop slice n and the ones after
static void Truncate(size_t n)
{
	NeoLayerFrame& f = NeoLayersFrame;
	if (n >= States.size()) return;

	const SliceState& s = States[n];
	const INT32 nHalf = NEO_LAYER_GUTTER / 2;
	const INT32 nFull = n ? s.nShelfV + s.nShelfH + nHalf : 0;
	if (n) {
		// the current shelf keeps its left part
		for (INT32 y = s.nShelfV - nHalf; y < std::min(nFull, f.nAtlasHeight); y++) {
			const INT32 x = s.nShelfU - nHalf;
			if (x < NEO_LAYER_ATLAS_WIDTH) memset(&f.Atlas[(size_t)y * NEO_LAYER_ATLAS_WIDTH + x], 0, (NEO_LAYER_ATLAS_WIDTH - x) * sizeof(UINT16));
		}
		if (nFull < s.nAtlasHeight) memset(&f.Atlas[(size_t)nFull * NEO_LAYER_ATLAS_WIDTH], 0, (size_t)(s.nAtlasHeight - nFull) * NEO_LAYER_ATLAS_WIDTH * sizeof(UINT16));
	}
	f.Slices.resize(n);
	f.Layers.resize(s.nLayers);
	f.Quads.resize(s.nQuads);
	f.Palettes.resize(s.nPalettes);
	f.nAtlasHeight = s.nAtlasHeight;
	nShelfU = s.nShelfU;
	nShelfV = s.nShelfV;
	nShelfH = s.nShelfH;
	States.resize(n);
}

void NeoLayersForget() { bForget = true; }

void NeoLayersBeginFrame(UINT32 nBackground)
{
	if (!bNeoLayersEnabled) return;

	NeoLayerFrame& f = NeoLayersFrame;
	const bool bWasValid = f.bValid;
	f.bValid = (nBurnBpp == 4);
	if (!f.bValid) nNeoLayersFallback = 60;
	else if (nNeoLayersFallback > 0) nNeoLayersFallback--;

	f.bText = false;
	nSliceCount = 0;
	bSame = bWasValid && f.bValid && !bForget && f.nWidth == nNeoScreenWidth && f.nBackground == nBackground;
	bForget = false;
	if (bSame) return;

	f.nSerial++;
	f.nWidth = nNeoScreenWidth;
	f.nHeight = 224;
	f.nBackground = nBackground;
	f.Slices.clear();
	f.Layers.clear();
	f.Quads.clear();
	f.Palettes.clear();
	f.nAtlasHeight = 0;
	States.clear();
	nShelfU = nShelfV = NEO_LAYER_GUTTER;
	nShelfH = 0;
}

void NeoLayersEndFrame()
{
	NeoLayerFrame& f = NeoLayersFrame;

	if (!bNeoLayersEnabled || !f.bValid) return;

	if (nSliceCount < (INT32)States.size()) {
		Truncate(nSliceCount);
		f.nSerial++;
	}
	f.nMoves = 0;
	for (size_t i = 0; i < States.size(); i++) f.nMoves = NeoHash(f.nMoves, &States[i].nMoves, sizeof(UINT64));
}

void NeoLayersBeginSlice(const NeoSpriteSource* pSource)
{
	Source = *pSource;
	nBuildCount = 0;
	bNewChain = true;
	nStripsHash = nMovesHash = 0;
	// games changing something every few lines make a lot of thin slices, all these margins would add up
	const INT32 nMargin = (nSliceEnd - nSliceStart < MARGIN * 2) ? THIN_MARGIN : MARGIN;
	nWindowStart = nSliceStart - nMargin;
	nWindowEnd = nSliceEnd + nMargin;
}

static inline INT32 StripLines(const NeoStrip& s)
{
	return (s.nSize >= 0x20) ? 0x200 : (s.nSize << 4);
}

static inline bool ArcOverlap(INT32 a, INT32 na, INT32 b, INT32 nb)
{
	return ((b - a) & 0x1ff) < na || ((a - b) & 0x1ff) < nb;
}

static bool StripsOverlap(const NeoStrip& a, const NeoStrip& b)
{
	return a.x <= b.x + b.nXZoom && b.x <= a.x + a.nXZoom && ArcOverlap(a.y, StripLines(a), b.y, StripLines(b));
}

static inline bool StripsSame(const NeoStrip& a, const NeoStrip& b)
{
	return a.x == b.x && a.y == b.y && a.nSize == b.nSize && a.nXZoom == b.nXZoom && a.nYZoom == b.nYZoom;
}

// If b connects to a, returns where it goes relative to a in the unscaled layer
static bool StripsConnect(const NeoStrip& a, const NeoStrip& b, INT32& du, INT32& dv)
{
	if (a.nXZoom != b.nXZoom || a.nYZoom != b.nYZoom) return false;

	du = dv = 0;

	// side by side. Pictures with a slanted outline are made of columns starting at different tiles: at full size
	// these connect too, when the tiles line up and they share some lines
	if ((a.y == b.y && (a.nSize == b.nSize || a.nYZoom == 0xff)) ||
		(a.nYZoom == 0xff && ((a.y - b.y) & 15) == 0 && ArcOverlap(a.y, StripLines(a), b.y, StripLines(b)))) {
		if (b.x == a.x + a.nXZoom + 1) { du =  16; return true; }
		if (a.x == b.x + b.nXZoom + 1) { du = -16; return true; }
	}

	// on top of each other
	if (a.x == b.x) {
		INT32 na = StripLines(a), nb = StripLines(b);
		if (na >= 0x200 || nb >= 0x200) return false;

		if (a.nYZoom == 0xff) {
			// full size strips are placed by screen line, there's no offset to keep
			return ((a.y + na) & 0x1ff) == b.y || ((b.y + nb) & 0x1ff) == a.y;
		}
		// shrunk strips have to end exactly where the picture ends
		if (na == a.nYZoom + 1 && ((a.y + na) & 0x1ff) == b.y) { dv =  0x100; return true; }
		if (nb == b.nYZoom + 1 && ((b.y + nb) & 0x1ff) == a.y) { dv = -0x100; return true; }
	}

	return false;
}

static bool LayersOverlap(const BuildLayer& a, const BuildLayer& b)
{
	if (a.x0 >= b.x1 || b.x0 >= a.x1) return false;

	for (size_t i = 0; i < a.Strips.size(); i++) {
		if (a.Strips[i].s.x >= b.x1 || a.Strips[i].s.x + a.Strips[i].s.nXZoom < b.x0) continue;
		for (size_t j = 0; j < b.Strips.size(); j++) {
			if (StripsOverlap(a.Strips[i].s, b.Strips[j].s)) return true;
		}
	}
	return false;
}

static bool LayersConnect(const BuildLayer& a, const BuildLayer& b, INT32& du, INT32& dv)
{
	const NeoStrip& a0 = a.Strips[0].s;
	const NeoStrip& b0 = b.Strips[0].s;
	if (a0.nYZoom != b0.nYZoom) return false;
	if (a.x0 > b.x1 || b.x0 > a.x1) return false;

	for (size_t i = 0; i < a.Strips.size(); i++) {
		if (a.Strips[i].s.x > b.x1 || a.Strips[i].s.x + a.Strips[i].s.nXZoom + 1 < b.x0) continue;
		for (size_t j = 0; j < b.Strips.size(); j++) {
			if (StripsConnect(a.Strips[i].s, b.Strips[j].s, du, dv)) {
				du += a.Strips[i].u - b.Strips[j].u;
				dv += a.Strips[i].v - b.Strips[j].v;
				return true;
			}
		}
	}
	return false;
}

// All the strips next to each other, on the same lines
static bool SingleRow(const BuildLayer& l, const NeoStrip& r)
{
	for (size_t i = 0; i < l.Strips.size(); i++) {
		const NeoStrip& s = l.Strips[i].s;
		if (s.y != r.y || s.nSize != r.nSize || s.nYZoom != r.nYZoom) return false;
	}
	return true;
}

// Shrunk halves of one picture, overlapping a little where they meet
static bool LayersSeam(const BuildLayer& a, const BuildLayer& b, INT32& du, INT32& dv)
{
	static const INT32 SEAM = 2;

	const bool bRight = b.x0 > a.x0;				// b is on the right of a
	const BuildLayer& l = bRight ? a : b;
	const BuildLayer& r = bRight ? b : a;
	const INT32 n = l.x1 - r.x0;
	if (n < 1 || n > SEAM || r.x1 <= l.x1) return false;
	if (!SingleRow(a, a.Strips[0].s) || !SingleRow(b, a.Strips[0].s)) return false;

	const LayerStrip* p = &l.Strips[0];
	const LayerStrip* q = &r.Strips[0];
	for (size_t i = 1; i < l.Strips.size(); i++) if (l.Strips[i].s.x > p->s.x) p = &l.Strips[i];
	for (size_t i = 1; i < r.Strips.size(); i++) if (r.Strips[i].s.x < q->s.x) q = &r.Strips[i];
	if ((p->s.nXZoom == 0x0f && q->s.nXZoom == 0x0f) || abs(p->s.nXZoom - q->s.nXZoom) > 1) return false;

	du = bRight ? p->u + 16 - q->u : q->u - 16 - p->u;
	dv = bRight ? p->v - q->v : q->v - p->v;
	return true;
}

static inline INT32 TileNumber(const UINT16* pBank, INT32 nTile, INT32& nAttrib)
{
	nAttrib = pBank[(nTile << 1) + 1];
	INT32 nNumber = (pBank[nTile << 1] + ((nAttrib & 0xf0) << 12)) & Source.nTileMask;

	if (nAttrib & 8) return (nNumber & ~7) | Source.nFrame08;
	if (nAttrib & 4) return (nNumber & ~3) | Source.nFrame04;
	return nNumber;
}

// Has see-through tiles, these can't replace what's below them
static bool StripBlends(const NeoStrip& s)
{
	const UINT16* pBank = (const UINT16*)(NeoGraphicsRAM + (s.nBank << 7));
	for (INT32 i = 0, nAttrib; i < 32; i++) if (Source.pAttrib[TileNumber(pBank, i, nAttrib)] > 1) return true;
	return false;
}

// Big pictures use several sprites in the same place to get more colours. They fit in each other with nothing below:
// apart, both sides of the lines between them would get see-through, and show the background
static bool LayersStack(const BuildLayer& a, const BuildLayer& b, INT32& du, INT32& dv)
{
	bool bFound = false;

	for (size_t j = 0; j < b.Strips.size(); j++) {
		const LayerStrip& q = b.Strips[j];
		for (size_t i = 0; i < a.Strips.size(); i++) {
			const LayerStrip& p = a.Strips[i];
			if (!StripsOverlap(p.s, q.s)) continue;
			if (!StripsSame(p.s, q.s)) return false;
			if (bFound && (du != p.u - q.u || dv != p.v - q.v)) return false;
			du = p.u - q.u;
			dv = p.v - q.v;
			bFound = true;
		}
	}
	if (!bFound) return false;

	for (size_t j = 0; j < b.Strips.size(); j++) if (StripBlends(b.Strips[j].s)) return false;
	return true;
}

// With mixed zoom factors, strips apart on screen could end in the same place of the layer
static bool LayersCollide(const BuildLayer& a, const BuildLayer& b, INT32 du, INT32 dv)
{
	if (!a.bMixed && !b.bMixed) return false;

	for (size_t i = 0; i < a.Strips.size(); i++) {
		const LayerStrip& p = a.Strips[i];
		for (size_t j = 0; j < b.Strips.size(); j++) {
			const LayerStrip& q = b.Strips[j];
			if (abs(p.u - q.u - du) >= 16 || StripsSame(p.s, q.s)) continue;
			if (p.s.nYZoom != 0xff ? (abs(p.v - q.v - dv) < 0x200) : ArcOverlap(p.s.y, StripLines(p.s), q.s.y, StripLines(q.s))) {
				// one above the other is fine
				if (p.s.nYZoom != 0xff && p.s.nSize <= 0x10 && q.s.nSize <= 0x10 && abs(p.v - q.v - dv) >= 0x100) continue;
				return true;
			}
		}
	}
	return false;
}

// Move layer i down into the layers it connects to, as long as this doesn't change what's visible
static void MergeDown(INT32 i)
{
	for (INT32 j = i - 1; j >= 0; j--) {
		BuildLayer& a = Build[j];
		BuildLayer& b = Build[i];

		INT32 du, dv;
		const bool bSeam = LayersSeam(a, b, du, dv);
		if (bSeam) {
			if (LayersCollide(a, b, du, dv)) return;
		} else {
			if (LayersOverlap(a, b)) {
				if (!LayersStack(a, b, du, dv) || LayersCollide(a, b, du, dv)) return;
			}
			else if (!LayersConnect(a, b, du, dv) || LayersCollide(a, b, du, dv)) continue;
		}

		for (size_t k = 0; k < b.Strips.size(); k++) {
			LayerStrip s = b.Strips[k];
			s.u += du;
			s.v += dv;
			a.Strips.push_back(s);
		}
		a.bMixed |= b.bMixed || bSeam;
		a.x0 = std::min(a.x0, b.x0);
		a.x1 = std::max(a.x1, b.x1);

		// the bigger layer may now touch another one
		std::rotate(Build.begin() + i, Build.begin() + i + 1, Build.begin() + nBuildCount);
		nBuildCount--;
		i = j;
	}
}

void NeoLayersAddStrip(const NeoStrip* pStrip)
{
	const NeoStrip& s = *pStrip;

	if (!s.bChained) bNewChain = true;

	if (s.x + s.nXZoom < -MARGIN || s.x >= nNeoScreenWidth + MARGIN ||
		!ArcOverlap(s.y, StripLines(s), nWindowStart & 0x1ff, nWindowEnd - nWindowStart)) {
		bNewChain = true;
		return;
	}

	// everything the picture of this strip is made from
	{
		const UINT16* pBank = (const UINT16*)(NeoGraphicsRAM + (s.nBank << 7));
		UINT16 nAttribs = 0;
		for (INT32 i = 0; i < 32; i++) nAttribs |= pBank[(i << 1) + 1];
		const INT32 k[8] = { s.x, s.y, s.nXZoom, s.nYZoom, s.nSize, bNewChain,
			(nAttribs & 8) ? Source.nFrame08 : -1, (nAttribs & 4) ? Source.nFrame04 : -1 };
		nStripsHash = NeoHash(NeoHash(nStripsHash, k, sizeof(k)), pBank, 128);
		nMovesHash = NeoHash(nMovesHash, k, 5 * sizeof(k[0]));
	}

	// a chain is only split where the zoom really changes
	if (!bNewChain) {
		BuildLayer& l = Build[nBuildCount - 1];
		const LayerStrip& p = l.Strips.back();
		if (p.s.y == s.y && p.s.nSize == s.nSize && p.s.nYZoom == s.nYZoom && s.x == p.s.x + p.s.nXZoom + 1 && abs(s.nXZoom - p.s.nXZoom) <= 1) {
			l.bMixed |= (s.nXZoom != p.s.nXZoom);
			LayerStrip n = { s, p.u + 16, p.v };
			l.Strips.push_back(n);
			l.x1 = s.x + s.nXZoom + 1;
			return;
		}
	}

	if (nBuildCount == (INT32)Build.size()) Build.push_back(BuildLayer());
	BuildLayer& l = Build[nBuildCount++];
	LayerStrip n = { s, 0, 0 };
	l.Strips.clear();
	l.Strips.push_back(n);
	l.x0 = s.x;
	l.x1 = s.x + s.nXZoom + 1;
	l.bMixed = false;
	bNewChain = false;
}

static bool SegmentAbove(const Segment& a, const Segment& b) { return a.nLine < b.nLine; }

// Same walk as the sprite renderer (neo_sprite_render.h) without its USE_SPEEDHACKS,
// which leave out lines the hardware repeats
static void WalkStrip(const NeoStrip& s, std::vector<Segment>& Out)
{
	const INT32 nTotal = StripLines(s) - 1;
	INT32 nDone = 0;

	Out.clear();

	while (nDone <= nTotal) {
		INT32 nLine = (s.y + nDone - nWindowStart) & 0x1ff;

		if (nLine >= nWindowEnd - nWindowStart) {
			nDone += 512 - nLine;
			continue;
		}

		INT32 nTile = (nDone >= 0x100) ? 0x10 : 0;
		INT32 nStart = nDone & 0xff;
		INT32 nEnd = (nDone < 0x100 && nTotal >= 0x100) ? 0xff : nTotal & 0xff;

		if (s.nSize > 0x10 && s.nYZoom != 0xff) {
			if (s.nSize <= 0x20) {
				if (nDone >= 0x100) {
					if (nDone < 0x1ff - s.nYZoom) {
						nDone = 0x1ff - s.nYZoom;
						continue;
					}
					nStart -= 0xff - s.nYZoom;
					nEnd -= 0xff - s.nYZoom;
				}
			} else {
				if (nDone >= 0x100) {
					nStart -= 0xff - s.nYZoom;
					if (nStart < 0) {
						nStart = s.nYZoom - (-nStart - 1) % (s.nYZoom + 1);
						nTile = 0;
					}
				} else if (nStart > s.nYZoom) {
					nStart %= s.nYZoom + 1;
					nTile = 0x10;
				}
				nEnd = s.nYZoom;
			}
		}

		if (nEnd < nStart) break;
		nDone += nEnd - nStart + 1;
		nEnd = std::min(nEnd, nStart + nWindowEnd - nWindowStart - nLine - 1);

		if (nStart <= s.nYZoom) {
			Segment g = { nLine, std::min(nEnd, s.nYZoom) - nStart + 1, nStart, nTile, false };
			Out.push_back(g);
		}
		if (nEnd > s.nYZoom) {
			INT32 n = std::max(nStart, s.nYZoom + 1);
			Segment g = { nLine + n - nStart, nEnd - n + 1, n, nTile, true };
			Out.push_back(g);
		}
	}

	// strips wrap around: what's above on screen isn't always what comes first in the strip
	std::sort(Out.begin(), Out.end(), SegmentAbove);
}

static inline INT32 SrcFloor(INT32 nLine, INT32 nYZoom) { return (nLine << 8) / (nYZoom + 1); }
static inline INT32 SrcCeil(INT32 nLine, INT32 nYZoom) { return ((nLine << 8) + nYZoom) / (nYZoom + 1); }

// Copy unscaled lines [n0, n1) of one half of a strip
static void DrawStrip(const NeoStrip& s, INT32 nHalf, INT32 n0, INT32 n1, UINT16* pDest)
{
	const UINT16* pBank = (const UINT16*)(NeoGraphicsRAM + (s.nBank << 7));

	for (INT32 n = n0; n < n1; ) {
		INT32 nTile = nHalf + (n >> 4);
		INT32 nNext = std::min((n | 15) + 1, n1);
		INT32 nAttrib, nNumber = TileNumber(pBank, nTile, nAttrib);

		UINT8 nTransparent = Source.pAttrib[nNumber];
		if (nTransparent != 1) {
			const UINT32* pTile = (const UINT32*)(Source.pROM + (nNumber << 7));
			UINT16 nBase = (nAttrib & 0xff00) >> 4;
			if (nTransparent) nBase |= ((nTransparent > 0xa0) ? 1 : 2) << NEO_LAYER_OPACITY_SHIFT;

			for (INT32 y = n; y < nNext; y++) {
				INT32 nLine = (y & 15) << 1;
				if (nAttrib & 2) nLine ^= 0x1e;
				UINT16* p = pDest + (y - n0) * NEO_LAYER_ATLAS_WIDTH;
				UINT32 a = pTile[nLine], b = pTile[nLine + 1];

				if (nAttrib & 1) {
					for (INT32 x = 0; x < 8; x++, a >>= 4, b >>= 4) {
						if (a & 15) p[15 - x] = nBase | (a & 15);
						if (b & 15) p[ 7 - x] = nBase | (b & 15);
					}
				} else {
					for (INT32 x = 0; x < 8; x++, a >>= 4, b >>= 4) {
						if (a & 15) p[x + 0] = nBase | (a & 15);
						if (b & 15) p[x + 8] = nBase | (b & 15);
					}
				}
			}
		}
		n = nNext;
	}
}

static bool AllocAtlas(INT32 w, INT32 h, INT32& u, INT32& v)
{
	NeoLayerFrame& f = NeoLayersFrame;

	if (w + NEO_LAYER_GUTTER * 2 > NEO_LAYER_ATLAS_WIDTH) return false;

	if (nShelfU + w + NEO_LAYER_GUTTER > NEO_LAYER_ATLAS_WIDTH) {
		nShelfV += nShelfH + NEO_LAYER_GUTTER;
		nShelfU = NEO_LAYER_GUTTER;
		nShelfH = 0;
	}

	INT32 nBottom = nShelfV + h + NEO_LAYER_GUTTER;
	if (nBottom > NEO_LAYER_ATLAS_HEIGHT) return false;

	u = nShelfU;
	v = nShelfV;
	nShelfU += w + NEO_LAYER_GUTTER;
	nShelfH = std::max(nShelfH, h);

	if (nBottom > f.nAtlasHeight) {
		size_t nOld = (size_t)f.nAtlasHeight * NEO_LAYER_ATLAS_WIDTH;
		size_t nNew = (size_t)nBottom * NEO_LAYER_ATLAS_WIDTH;
		if (f.Atlas.size() < nNew) f.Atlas.resize(nNew);
		memset(&f.Atlas[nOld], 0, (nNew - nOld) * sizeof(UINT16));
		f.nAtlasHeight = nBottom;
	}
	return true;
}

static std::vector<LayerStrip>* pSortStrips;

static bool StripBefore(INT32 a, INT32 b) { return (*pSortStrips)[a].s.x < (*pSortStrips)[b].s.x; }

static bool RowEmpty(const UINT16* p, INT32 n)
{
	for (INT32 i = 0; i < n; i++) if (p[i] & 15) return false;
	return true;
}

// The tiles of the full size layers, by place on the screen
struct PlacedTile {
	INT32 x, y;					// y: relative to the window
	INT32 nLayer;
	const NeoStrip* pStrip;
	INT32 nTile;
};

static const INT32 GRID_W = 64, GRID_H = 40;
static std::vector<PlacedTile> Grid[GRID_W * GRID_H];
static bool bGridUsed = false;

static inline INT32 GridX(INT32 x) { return (x + 256) >> 4; }
static inline INT32 GridY(INT32 y) { return (y + 32) >> 4; }

static void PlaceTiles()
{
	if (bGridUsed) for (INT32 i = 0; i < GRID_W * GRID_H; i++) Grid[i].clear();
	bGridUsed = false;

	for (INT32 n = 0; n < nBuildCount; n++) {
		for (size_t i = 0; i < Build[n].Strips.size(); i++) {
			const NeoStrip& s = Build[n].Strips[i].s;
			if (s.nXZoom != 0x0f || s.nYZoom != 0xff) continue;

			const UINT16* pBank = (const UINT16*)(NeoGraphicsRAM + (s.nBank << 7));
			const INT32 nTiles = std::min(StripLines(s) >> 4, 0x20);
			for (INT32 t = 0; t < nTiles; t++) {
				PlacedTile p = { s.x, (s.y + (t << 4) - nWindowStart) & 0x1ff, n, &s, t };
				if (p.y > 0x1f0) p.y -= 0x200;
				if (p.y >= nWindowEnd - nWindowStart) continue;

				INT32 nAttrib;
				if (Source.pAttrib[TileNumber(pBank, t, nAttrib)] == 1) continue;	// empty

				INT32 gx = GridX(p.x), gy = GridY(p.y);
				if (gx < 0 || gx >= GRID_W || gy < 0 || gy >= GRID_H) continue;
				Grid[gy * GRID_W + gx].push_back(p);
				bGridUsed = true;
			}
		}
	}
}

static inline bool HasTile(INT32 nLayer, INT32 gx, INT32 gy, INT32 x, INT32 y)
{
	if (gx < 0 || gx >= GRID_W || gy < 0 || gy >= GRID_H) return false;
	const std::vector<PlacedTile>& Cell = Grid[gy * GRID_W + gx];
	for (size_t k = 0; k < Cell.size(); k++) if (Cell[k].nLayer == nLayer && Cell[k].x == x && Cell[k].y == y) return true;
	return false;
}

static inline void TileLine(const PlacedTile& t, INT32 nLine, UINT16* pLine)
{
	memset(pLine, 0, 16 * sizeof(UINT16));
	nLine += (t.nTile & 15) << 4;
	DrawStrip(*t.pStrip, t.nTile & 0x10, nLine, nLine + 1, pLine);
}

// One picture may still end up in several layers, when something is drawn in between. The cut isn't an outline, it would
// show if it was antialiased: let the filters see what's on the other side. Only where both tiles are filled up to the cut
static void BorrowTexels(INT32 nLayer, const NeoLayer& l, INT32 u0, INT32 v0)
{
	static const INT32 REACH = NEO_LAYER_GUTTER / 2;	// the other half belongs to the next layer

	const BuildLayer& a = Build[nLayer];
	const INT32 nLeft = a.Strips[0].u - a.Strips[0].s.x;
	for (size_t i = 0; i < a.Strips.size(); i++) {
		if (a.Strips[i].s.nXZoom != 0x0f || a.Strips[i].u - a.Strips[i].s.x != nLeft) return;
	}

	const INT32 gx0 = std::max(GridX(a.x0), 0), gx1 = std::min(GridX(a.x1), GRID_W - 1);
	for (INT32 gy = 0; gy < GRID_H; gy++) for (INT32 gx = gx0; gx <= gx1; gx++) {
		const std::vector<PlacedTile>& Cell = Grid[gy * GRID_W + gx];
		for (size_t c = 0; c < Cell.size(); c++) {
			const PlacedTile& t = Cell[c];
			if (t.nLayer != nLayer) continue;

			// Sides where the layer goes on have nothing to borrow, that's most of them
			const bool bLeft = !HasTile(nLayer, gx - 1, gy, t.x - 16, t.y), bRight = !HasTile(nLayer, gx + 1, gy, t.x + 16, t.y);
			const bool bUp = !HasTile(nLayer, gx, gy - 1, t.x, t.y - 16), bDown = !HasTile(nLayer, gx, gy + 1, t.x, t.y + 16);
			if (!bLeft && !bRight && !bUp && !bDown) continue;

			bool bAny = (bLeft && t.x == 0) || (bRight && t.x + 16 == nNeoScreenWidth);
			for (INT32 y = std::max(gy - 1, 0); y <= std::min(gy + 1, GRID_H - 1) && !bAny; y++) {
				for (INT32 x = std::max(gx - 1, 0); x <= std::min(gx + 1, GRID_W - 1) && !bAny; x++) {
					const std::vector<PlacedTile>& Near = Grid[y * GRID_W + x];
					for (size_t k = 0; k < Near.size() && !bAny; k++) {
						const PlacedTile& q = Near[k];
						const INT32 dx = q.x - t.x, dy = q.y - t.y;
						bAny = q.nLayer != nLayer && (((dx == -16 && bLeft) || (dx == 16 && bRight)) ? abs(dy) < 16
							: ((dy == -16 && bUp) || (dy == 16 && bDown)) && abs(dx) < 16);
					}
				}
			}
			if (!bAny) continue;

			// the tiles around, from the back to the front
			const PlacedTile* Own[64];
			const PlacedTile* Other[64];
			INT32 nOwn = 0, nOther = 0;
			for (INT32 y = std::max(gy - 2, 0); y <= std::min(gy + 2, GRID_H - 1); y++) {
				for (INT32 x = std::max(gx - 2, 0); x <= std::min(gx + 2, GRID_W - 1); x++) {
					const std::vector<PlacedTile>& Near = Grid[y * GRID_W + x];
					for (size_t k = 0; k < Near.size(); k++) {
						const PlacedTile& q = Near[k];
						const INT32 dx = abs(q.x - t.x), dy = abs(q.y - t.y);
						if (q.nLayer == nLayer) {
							if (dx < 32 && dy < 32 && nOwn < 64) Own[nOwn++] = &q;
						} else if (((dx == 16 && dy < 16 && (q.x < t.x ? bLeft : bRight)) || (dy == 16 && dx < 16 && (q.y < t.y ? bUp : bDown))) && nOther < 64) {
							INT32 n = nOther++;
							for (; n > 0 && Other[n - 1]->nLayer > q.nLayer; n--) Other[n] = Other[n - 1];
							Other[n] = &q;
						}
					}
				}
			}

			for (INT32 n = 0; n < nOther; n++) {
				const PlacedTile& q = *Other[n];
				const bool bSide = (abs(q.x - t.x) == 16);
				UINT16 From[16], Edge[16];

				if (!bSide) TileLine(t, q.y > t.y ? 15 : 0, Edge);
				if (!bSide) TileLine(q, q.y > t.y ? 0 : 15, From);
				UINT16 Border[16];
				if (!bSide) for (INT32 x = 0; x < 16; x++) {
					INT32 tx = q.x + x - t.x;
					Border[x] = (tx >= 0 && tx < 16 && (Edge[tx] & 15)) ? From[x] & 15 : 0;
				}

				for (INT32 k = 0; k < (bSide ? 16 : REACH); k++) {
					const INT32 nLine = bSide ? k : (q.y > t.y ? k : 15 - k);
					const INT32 y = q.y + nLine;
					if (y < v0 - REACH || y >= v0 + l.h + REACH) continue;
					if (bSide && (y < t.y || y >= t.y + 16)) continue;

					TileLine(q, nLine, From);
					if (bSide) {
						TileLine(t, y - t.y, Edge);
						if (!(Edge[q.x > t.x ? 15 : 0] & 15) || !(From[q.x > t.x ? 0 : 15] & 15)) continue;
					}

					UINT16* pDest = &NeoLayersFrame.Atlas[(size_t)(l.v + y - v0) * NEO_LAYER_ATLAS_WIDTH + l.u + nLeft - u0];
					for (INT32 i = 0; i < (bSide ? REACH : 16); i++) {
						const INT32 tx = bSide ? (q.x > t.x ? i : 15 - i) : i;
						if (!(From[tx] & 15) || (!bSide && !Border[tx])) continue;

						const INT32 x = q.x + tx;
						bool bFree = true;
						for (INT32 o = 0; o < nOwn && bFree; o++) {
							bFree = x < Own[o]->x || x >= Own[o]->x + 16 || y < Own[o]->y || y >= Own[o]->y + 16;
						}
						if (bFree) pDest[x] = From[tx] | NEO_LAYER_BORROWED;
					}
				}
			}

			// Games draw nothing past the sides of the screen, that isn't an outline either: repeat the last pixel
			for (INT32 nSide = 0; nSide < 2; nSide++) {
				if (nSide ? (!bRight || t.x + 16 != nNeoScreenWidth) : (!bLeft || t.x != 0)) continue;

				for (INT32 k = 0; k < 16; k++) {
					const INT32 y = t.y + k;
					if (y < v0 || y >= v0 + l.h) continue;

					bool bFree = true;
					const INT32 nBeyond = nSide ? t.x + 16 : t.x - 1;
					for (INT32 o = 0; o < nOwn && bFree; o++) {
						bFree = nBeyond < Own[o]->x || nBeyond >= Own[o]->x + 16 || y < Own[o]->y || y >= Own[o]->y + 16;
					}
					if (!bFree) continue;

					UINT16 Line[16];
					TileLine(t, k, Line);
					const UINT16 nLast = Line[nSide ? 15 : 0];
					if (!(nLast & 15)) continue;

					UINT16* pDest = &NeoLayersFrame.Atlas[(size_t)(l.v + y - v0) * NEO_LAYER_ATLAS_WIDTH + l.u + nLeft - u0];
					for (INT32 i = 0; i < REACH; i++) {
						UINT16& d = pDest[nSide ? nBeyond + i : nBeyond - i];
						if (!(d & 15)) d = nLast | NEO_LAYER_BORROWED;
					}
				}
			}
		}
	}
}

static bool EmitLayer(INT32 nLayer)
{
	BuildLayer& b = Build[nLayer];
	static std::vector<Row> Rows;	// kept to reuse the memory
	INT32 nRows = 0;

	NeoLayerFrame& f = NeoLayersFrame;
	const INT32 yz = b.Strips[0].s.nYZoom;
	INT32 xz = 0x0f;
	const bool bFullHeight = (yz == 0xff);
	INT32 u0 = 0x7fffffff, u1 = -0x7fffffff, v0 = 0x7fffffff, v1 = -0x7fffffff;

	std::vector<LayerStrip>& Strips = b.Strips;
	static std::vector<INT32> StripRow;
	StripRow.resize(Strips.size());

	for (size_t i = 0; i < Strips.size(); i++) {
		const LayerStrip& s = Strips[i];
		INT32 r;
		for (r = 0; r < nRows; r++) {
			if (Rows[r].y == s.s.y && Rows[r].nSize == s.s.nSize && Rows[r].v == s.v) break;
		}
		if (r == nRows) {
			if (nRows == (INT32)Rows.size()) Rows.push_back(Row());
			Row& n = Rows[nRows++];
			n.y = s.s.y; n.nSize = s.s.nSize; n.v = s.v;
			n.Members.clear();
			WalkStrip(s.s, n.Segs);
			n.SegV.resize(n.Segs.size());

			// The lines of a full size layer are stored where they're on screen.
			// Otherwise a segment is 256 lines, and follows the one above
			INT32 nHalf = 0;
			for (size_t k = 0; k < n.Segs.size(); k++) {
				const Segment& g = n.Segs[k];
				if (bFullHeight) {
					n.SegV[k] = g.nLine;
					v0 = std::min(v0, g.nLine);
					v1 = std::max(v1, g.nLine + g.nCount);
				} else {
					if (k && !g.bRepeat && s.s.nSize > 0x10) nHalf += 0x100;
					n.SegV[k] = s.v + nHalf;
					INT32 a = g.bRepeat ? 0xff : SrcFloor(g.nZoomLine, yz);
					INT32 z = g.bRepeat ? 0x100 : SrcCeil(g.nZoomLine + g.nCount, yz);
					v0 = std::min(v0, n.SegV[k] + a);
					v1 = std::max(v1, n.SegV[k] + z);
				}
			}
		}
		Rows[r].Members.push_back((INT32)i);
		StripRow[i] = r;
		xz = std::min(xz, s.s.nXZoom);
		u0 = std::min(u0, s.u);
		u1 = std::max(u1, s.u + 16);
	}

	if (v1 <= v0) return true;			// nothing on these lines

	NeoLayer l;
	l.nSlice = (INT32)f.Slices.size() - 1;
	l.nXZoom = xz;
	l.nYZoom = yz;
	l.w = u1 - u0;
	l.h = v1 - v0;
	l.nStrips = (INT32)Strips.size();
	if (!AllocAtlas(l.w, l.h, l.u, l.v)) return false;

	for (size_t i = 0; i < Strips.size(); i++) {
		const LayerStrip& s = Strips[i];
		const Row& r = Rows[StripRow[i]];
		for (size_t k = 0; k < r.Segs.size(); k++) {
			const Segment& g = r.Segs[k];
			INT32 n0, n1, v;
			if (bFullHeight) {
				n0 = g.nZoomLine; n1 = n0 + g.nCount; v = r.SegV[k];
			} else {
				n0 = g.bRepeat ? 0xff : SrcFloor(g.nZoomLine, yz);
				n1 = g.bRepeat ? 0x100 : SrcCeil(g.nZoomLine + g.nCount, yz);
				v = r.SegV[k] + n0;
			}
			DrawStrip(s.s, g.nTile, n0, n1, &f.Atlas[(size_t)(l.v + v - v0) * NEO_LAYER_ATLAS_WIDTH + l.u + s.u - u0]);
		}
	}

	if (bFullHeight) BorrowTexels(nLayer, l, u0, v0);

	l.nFirstQuad = (INT32)f.Quads.size();
	pSortStrips = &Strips;
	for (INT32 i = 0; i < nRows; i++) {
		Row& r = Rows[i];
		std::sort(r.Members.begin(), r.Members.end(), StripBefore);

		// one quad for all the strips following the same scale
		for (size_t m = 0; m < r.Members.size(); ) {
			const LayerStrip& p = Strips[r.Members[m]];
			const INT32 nWidth = p.s.nXZoom + 1;
			INT32 x1 = p.s.x + nWidth;
			for (m++; m < r.Members.size(); m++) {
				const LayerStrip& n = Strips[r.Members[m]];
				if (n.s.x == Strips[r.Members[m - 1]].s.x) continue;	// stacked, already there
				if (n.s.nXZoom != p.s.nXZoom || (n.s.x - p.s.x) * 16 != (n.u - p.u) * nWidth) break;
				x1 = n.s.x + nWidth;
			}

			for (size_t k = 0; k < r.Segs.size(); k++) {
				const Segment& g = r.Segs[k];
				NeoLayerQuad q;
				q.x = p.s.x;
				q.w = x1 - p.s.x;
				q.y = g.nLine + nWindowStart - 0x10;
				q.h = g.nCount;
				q.u = l.u + p.u - u0;
				q.uw = q.w * 16 / nWidth;
				q.v = l.v + r.SegV[k] - v0;
				q.nZoomLine = g.nZoomLine;
				q.nXZoom = p.s.nXZoom;
				if (bFullHeight) {
					q.vh = g.nCount;
				} else if (g.bRepeat) {
					q.v += 0xff;
					q.vh = 0;
					// usually there's nothing to repeat, and filtering would bring in the line above
					if (RowEmpty(&f.Atlas[(size_t)q.v * NEO_LAYER_ATLAS_WIDTH + q.u], q.uw)) continue;
				} else {
					q.vh = 0x100;			// of the whole segment, nZoomLine tells where to start
				}
				f.Quads.push_back(q);
			}
		}
	}
	l.nQuads = (INT32)f.Quads.size() - l.nFirstQuad;
	f.Layers.push_back(l);
	return true;
}

void NeoLayersEndSlice()
{
	NeoLayerFrame& f = NeoLayersFrame;

	if (!f.bValid) return;

	SliceState t;
	const UINT64 k[6] = { nStripsHash, (UINT64)nSliceStart, (UINT64)nSliceEnd, (UINT64)(size_t)Source.pROM, (UINT64)(size_t)Source.pAttrib, Source.nTileMask };
	t.nMoves = nMovesHash;
	t.nHash = NeoHash(NeoHash(1, k, sizeof(k)), NeoPalette, 4096 * sizeof(UINT32));

	if (bSame) {
		if (nSliceCount < (INT32)States.size() && States[nSliceCount].nHash == t.nHash) {
			nSliceCount++;
			return;
		}
		Truncate(nSliceCount);
		f.nSerial++;
		bSame = false;
	}
	t.nLayers = f.Layers.size();
	t.nQuads = f.Quads.size();
	t.nPalettes = f.Palettes.size();
	t.nShelfU = nShelfU;
	t.nShelfV = nShelfV;
	t.nShelfH = nShelfH;
	t.nAtlasHeight = f.nAtlasHeight;
	States.push_back(t);
	nSliceCount++;

	// Attach the chains to each other, from the back to the front
	for (INT32 i = 1; i < nBuildCount; ) {
		INT32 nOld = nBuildCount;
		MergeDown(i);
		if (nBuildCount == nOld) i++;
	}

	NeoLayerSlice s;
	s.nStart = nSliceStart - 0x10;
	s.nEnd = nSliceEnd - 0x10;
	s.nFirstLayer = (INT32)f.Layers.size();

	size_t nPalettes = f.Palettes.size() / 4096;
	if (nPalettes == 0 || memcmp(&f.Palettes[(nPalettes - 1) * 4096], NeoPalette, 4096 * sizeof(UINT32))) {
		f.Palettes.insert(f.Palettes.end(), NeoPalette, NeoPalette + 4096);
		nPalettes++;
	}
	s.nPalette = (INT32)nPalettes - 1;
	s.nLayers = 0;
	f.Slices.push_back(s);

	PlaceTiles();
	for (INT32 i = 0; i < nBuildCount; i++) {
		if (!EmitLayer(i)) {
			f.bValid = false;
			nNeoLayersFallback = 60;
			return;
		}
	}
	f.Slices.back().nLayers = (INT32)f.Layers.size() - s.nFirstLayer;
}

void NeoLayersRenderText()
{
	NeoLayerFrame& f = NeoLayersFrame;

	if (!bNeoLayersEnabled || !f.bValid) return;

	f.Text.assign(nBurnPitch / 4 * f.nHeight, 0xff000000);

	UINT8* pSaved = pBurnDraw;
	pBurnDraw = (UINT8*)&f.Text[0];
	NeoRenderText();
	pBurnDraw = pSaved;
	f.bText = true;
}

void NeoLayersExit()
{
	NeoLayersFrame = NeoLayerFrame();
	States.clear();
	bForget = true;
	nNeoLayersFallback = 0;
	std::vector<BuildLayer>().swap(Build);
	nBuildCount = 0;
}
