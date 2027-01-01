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

float Luma(vec4 c) { return dot(c.rgb, vec3(0.299, 0.587, 0.114)) + c.a; }
float At(vec2 p, vec4 w) { return dot(textureLod(tSource, p, 0.0), w); }
float EndLuma(vec4 c) { return dot(c.rgb, vec3(0.299, 0.587, 0.114)) + c.a; }

// What to blend pixel p with, along its edge with p + side: the colour its own line has where the edge stops if
// that's an in-between shade (artwork antialiased by hand), or else the other side of the edge
vec4 EndColor(sampler2D t, ivec2 p, ivec2 side) {
	ivec2 m = textureSize(t, 0) - 1, dir = abs(side.yx);
	vec4 other = texelFetch(t, clamp(p + side, ivec2(0), m), 0);
	vec4 own = texelFetch(t, p, 0);
	if (abs(own.a - other.a) > 0.1) return other;	// the outline: no colour is halfway to nothing
	float a = EndLuma(own), d = EndLuma(other) - a;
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
float EdgeSearch(vec2 pos, float lM, float lOther, float gMin, vec2 across, vec2 along, vec4 w) {
	float g = abs(lOther - lM);
	if (g < gMin) return 0.0;
	float grad = g * 0.25, lEdge = 0.5 * (lOther + lM);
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

// The outline of a layer is an edge in its mask. The colours along it change, and would end the search too early
float EdgeOffset(vec2 pos, vec4 cM, vec4 cOther, float gMin, vec2 across, vec2 along) {
	float f = EdgeSearch(pos, Luma(cM), Luma(cOther), gMin, across, along, vec4(0.299, 0.587, 0.114, 1.0));
	if (abs(cM.a - cOther.a) > 0.1) f = max(f, EdgeSearch(pos, cM.a, cOther.a, 0.0, across, along, vec4(0.0, 0.0, 0.0, 1.0)));
	return f;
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
	float lM = Luma(M), lN = Luma(N), lS = Luma(S), lW = Luma(W), lE = Luma(E);
	float hi = max(lM, max(max(lN, lS), max(lW, lE)));
	float lo = min(lM, min(min(lN, lS), min(lW, lE)));
	float range = hi - lo;
	if (range < max(0.0312, 0.125 * clamp(hi - 1.0, 0.0, 1.0))) { oColor = M; return; }

	float lNW = Luma(P(-1,-1)), lNE = Luma(P(1,-1)), lSW = Luma(P(-1,1)), lSE = Luma(P(1,1));
	float eH = abs(lNW + lSW - 2.0 * lW) + 2.0 * abs(lN + lS - 2.0 * lM) + abs(lNE + lSE - 2.0 * lE);
	float eV = abs(lNW + lNE - 2.0 * lN) + 2.0 * abs(lW + lE - 2.0 * lM) + abs(lSW + lSE - 2.0 * lS);
	bool horz = eH >= eV;
	bool first = horz ? abs(lN - lM) >= abs(lS - lM) : abs(lW - lM) >= abs(lE - lM);

	vec2 px = 1.0 / vec2(m + 1), pos = gl_FragCoord.xy * px, X = vec2(px.x, 0.0), Y = vec2(0.0, px.y);
	vec2 across = (horz ? Y : X) * (first ? -1.0 : 1.0);

	// blend isolated pixels
	float avg = (2.0 * (lN + lS + lW + lE) + lNW + lNE + lSW + lSE) / 12.0;
	float sub = smoothstep(0.0, 1.0, clamp(abs(avg - lM) / range, 0.0, 1.0));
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
	vec4 own = texelFetch(t, p, 0);
	if (abs(own.a - other.a) > 0.1) return other;	// the outline: no colour is halfway to nothing
	float a = EndLuma(own), d = EndLuma(other) - a;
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
