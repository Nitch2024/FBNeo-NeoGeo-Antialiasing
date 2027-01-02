// Shaders of the Neo Geo layer renderer (GLSL 3.30). Colours are premultiplied by alpha everywhere.
// Row 0 of every texture is the top line.

// Put in front of every pixel shader. uLinear: 1 = the result is blended or stored as light (the target converts it),
// 2 = mix colours as light. Textures always hold the colours of the game, which are brighter than the light they stand for
static const char NeoPsLinear[] = R"GLSL(
uniform int uLinear;
vec3 ToLight(vec3 c) { return mix(c / 12.92, pow((max(c, 0.0) + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); }
vec3 FromLight(vec3 c) { return mix(c * 12.92, 1.055 * pow(max(c, 0.0), vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c)); }
vec4 Light(vec4 c) { return c.a > 0.0 ? vec4(ToLight(c.rgb / c.a) * c.a, c.a) : vec4(0.0); }
vec4 MixIn(vec4 c) { return (uLinear & 2) != 0 ? Light(c) : c; }
vec4 MixOut(vec4 c) { return (uLinear & 2) == 0 ? c : c.a > 0.0 ? vec4(FromLight(min(c.rgb / c.a, 1.0)) * c.a, c.a) : vec4(0.0); }
vec4 Result(vec4 c) { return (uLinear & 1) != 0 ? Light(c) : c; }
)GLSL";

static const char NeoVsQuad[] = R"GLSL(
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aSrc;
layout(location = 2) in vec4 aQuad;
layout(location = 3) in vec3 aLine;
uniform vec2 uSize;
out vec2 vSrc;
flat out ivec4 vQuad;
flat out ivec3 vLine;
void main() {
	vSrc = aSrc;
	vQuad = ivec4(aQuad);
	vLine = ivec3(aLine);
	gl_Position = vec4(aPos / uSize * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

#define NEO_FULLSCREEN \
	"const vec2 kPos[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));\n"

static const char NeoVsFull[] = NEO_FULLSCREEN R"GLSL(
void main() { gl_Position = vec4(kPos[gl_VertexID], 0.0, 1.0); }
)GLSL";

// indices -> colours
static const char NeoPsPalettize[] = R"GLSL(
uniform usampler2D tSource;
uniform sampler2D tPalette;
uniform int uBorrow;
flat in ivec4 vQuad;
out vec4 oColor;
void main() {
	uint t = texelFetch(tSource, ivec2(gl_FragCoord.xy), 0).r;
	if ((t & 15u) == 0u || (uBorrow == 0 && (t & 0x4000u) != 0u)) { oColor = vec4(0.0); return; }
	uint o = (t >> 12) & 3u;
	float a = (o == 0u) ? 1.0 : (o == 1u) ? 192.0 / 255.0 : 128.0 / 255.0;
	oColor = vec4(texelFetch(tPalette, ivec2(int(t & 4095u), vQuad.x), 0).rgb * a, a);
}
)GLSL";

// FXAA, following the steps of Timothy Lottes' FXAA 3.11 quality version. Alpha is part of the brightness:
// the outline of a layer is an edge too, even when the layer is black
static const char NeoPsFxaa[] = R"GLSL(
uniform sampler2D tSource;
uniform usampler2D tIndex;
uniform int uEnds, uThin, uBorrow;
out vec4 oColor;

const int kSteps = 12;
const float kStep[kSteps] = float[kSteps](1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 2.0, 2.0, 2.0, 2.0);
const float kSubpix = 0.5;

// Like SMAA's colour edges, with alpha: the channel that changes the most counts
float Most(vec4 d) { d = abs(d); return max(max(d.r, d.g), max(d.b, d.a)); }
float At(vec2 p, vec4 w) { return dot(textureLod(tSource, p, 0.0), w); }
float EndLuma(vec4 c) { return dot(c.rgb, vec3(0.299, 0.587, 0.114)) + c.a; }

// What to blend pixel p with, along its edge with p + side: the colour its own line has where the edge stops if
// that's an in-between shade (artwork antialiased by hand), or else the other side of the edge
vec4 EndColor(sampler2D t, ivec2 p, ivec2 side) {
	ivec2 m = textureSize(t, 0) - 1, dir = abs(side.yx);
	vec4 other = texelFetch(t, clamp(p + side, ivec2(0), m), 0);
	float a = EndLuma(texelFetch(t, p, 0)), d = EndLuma(other) - a;
	if (abs(d) < 0.03) return other;
	for (int k = 1; k <= 16; k++) {
		bool found = false;
		for (int s = -1; s <= 1; s += 2) {
			ivec2 q = p + dir * k * s;
			vec4 c = texelFetch(t, clamp(q, ivec2(0), m), 0);
			float x = (EndLuma(c) - a) / d;
			float y = (EndLuma(texelFetch(t, clamp(q + side, ivec2(0), m), 0)) - a) / d;
			if (abs((x + y) * 0.5 - 0.5) < 0.1) continue;
			if (x > 0.08 && x < 0.92) return c;
			found = true;
		}
		if (found) break;
	}
	return other;
}

// How much of the pixel across the edge to blend in, from the distance to the ends of that edge
float EdgeOffset(vec2 pos, vec4 cM, vec4 cOther, float gMin, vec2 across, vec2 along) {
	vec4 d = abs(cOther - cM);
	float g = Most(d);
	if (g < gMin || g == 0.0) return 0.0;
	// follow the edge in the channel it's the strongest in, always alpha for the outline of the layer
	vec4 w = d.a >= g ? vec4(0, 0, 0, 1) : d.g >= g ? vec4(0, 1, 0, 0) : d.r >= g ? vec4(1, 0, 0, 0) : vec4(0, 0, 1, 0);
	float lM = dot(cM, w), lEdge = 0.5 * (lM + dot(cOther, w)), grad = g * 0.25;
	vec2 e = pos + across * 0.5;
	float dA = 0.0, dB = 0.0, lA = 0.0, lB = 0.0;
	bool endA = false, endB = false;
	for (int k = 0; k < kSteps && !(endA && endB); k++) {
		if (!endA) { dA += kStep[k]; lA = At(e - along * dA, w) - lEdge; endA = abs(lA) >= grad; }
		if (!endB) { dB += kStep[k]; lB = At(e + along * dB, w) - lEdge; endB = abs(lB) >= grad; }
	}
	if ((((dA < dB) ? lA : lB) < 0.0) == (lM < lEdge)) return 0.0;
	return 0.5 - min(dA, dB) / (dA + dB);
}

vec4 Across(ivec2 i, ivec2 side) {
	return uEnds != 0 ? EndColor(tSource, i, side) : texelFetch(tSource, clamp(i + side, ivec2(0), textureSize(tSource, 0) - 1), 0);
}

void main() {
	ivec2 i = ivec2(gl_FragCoord.xy), m = textureSize(tSource, 0) - 1;
	if (uBorrow != 0 && (texelFetch(tIndex, i, 0).r & 0x4000u) != 0u) { oColor = vec4(0.0); return; }
	#define P(x, y) texelFetch(tSource, clamp(i + ivec2(x, y), ivec2(0), m), 0)
	vec4 M = P(0, 0);
	vec4 N = P(0,-1), S = P(0,1), W = P(-1,0), E = P(1,0);
	vec4 hi = max(M, max(max(N, S), max(W, E)));
	vec4 lo = min(M, min(min(N, S), min(W, E)));
	float range = Most(hi - lo);
	if (range < max(0.0312, 0.125 * max(hi.r, max(hi.g, hi.b)))) { oColor = M; return; }

	vec4 NW = P(-1,-1), NE = P(1,-1), SW = P(-1,1), SE = P(1,1);
	float eH = Most(NW + SW - 2.0 * W) + 2.0 * Most(N + S - 2.0 * M) + Most(NE + SE - 2.0 * E);
	float eV = Most(NW + NE - 2.0 * N) + 2.0 * Most(W + E - 2.0 * M) + Most(SW + SE - 2.0 * S);
	bool horz = eH >= eV;
	bool first = horz ? Most(N - M) >= Most(S - M) : Most(W - M) >= Most(E - M);

	vec2 px = 1.0 / vec2(m + 1), pos = gl_FragCoord.xy * px, X = vec2(px.x, 0.0), Y = vec2(0.0, px.y);
	vec2 across = (horz ? Y : X) * (first ? -1.0 : 1.0);

	// blend isolated pixels
	vec4 avg = (2.0 * (N + S + W + E) + NW + NE + SW + SE) / 12.0;
	float sub = smoothstep(0.0, 1.0, clamp(Most(avg - M) / range, 0.0, 1.0));
	sub = sub * sub * kSubpix;

	vec2 o = vec2(0.0);
	if (uThin != 0) {
		// Artwork has outlines one pixel wide, with an edge on both sides: look at all four sides
		float gMin = range * 0.25;
		vec2 h = vec2(EdgeOffset(pos, M, N, gMin, -Y, X), EdgeOffset(pos, M, S, gMin, Y, X));
		vec2 v = vec2(EdgeOffset(pos, M, W, gMin, -X, Y), EdgeOffset(pos, M, E, gMin, X, Y));
		horz = max(h.x, h.y) >= max(v.x, v.y);
		o = horz ? h : v;
	} else {
		// Only the side with the strongest edge
		float f = EdgeOffset(pos, M, horz ? (first ? N : S) : (first ? W : E), 0.0, across, horz ? X : Y);
		o = first ? vec2(f, 0.0) : vec2(0.0, f);
	}

	if (max(o.x, o.y) > sub) {
		ivec2 d = horz ? ivec2(0, 1) : ivec2(1, 0);
		vec4 c = MixIn(M) * (1.0 - o.x - o.y);
		if (o.x > 0.0) c += o.x * MixIn(Across(i, -d));
		if (o.y > 0.0) c += o.y * MixIn(Across(i, d));
		oColor = MixOut(c);
	}
	else if ((uLinear & 2) != 0) {
		ivec2 d = (horz ? ivec2(0, 1) : ivec2(1, 0)) * (first ? -1 : 1);
		oColor = MixOut(mix(Light(M), Light(P(d.x, d.y)), sub));
	}
	else oColor = textureLod(tSource, pos + across * sub, 0.0);
}
)GLSL";

