#ifndef NEO_FRAMEGEN_H
#define NEO_FRAMEGEN_H

// Frame generation without motion vectors: block matching between two pictures, from the coarsest level to the finest,
// then each pixel picks the motion that agrees best on both sides.
//
// GLSL port of FlowScale's (https://github.com/ForetSereine/flowscale-improved), changed for pixel art: motion is in
// whole native pixels, with a last pass at full resolution, so the generated picture is as sharp as the others
//
// MIT License
//
// Copyright (c) 2026 FlowScale contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#define NEO_FRAMEGEN_CELL	8

// brightness, also halves the size
static const char NeoPsLuma[] = R"GLSL(
uniform sampler2D tSource;
uniform vec2 uSize;
out vec4 oColor;
void main() {
	oColor = vec4(dot(textureLod(tSource, gl_FragCoord.xy / uSize, 0.0).rgb, vec3(0.2126, 0.7152, 0.0722)));
}
)GLSL";

// One texel per cell (twice the size at the coarsest level): where its picture was in the previous frame, in native pixels
static const char NeoPsFlow[] = R"GLSL(
uniform sampler2D tPrevY, tCurY, tFlow;
uniform int uLevel;		// native pixels per texel: 4, 2, 1
uniform ivec2 uRadius;
out vec4 oColor;

const int CELL = 8;

float Sad(ivec2 c, ivec2 d, int b, ivec2 m) {
	float s = 0.0;
	for (int y = -b; y < b; y++) for (int x = -b; x < b; x++) {
		ivec2 p = c + ivec2(x, y);
		s += abs(texelFetch(tPrevY, clamp(p + d, ivec2(0), m), 0).r - texelFetch(tCurY, clamp(p, ivec2(0), m), 0).r);
	}
	return s / float(4 * b * b);
}

void main() {
	ivec2 cell = ivec2(gl_FragCoord.xy), m = textureSize(tCurY, 0) - 1;
	int size = uLevel == 4 ? CELL * 2 : CELL;
	ivec2 c = (cell * size + size / 2) / uLevel, best = ivec2(0);
	int b = uLevel == 4 ? 2 : uLevel == 2 ? 3 : 4;
	float bias = 0.00005 * float(uLevel);	// only breaks ties
	float cost = Sad(c, best, b, m);

	if (uLevel == 4) {
		for (int y = -uRadius.y; y <= uRadius.y; y++) for (int x = -uRadius.x; x <= uRadius.x; x++) {
			float s = Sad(c, ivec2(x, y), b, m) + bias * float(abs(x) + abs(y));
			if (s < cost) { cost = s; best = ivec2(x, y); }
		}
	} else {
		// the cells around have the right motion for small objects
		ivec2 g = textureSize(tFlow, 0) - 1;
		ivec2 at = uLevel == 2 ? cell / 2 : cell, own = ivec2(0);
		for (int n = 0; n < 9; n++) {
			ivec2 o = ivec2((n + 4) % 9 % 3 - 1, (n + 4) % 9 / 3 - 1);	// this cell first
			ivec2 f = ivec2(round(texelFetch(tFlow, clamp(at + o, ivec2(0), g), 0).xy * 255.0)) - 128;
			ivec2 seed = f / uLevel;
			if (n == 0) own = seed;
			else if (seed == best || all(lessThanEqual(abs(seed - own), uRadius))) continue;	// already tried
			ivec2 r = (n == 0) ? uRadius : ivec2(0);
			for (int y = -r.y; y <= r.y; y++) for (int x = -r.x; x <= r.x; x++) {
				ivec2 d = seed + ivec2(x, y);
				float s = Sad(c, d, b, m) + bias * float(abs(d.x) + abs(d.y));
				if (s < cost) { cost = s; best = d; }
			}
		}
	}
	oColor = vec4(vec2(clamp(best * uLevel, ivec2(-127), ivec2(127)) + 128) / 255.0, 0.0, 1.0);
}
)GLSL";

// The picture halfway between the two
static const char NeoPsHalfway[] = R"GLSL(
uniform sampler2D tPrev, tCur, tPrevY, tCurY, tFlow;
uniform int uScale;
out vec4 oColor;

const int CELL = 8;
const ivec2 kTaps[9] = ivec2[9](ivec2(0), ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1), ivec2(2, 0), ivec2(-2, 0), ivec2(0, 2), ivec2(0, -2));

bool Outside(ivec2 p, ivec2 m) { return any(lessThan(p, ivec2(0))) || any(greaterThan(p, m)); }

float Cost(ivec2 p, ivec2 f, ivec2 m) {
	ivec2 a = p + f / 2, b = a - f;
	float s = 0.0005 * float(abs(f.x) + abs(f.y));
	if (Outside(a, m) || Outside(b, m)) return s + 0.4;	// nothing to compare with
	for (int i = 0; i < 9; i++) {
		s += abs(texelFetch(tPrevY, clamp(a + kTaps[i], ivec2(0), m), 0).r - texelFetch(tCurY, clamp(b + kTaps[i], ivec2(0), m), 0).r);
	}
	return s;
}

void main() {
	ivec2 o = ivec2(gl_FragCoord.xy), p = o / uScale, m = textureSize(tCurY, 0) - 1, g = textureSize(tFlow, 0) - 1;
	ivec2 best = ivec2(0);
	float cost = Cost(p, best, m);
	ivec2 last = best;
	for (int n = 4; n < 13 && cost > 0.04; n++) {	// this cell first
		ivec2 f = ivec2(round(texelFetch(tFlow, clamp(p / CELL + ivec2(n % 9 % 3 - 1, n % 9 / 3 - 1), ivec2(0), g), 0).xy * 255.0)) - 128;
		if (f == best || f == last || f == ivec2(0)) continue;
		last = f;
		float s = Cost(p, f, m);
		if (s < cost) { cost = s; best = f; }
	}

	ivec2 f = best * uScale, a = o + f / 2, b = a - f, M = textureSize(tCur, 0) - 1;
	vec4 A = texelFetch(tPrev, clamp(a, ivec2(0), M), 0), B = texelFetch(tCur, clamp(b, ivec2(0), M), 0);
	if (Outside(b, M)) oColor = A;
	else if (Outside(a, M)) oColor = B;
	else {
		// where they still differ, something was hidden in one of them
		vec3 d = abs(A.rgb - B.rgb);
		oColor = mix(B, A, 0.5 * exp(-max(d.r, max(d.g, d.b)) * 100.0));
	}
	oColor.a = 1.0;
}
)GLSL";

#endif