// SP512AA (https://github.com/Nitch2024/SP512AA), the ANTI-ALIAS button of Spectrum 512 (Atari ST, 1987) made faster and better:
// finds the stair-steps of edges and blends along them. Artwork already smoothed by hand and square corners are left alone.
// Here alpha is a fourth channel, as in the other filters: the outline of a layer is an edge too.
// It searches an edge map, made in three passes
#define NEO_SPECTRUM_EDGES \
	"const float kFaintest = 0.03;		// the faintest edge\n" \
	"const float kAdapt = 0.35;			// a neighbour matches if it differs by less than this part of the strongest local edge\n" \
	"float Most(vec4 d) { d = abs(d); return max(max(d.r, d.g), max(d.b, d.a)); }\n"

// Pass 1, the edge map: 1 = an edge between this pixel and the one on its right, 2 = between this pixel and the one below
static const char NeoPsSpectrumEdges[] = NEO_SPECTRUM_EDGES R"GLSL(
uniform sampler2D tSource;
out uint oEdges;
void main() {
	ivec2 i = ivec2(gl_FragCoord.xy), m = textureSize(tSource, 0) - 1;
	#define P(x, y) texelFetch(tSource, clamp(i + ivec2(x, y), ivec2(0), m), 0)
	vec4 M = P(0, 0);
	float r = Most(M - P(1, 0)), d = Most(M - P(0, 1)), l = Most(M - P(-1, 0)), u = Most(M - P(0, -1));
	float tol = max(kFaintest, kAdapt * max(max(r, l), max(d, u)));
	oEdges = (r > tol ? 1u : 0u) | (d > tol ? 2u : 0u);
}
)GLSL";

// Passes 2 and 3, the same map with 32 pixels in each number, along rows and along columns. Each place holds two numbers:
// first the edges across the line (where it stops), then the edges along it (below a row, on the right of a column)
static const char NeoPsSpectrumRows[] = R"GLSL(
uniform usampler2D tSource;
out uint oBits;
void main() {
	ivec2 i = ivec2(gl_FragCoord.xy), m = textureSize(tSource, 0) - 1;
	int x = (i.x >> 1) * 32, which = i.x & 1;
	oBits = 0u;
	for (int k = 0; k < 32; k++) oBits |= ((texelFetch(tSource, min(ivec2(x + k, i.y), m), 0).r >> which) & 1u) << k;
}
)GLSL";

static const char NeoPsSpectrumCols[] = R"GLSL(
uniform usampler2D tSource;
out uint oBits;
void main() {
	ivec2 i = ivec2(gl_FragCoord.xy), m = textureSize(tSource, 0) - 1;
	int y = (i.y >> 1) * 32, which = 1 - (i.y & 1);
	oBits = 0u;
	for (int k = 0; k < 32; k++) oBits |= ((texelFetch(tSource, min(ivec2(i.x, y + k), m), 0).r >> which) & 1u) << k;
}
)GLSL";

// Pass 4
static const char NeoPsSpectrum[] = NEO_SPECTRUM_EDGES R"GLSL(
uniform sampler2D tSource;
uniform usampler2D tIndex, tRows, tCols;
uniform int uBorrow;
out vec4 oColor;

const float kRange = 32.0;			// how far to follow an edge, each way: all the bits of a number. 9 in the original
const float kDiagonal = 1.0 / 6.0;	// average coverage of the pixels along a 45 degree edge

ivec2 iPos, iMax;
vec4 M;
float fTol;

vec4 Get(ivec2 o) { return texelFetch(tSource, clamp(iPos + o, ivec2(0), iMax), 0); }
bool Same(ivec2 o) { return Most(Get(o) - M) <= fTol; }

// Is c an in-between shade of a and b? Artwork smoothed by hand has these where an edge moves by a pixel
bool Shade(vec4 c, vec4 a, vec4 b) {
	vec4 v = b - a;
	float l = dot(v, v), p = dot(c - a, v);
	if (p <= 0.1 * l || p >= 0.9 * l) return false;
	return Most(c - a - v * (p / l)) < 0.2 * Most(v);
}

// Where our colour stops isn't always a stair-step: the edge turns a square corner there, or is already smooth.
// n: towards the other side of the edge, s: along it, k: steps to where our colour stops
bool NoStep(ivec2 n, ivec2 s, int k) {
	if (!Same(s * k - n) && !Same(s * k - n * 2)) return true;
	// without alpha: on the outline of a layer these shades are drawn for a black background
	const vec4 w = vec4(1.0, 1.0, 1.0, 0.0);
	vec4 a = M * w, b = Get(n) * w;
	return k > 1 && (Shade(Get(s * (k - 1)) * w, a, b) || Shade(Get(n + s * (k - 1)) * w, a, b));
}

uint Reverse(uint v) {
	v = ((v >> 1) & 0x55555555u) | ((v & 0x55555555u) << 1);
	v = ((v >> 2) & 0x33333333u) | ((v & 0x33333333u) << 2);
	v = ((v >> 4) & 0x0f0f0f0fu) | ((v & 0x0f0f0f0fu) << 4);
	v = ((v >> 8) & 0x00ff00ffu) | ((v & 0x00ff00ffu) << 8);
	return (v >> 16) | (v << 16);
}

// The place of the lowest bit, v isn't 0: a power of two as a float only has an exponent
int Lowest(uint v) { return int(floatBitsToUint(float(v & (~v + 1u))) >> 23) - 127; }

float Bright(vec4 c) { return dot(c.rgb, vec3(0.299, 0.587, 0.114)) + c.a; }

// Is c between a and b in brightness? As for the ends of the edges in FXAA and SMAA
bool Between(vec4 c, vec4 a, vec4 b) {
	float l = Bright(a), d = Bright(b) - l, x = Bright(c) - l;
	return abs(d) >= 0.03 && x * sign(d) > 0.08 * abs(d) && x * sign(d) < 0.92 * abs(d);
}

// 32 pixels each way from a pixel, one bit each: x = along the line, y = the other way.
// row: along a row or a column, line: which one, at: the place along it, which = 0: the edges across the line, 1: along it
uvec2 Bits(bool row, int line, int at, int which) {
	int i = (at >> 5) * 2 + which;
	uint a = 0u, b, c;
	if (row) {
		if (i >= 2) a = texelFetch(tRows, ivec2(i - 2, line), 0).r;
		b = texelFetch(tRows, ivec2(i, line), 0).r;
		c = texelFetch(tRows, ivec2(i + 2, line), 0).r;
	} else {
		if (i >= 2) a = texelFetch(tCols, ivec2(line, i - 2), 0).r;
		b = texelFetch(tCols, ivec2(line, i), 0).r;
		c = texelFetch(tCols, ivec2(line, i + 2), 0).r;
	}
	if (i < 2 && which == 1 && (b & 1u) != 0u) a = 0xffffffffu;		// outside: as at the border
	int s = at & 31, rest = 31 - s;
	uint ahead = (which == 0) ? (b >> s) | ((c << rest) << 1) : ((b >> s) >> 1) | (c << rest);
	return uvec2(ahead, Reverse(((b << rest) << 1) | (a >> s)));
}

uvec2 Bit(bvec2 b) { return uvec2(b.x ? 1u : 0u, b.y ? 1u : 0u); }

void main() {
	iPos = ivec2(gl_FragCoord.xy);
	iMax = textureSize(tSource, 0) - 1;
	if (uBorrow != 0 && (texelFetch(tIndex, iPos, 0).r & 0x4000u) != 0u) { oColor = vec4(0.0); return; }
	M = Get(ivec2(0));
	oColor = M;

	// Which direct neighbours match?
	vec4 cr = Get(ivec2(1, 0)), cd = Get(ivec2(0, 1)), cl = Get(ivec2(-1, 0)), cu = Get(ivec2(0, -1));
	float dr = Most(cr - M), dd = Most(cd - M), dl = Most(cl - M), du = Most(cu - M);
	fTol = max(kFaintest, kAdapt * max(max(dr, dl), max(dd, du)));
	bool r = dr <= fTol, d = dd <= fTol, l = dl <= fTol, u = du <= fTol;
	int matches = int(r) + int(d) + int(l) + int(u);
	if (matches == 4) return;
	if (Shade(M, cl, cr) || Shade(M, cu, cd)) return;		// drawn to smooth an edge

	bool upRight = Same(ivec2(1, -1)), downRight = Same(ivec2(1, 1)), downLeft = Same(ivec2(-1, 1)), upLeft = Same(ivec2(-1, -1));

	if (matches > 0) {
		bool thin = matches == 1 || (matches == 2 && r == l);		// line one pixel wide: it has an edge on both sides, n and -n
		ivec2 n;		// where the neighbour to blend in is
		if (thin) n = (r || l) ? ivec2(0, -1) : ivec2(1, 0);
		else if (matches == 3) n = !u ? ivec2(0, -1) : !l ? ivec2(-1, 0) : !d ? ivec2(0, 1) : ivec2(1, 0);
		// corners: a diagonal picks the edge
		else if (r && d) n = upRight ? ivec2(-1, 0) : ivec2(0, -1);
		else if (d && l) n = downRight ? ivec2(0, -1) : ivec2(1, 0);
		else if (l && u) n = downLeft ? ivec2(1, 0) : ivec2(0, 1);
		else n = upLeft ? ivec2(0, 1) : ivec2(-1, 0);
		if (matches == 2 && r != l) {
			// unless one of the two sides is a shade drawn at the end of the other edge: follow that edge
			vec4 h = r ? cl : cr, v = d ? cu : cd;
			if (Between(h, M, v)) n = ivec2(0, d ? -1 : 1);
			else if (Between(v, M, h)) n = ivec2(r ? -1 : 1, 0);
		}

		// Follow the edge both ways at once, to its nearest end. Each end either "drops" (our colour stops) or "rises"
		// (our colour appears across the edge). Only the pixels nearer a drop are blended, so the nearest end decides.
		// Both sides of a thin line drop at the same place, where the line stops
		bool horz = n.x == 0, first = n.x + n.y < 0;
		ivec2 dir = horz ? ivec2(1, 0) : ivec2(0, 1);
		// Does the next pixel match, along dir (x) and the other way (y)? own: on our line, across the edge towards n and -n
		bvec2 own = horz ? bvec2(r, l) : bvec2(d, u);
		bvec2 back = horz ? bvec2(upRight, upLeft) : bvec2(downLeft, upLeft);
		bvec2 fore = horz ? bvec2(downRight, downLeft) : bvec2(downRight, upRight);

		// The maps give 32 pixels each way at once. Bit 0 = one pixel away, already known from the colours.
		// stop: our colour stops there, openA and openB: it appears across the edge, towards n and -n
		int line = horz ? iPos.y : iPos.x, at = horz ? iPos.x : iPos.y;
		uvec2 stop = (Bits(horz, line, at, 0) & ~1u) | Bit(not(own));
		uvec2 openA = (~Bits(horz, first ? max(line - 1, 0) : line, at, 1) & ~1u) | Bit(first ? back : fore);
		uvec2 openB = uvec2(0u);
		if (thin) openB = (~Bits(horz, first ? line : max(line - 1, 0), at, 1) & ~1u) | Bit(first ? fore : back);

		uint ends = stop.x | stop.y;
		if (!thin) ends |= openA.x | openA.y;
		uint end = ends & (~ends + 1u), upto = end | (end - 1u);		// the nearest end's bit, and all bits up to it
		int k = Lowest(ends | 0x80000000u) + 1;
		own = bvec2((stop.x & end) == 0u, (stop.y & end) == 0u);
		// Rises before the line stops. (A thin line can also continue beside its end: at one pixel away that counts)
		uvec2 reach = ~(thin ? stop & ~1u : stop) & upto;
		bool useA = ends != 0u && ((openA.x & reach.x) | (openA.y & reach.y)) == 0u;
		bool useB = thin && ends != 0u && ((openB.x & reach.x) | (openB.y & reach.y)) == 0u;
		if (thin && k > 1 && own.x != own.y) {
			ivec2 e = (own.x ? -dir : dir) * k;
			useA = useA && !Same(e + n);
			useB = useB && !Same(e - n);
		}

		// (Stops both ways: the middle of the step, nothing to blend)
		if ((useA || useB) && own.x != own.y) {
			ivec2 s = own.x ? -dir : dir;
			if (useA) useA = !NoStep(n, s, k);
			if (useB) useB = !NoStep(-n, s, k);
			if (useA != useB) {				// both sides want it: leave the line alone
				if (useB) { n = -n; openA = openB; }
				// Then the other way, to the far end. What kind of end that is doesn't matter
				uint far = (own.x ? stop.x | openA.x : stop.y | openA.y) & ~upto;
				float fNear = float(k), fFar = float(Lowest(far | 0x80000000u) + 1);
				float share = (far != 0u) ? (fFar - fNear) * 0.5 / (fFar + fNear - 1.0) : (kRange - fNear + 0.5) * 0.5 / kRange;
				// Where the edge stops on an in-between shade, drawn to smooth it, blend towards that
				vec4 target = Get(n), e = Get(s * k);
				if (Between(e, M, target)) target = e;
				if (share > 0.0) { oColor = MixOut(mix(MixIn(M), MixIn(target), share)); return; }
			}
		}
	}

	// 45 degree edges: every step is one pixel long
	if (matches == 2 && r != l) {			// staircase corner that continues both ways
		if ((r == d) ? (upRight && downLeft) : (upLeft && downRight))
			oColor = MixOut(mix(MixIn(M), (MixIn(r ? cl : cr) + MixIn(d ? cu : cd)) * 0.5, kDiagonal));
	}
	else if (matches == 0) {				// diagonal line one pixel wide, but not a dither pattern
		if ((upLeft && downRight) != (upRight && downLeft))
			oColor = MixOut(mix(MixIn(M), (MixIn(cr) + MixIn(cd) + MixIn(cl) + MixIn(cu)) * 0.25, kDiagonal));
	}
}
)GLSL";

// SMAA, appended to the reference code
static const char NeoVsSmaaEdges[] = NEO_FULLSCREEN R"GLSL(
out vec2 vTex; out vec4 vOffset[3];
void main() {
	gl_Position = vec4(kPos[gl_VertexID], 0.0, 1.0);
	vTex = kPos[gl_VertexID] * 0.5 + 0.5;
	SMAAEdgeDetectionVS(vTex, vOffset);
}
)GLSL";

// SMAAColorEdgeDetectionPS with alpha as a fourth channel: the outline of a layer is an edge too
static const char NeoPsSmaaEdges[] = R"GLSL(
uniform sampler2D tSource;
in vec2 vTex; in vec4 vOffset[3];
out vec4 oColor;
float Delta(vec4 a, vec4 b) { vec4 t = abs(a - b); return max(max(t.r, t.g), max(t.b, t.a)); }
void main() {
	vec4 C = texture(tSource, vTex);
	vec4 L = texture(tSource, vOffset[0].xy);
	vec4 T = texture(tSource, vOffset[0].zw);
	vec4 d;
	d.xy = vec2(Delta(C, L), Delta(C, T));
	vec2 e = step(vec2(SMAA_THRESHOLD), d.xy);
	if (e.x + e.y == 0.0) discard;
	d.zw = vec2(Delta(C, texture(tSource, vOffset[1].xy)), Delta(C, texture(tSource, vOffset[1].zw)));
	vec2 m = max(d.xy, d.zw);
	d.zw = vec2(Delta(L, texture(tSource, vOffset[2].xy)), Delta(T, texture(tSource, vOffset[2].zw)));
	m = max(m, d.zw);
	e *= step(max(m.x, m.y), SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * d.xy);
	oColor = vec4(e, 0.0, 0.0);
}
)GLSL";

static const char NeoVsSmaaWeights[] = NEO_FULLSCREEN R"GLSL(
out vec2 vTex; out vec2 vPix; out vec4 vOffset[3];
void main() {
	gl_Position = vec4(kPos[gl_VertexID], 0.0, 1.0);
	vTex = kPos[gl_VertexID] * 0.5 + 0.5;
	SMAABlendingWeightCalculationVS(vTex, vPix, vOffset);
}
)GLSL";

static const char NeoPsSmaaWeights[] = R"GLSL(
uniform sampler2D tSource; uniform sampler2D tArea; uniform sampler2D tSearch;
in vec2 vTex; in vec2 vPix; in vec4 vOffset[3];
out vec4 oColor;
void main() { oColor = SMAABlendingWeightCalculationPS(vTex, vPix, vOffset, tSource, tArea, tSearch, vec4(0.0)); }
)GLSL";

static const char NeoVsSmaaBlend[] = NEO_FULLSCREEN R"GLSL(
out vec2 vTex; out vec4 vOffset;
void main() {
	gl_Position = vec4(kPos[gl_VertexID], 0.0, 1.0);
	vTex = kPos[gl_VertexID] * 0.5 + 0.5;
	SMAANeighborhoodBlendingVS(vTex, vOffset);
}
)GLSL";

static const char NeoPsSmaaBlend[] = R"GLSL(
uniform sampler2D tSource; uniform sampler2D tBlend; uniform usampler2D tIndex; uniform int uEnds, uBorrow;
in vec2 vTex; in vec4 vOffset;
out vec4 oColor;
float EndLuma(vec4 c) { return dot(c.rgb, vec3(0.299, 0.587, 0.114)) + c.a; }

// What to blend pixel p with, along its edge with p + side: the colour its own line has where the edge stops if
// that's an in-between shade (artwork antialiased by hand), or else the other side of the edge
vec4 EndColor(sampler2D t, ivec2 p, ivec2 side) {
	ivec2 m = textureSize(t, 0) - 1, dir = abs(side.yx);
	vec4 other = texelFetch(t, clamp(p + side, ivec2(0), m), 0);
	float a = EndLuma(texelFetch(t, p, 0)), d = EndLuma(other) - a;
	if (abs(d) < 0.03) return other;
	for (int k = 1; k <= 16; k++) {
		bool found = false;
		for (int s = -1; s <= 1; s += 2) {
			ivec2 q = p + dir * k * s;
			vec4 c = texelFetch(t, clamp(q, ivec2(0), m), 0);
			float x = (EndLuma(c) - a) / d;
			float y = (EndLuma(texelFetch(t, clamp(q + side, ivec2(0), m), 0)) - a) / d;
			if (abs((x + y) * 0.5 - 0.5) < 0.1) continue;
			if (x > 0.08 && x < 0.92) return c;
			found = true;
		}
		if (found) break;
	}
	return other;
}

// SMAANeighborhoodBlendingPS, with the choice of the colour
void main() {
	if (uBorrow != 0 && (texelFetch(tIndex, ivec2(gl_FragCoord.xy), 0).r & 0x4000u) != 0u) { oColor = vec4(0.0); return; }
	if (uEnds == 0 && (uLinear & 2) == 0) { oColor = SMAANeighborhoodBlendingPS(vTex, vOffset, tSource, tBlend); return; }
	ivec2 p = ivec2(gl_FragCoord.xy), m = textureSize(tSource, 0) - 1;
	vec4 M = texelFetch(tSource, p, 0), own = texelFetch(tBlend, p, 0);
	float r = texelFetch(tBlend, min(p + ivec2(1, 0), m), 0).a, b = texelFetch(tBlend, min(p + ivec2(0, 1), m), 0).g;
	if (r + b + own.r + own.b < 1e-5) { oColor = M; return; }
	bool h = max(r, own.b) > max(b, own.r);
	vec2 w = h ? vec2(r, own.b) : vec2(b, own.r);
	ivec2 d = h ? ivec2(1, 0) : ivec2(0, 1);
	vec4 c = vec4(0.0);
	if (w.x > 0.0) c += w.x * mix(MixIn(M), MixIn(uEnds != 0 ? EndColor(tSource, p, d) : texelFetch(tSource, clamp(p + d, ivec2(0), m), 0)), w.x);
	if (w.y > 0.0) c += w.y * mix(MixIn(M), MixIn(uEnds != 0 ? EndColor(tSource, p, -d) : texelFetch(tSource, clamp(p - d, ivec2(0), m), 0)), w.y);
	oColor = MixOut(c / (w.x + w.y));
}
)GLSL";

// Hardware scaling: drop the same lines and columns as the Neo Geo, repeat pixels to reach the output resolution
static const char NeoPsPick[] = R"GLSL(
uniform sampler2D tSource;
uniform usampler2D tZoom;
uniform int uScale;
uniform int uZoom;
uniform vec4 uTint;
flat in ivec4 vQuad;
flat in ivec3 vLine;
out vec4 oColor;
void main() {
	ivec2 p = ivec2(gl_FragCoord.xy) / uScale - vQuad.xy;
	int w = vLine.z + 1;
	int u = p.x / w * 16 + int(texelFetch(tZoom, ivec2(p.x % w, 256 + vLine.z), 0).r);
	int v = (vLine.y != 0) ? 0 : (uZoom == 255) ? p.y : int(texelFetch(tZoom, ivec2(p.y + vLine.x, uZoom), 0).r);
	oColor = texelFetch(tSource, vQuad.zw + ivec2(u, v), 0);
	oColor.rgb = mix(oColor.rgb, uTint.rgb * oColor.a, uTint.a);
	oColor = Result(oColor);
}
)GLSL";

// FSR1 EASU and RCAS, from AMD FidelityFX Super Resolution 1.0, changed to filter alpha and to read any part of a texture
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
// documentation files(the "Software"), to deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and / or sell copies of the Software, and to
// permit persons to whom the Software is furnished to do so, subject to the following conditions :
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
// Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
// WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
// OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
static const char NeoPsEasu[] = R"GLSL(
uniform sampler2D tSource;
uniform vec2 uRatio;	// source texels per output pixel (x: for a one pixel wide strip)
flat in ivec3 vLine;
uniform vec4 uTint;
in vec2 vSrc;
out vec4 oColor;

float Luma(vec4 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }

void Tap(inout vec4 aC, inout float aW, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec4 c) {
	vec2 v = vec2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len;
	float d2 = min(dot(v, v), clp);
	float wB = 2.0 / 5.0 * d2 - 1.0;
	float wA = lob * d2 - 1.0;
	wB *= wB;
	wA *= wA;
	wB = 25.0 / 16.0 * wB - (25.0 / 16.0 - 1.0);
	float w = wB * wA;
	aC += c * w;
	aW += w;
}

void Set(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE) {
	vec2 d = vec2(lD - lB, lE - lA);
	vec2 m = max(abs(vec2(lD, lE) - lC), abs(lC - vec2(lB, lA)));
	vec2 l = clamp(abs(d) / max(m, vec2(1.0 / 32768.0)), 0.0, 1.0);
	dir += d * w;
	len += dot(l * l, vec2(w));
}

vec4 Easu(vec2 pos) {
	vec2 pp = pos - 0.5;
	vec2 fp = floor(pp);
	pp -= fp;
	ivec2 i = ivec2(fp);
	//    b c
	//  e f g h
	//  i j k l
	//    n o
	// a repeated line has nothing above or below it
	int m = (vLine.y != 0) ? 0 : 1;
	ivec2 mx = textureSize(tSource, 0) - 1;
	#define T(x, y) texelFetch(tSource, clamp(i + ivec2(x, (y) * m), ivec2(0), mx), 0)
	vec4 b = T(0,-1), c = T(1,-1);
	vec4 e = T(-1,0), f = T(0,0), g = T(1,0), h = T(2,0);
	vec4 ii = T(-1,1), j = T(0,1), k = T(1,1), l = T(2,1);
	vec4 n = T(0,2), o = T(1,2);
	float bL = Luma(b), cL = Luma(c), eL = Luma(e), fL = Luma(f), gL = Luma(g), hL = Luma(h);
	float iL = Luma(ii), jL = Luma(j), kL = Luma(k), lL = Luma(l), nL = Luma(n), oL = Luma(o);

	vec2 dir = vec2(0.0);
	float len = 0.0;
	Set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
	Set(dir, len,        pp.x  * (1.0 - pp.y), cL, fL, gL, hL, kL);
	Set(dir, len, (1.0 - pp.x) *        pp.y , fL, iL, jL, kL, nL);
	Set(dir, len,        pp.x  *        pp.y , gL, jL, kL, lL, oL);

	float dirR = dot(dir, dir);
	dir = (dirR < 1.0 / 32768.0) ? vec2(1.0, 0.0) : dir * inversesqrt(dirR);
	len *= 0.5;
	len *= len;
	float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
	vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
	float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
	float clp = 1.0 / lob;

	vec4 min4 = min(min(f, g), min(j, k)), max4 = max(max(f, g), max(j, k));
	vec4 aC = vec4(0.0);
	float aW = 0.0;
	Tap(aC, aW, vec2( 0.0,-1.0) - pp, dir, len2, lob, clp, b);
	Tap(aC, aW, vec2( 1.0,-1.0) - pp, dir, len2, lob, clp, c);
	Tap(aC, aW, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, ii);
	Tap(aC, aW, vec2( 0.0, 1.0) - pp, dir, len2, lob, clp, j);
	Tap(aC, aW, vec2( 0.0, 0.0) - pp, dir, len2, lob, clp, f);
	Tap(aC, aW, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, e);
	Tap(aC, aW, vec2( 1.0, 1.0) - pp, dir, len2, lob, clp, k);
	Tap(aC, aW, vec2( 2.0, 1.0) - pp, dir, len2, lob, clp, l);
	Tap(aC, aW, vec2( 2.0, 0.0) - pp, dir, len2, lob, clp, h);
	Tap(aC, aW, vec2( 1.0, 0.0) - pp, dir, len2, lob, clp, g);
	Tap(aC, aW, vec2( 1.0, 2.0) - pp, dir, len2, lob, clp, o);
	Tap(aC, aW, vec2( 0.0, 2.0) - pp, dir, len2, lob, clp, n);
	return clamp(aC / aW, min4, max4);
}

// The colour between four texels, mixed as light. p: texels
vec4 LightAt(vec2 p) {
	p -= 0.5;
	vec2 b = floor(p), t = p - b;
	ivec2 i = ivec2(b), mx = textureSize(tSource, 0) - 1;
	vec4 c = vec4(0.0);
	for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) {
		float w = (x == 0 ? 1.0 - t.x : t.x) * (y == 0 ? 1.0 - t.y : t.y);
		if (w > 0.001) c += w * Light(texelFetch(tSource, clamp(i + ivec2(x, y), ivec2(0), mx), 0));
	}
	return c;
}

void main() {
	vec2 r = vec2(uRatio.x / float(vLine.z + 1), uRatio.y);
	ivec2 n = clamp(ivec2(ceil(r - 0.001)), ivec2(1), ivec2(8));
	vec4 c;
	if (n.x * n.y == 1) {
		c = Easu(vSrc);
	} else {
		// EASU is an upscaler: when several texels end in one pixel, average all of them instead
		vec2 s = 1.0 / vec2(textureSize(tSource, 0));
		c = vec4(0.0);
		for (int y = 0; y < n.y; y++) {
			for (int x = 0; x < n.x; x++) {
				vec2 p = vSrc + ((vec2(x, y) + 0.5) / vec2(n) - 0.5) * r;
				c += (uLinear & 2) != 0 ? LightAt(p) : textureLod(tSource, p * s, 0.0);
			}
		}
		c = MixOut(c / float(n.x * n.y));
	}
	c.rgb = min(c.rgb, vec3(c.a));
	c.rgb = mix(c.rgb, uTint.rgb * c.a, uTint.a);
	oColor = Result(c);
}
)GLSL";

static const char NeoPsRcas[] = R"GLSL(
uniform sampler2D tSource;
uniform float uSharp;
out vec4 oColor;
void main() {
	ivec2 p = ivec2(gl_FragCoord.xy), m = textureSize(tSource, 0) - 1;
	vec4 b = texelFetch(tSource, clamp(p + ivec2( 0,-1), ivec2(0), m), 0);
	vec4 d = texelFetch(tSource, clamp(p + ivec2(-1, 0), ivec2(0), m), 0);
	vec4 e = texelFetch(tSource, p, 0);
	vec4 f = texelFetch(tSource, clamp(p + ivec2( 1, 0), ivec2(0), m), 0);
	vec4 h = texelFetch(tSource, clamp(p + ivec2( 0, 1), ivec2(0), m), 0);
	vec4 mn4 = min(min(b, d), min(f, h)), mx4 = max(max(b, d), max(f, h));
	vec3 hitMin = min(mn4.rgb, e.rgb) / max(4.0 * mx4.rgb, vec3(1e-5));
	vec3 hitMax = (1.0 - max(mx4.rgb, e.rgb)) / min(4.0 * mn4.rgb - 4.0, vec3(-1e-5));
	vec3 l = max(-hitMin, hitMax);
	float lobe = max(-(0.25 - 1.0 / 16.0), min(max(max(l.r, l.g), l.b), 0.0)) * uSharp;
	vec4 c = (lobe * (b + d + h + f) + e) / (4.0 * lobe + 1.0);
	// colours are premultiplied: they have to follow when alpha is limited, or outlines get darker
	float a = clamp(c.a, min(mn4.a, e.a), max(mx4.a, e.a));
	if (e.a > 0.0) c.rgb += e.rgb / e.a * (a - c.a);
	c.a = a;
	c.rgb = clamp(c.rgb, vec3(0.0), vec3(c.a));
	oColor = Result(c);
}
)GLSL";

static const char NeoPsImage[] = R"GLSL(
uniform sampler2D tSource;
uniform int uScale;
out vec4 oColor;
void main() {
	vec4 c = texelFetch(tSource, ivec2(gl_FragCoord.xy) / uScale, 0);
	oColor = (c.a > 0.0) ? vec4(0.0) : vec4(c.rgb, 1.0);
}
)GLSL";

static const char NeoPsOut[] = R"GLSL(
uniform sampler2D tSource;
uniform int uFlip;	// the last line, -1: as is
out vec4 oColor;
void main()
{
	ivec2 p = ivec2(gl_FragCoord.xy);
	oColor = vec4(texelFetch(tSource, ivec2(p.x, uFlip < 0 ? p.y : uFlip - p.y), 0).rgb, 1.0);
	if ((uLinear & 1) != 0) oColor.rgb = FromLight(oColor.rgb);	// reading Canvas gives light
}
)GLSL";
