#ifdef NEO_LAYER_RENDERER

#include "burnint.h"
#include "neogeo.h"
#include "neo_layers.h"
#include "retro_common.h"
#include "retro_neo_gl.h"
#include "neo_gl/smaa_data.h"
#include "neo_gl/shaders.h"
#include "neo_gl/framegen.h"

#ifdef _WIN32
 #define WIN32_LEAN_AND_MEAN
 #include <windows.h>
#endif
#include <GL/glcorearb.h>

#include <math.h>
#include <algorithm>
#include <string>
#include <vector>

NeoGLOptions NeoGLOpt = { false, 1, NEO_AA_FXAA, 4, true, true, true, NEO_FSR_ALL, NEO_UI_AA, 0.2f, false };

#define GL_FUNCS(F) \
	F(PFNGLACTIVETEXTUREPROC, ActiveTexture) \
	F(PFNGLATTACHSHADERPROC, AttachShader) \
	F(PFNGLBINDATTRIBLOCATIONPROC, BindAttribLocation) \
	F(PFNGLBINDBUFFERPROC, BindBuffer) \
	F(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
	F(PFNGLBINDSAMPLERPROC, BindSampler) \
	F(PFNGLBINDTEXTUREPROC, BindTexture) \
	F(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
	F(PFNGLBLENDEQUATIONPROC, BlendEquation) \
	F(PFNGLBLENDFUNCPROC, BlendFunc) \
	F(PFNGLBUFFERDATAPROC, BufferData) \
	F(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) \
	F(PFNGLCLEARPROC, Clear) \
	F(PFNGLCLEARCOLORPROC, ClearColor) \
	F(PFNGLCOLORMASKPROC, ColorMask) \
	F(PFNGLCOMPILESHADERPROC, CompileShader) \
	F(PFNGLCREATEPROGRAMPROC, CreateProgram) \
	F(PFNGLCREATESHADERPROC, CreateShader) \
	F(PFNGLDELETEBUFFERSPROC, DeleteBuffers) \
	F(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers) \
	F(PFNGLDELETEPROGRAMPROC, DeleteProgram) \
	F(PFNGLDELETESHADERPROC, DeleteShader) \
	F(PFNGLDELETETEXTURESPROC, DeleteTextures) \
	F(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays) \
	F(PFNGLDISABLEPROC, Disable) \
	F(PFNGLDRAWARRAYSPROC, DrawArrays) \
	F(PFNGLENABLEPROC, Enable) \
	F(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
	F(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) \
	F(PFNGLGENBUFFERSPROC, GenBuffers) \
	F(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) \
	F(PFNGLGENTEXTURESPROC, GenTextures) \
	F(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) \
	F(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog) \
	F(PFNGLGETPROGRAMIVPROC, GetProgramiv) \
	F(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) \
	F(PFNGLGETSHADERIVPROC, GetShaderiv) \
	F(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
	F(PFNGLLINKPROGRAMPROC, LinkProgram) \
	F(PFNGLPIXELSTOREIPROC, PixelStorei) \
	F(PFNGLSCISSORPROC, Scissor) \
	F(PFNGLSHADERSOURCEPROC, ShaderSource) \
	F(PFNGLTEXIMAGE2DPROC, TexImage2D) \
	F(PFNGLTEXPARAMETERIPROC, TexParameteri) \
	F(PFNGLTEXSUBIMAGE2DPROC, TexSubImage2D) \
	F(PFNGLUNIFORM1IPROC, Uniform1i) \
	F(PFNGLUNIFORM1FPROC, Uniform1f) \
	F(PFNGLUNIFORM2FPROC, Uniform2f) \
	F(PFNGLUNIFORM2IPROC, Uniform2i) \
	F(PFNGLUNIFORM4FPROC, Uniform4f) \
	F(PFNGLUSEPROGRAMPROC, UseProgram) \
	F(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) \
	F(PFNGLVIEWPORTPROC, Viewport)

static struct {
#define F(type, name) type name;
	GL_FUNCS(F)
#undef F
} gl;

struct Target { GLuint nTex, nFbo; int w, h; };

static const int NEO_UNITS = 14;		// texture units in use

struct Program {
	GLuint nId;
	GLint uSize, uMetrics, uRatio, uScale, uZoom, uSharp, uTint, uFlip, uEnds, uThin, uBorrow, uLevel, uRadius, uLinear;
};

struct Vertex {
	float x, y;				// output pixels, or atlas texels
	float u, v;				// atlas texels
	float q[4];				// quad: screen x, y, atlas u, v
	float r[3];				// first line in the zoom table, line repeated, horizontal zoom
};

static retro_hw_render_callback hw;
static bool bRequested = false;
static bool bReady = false;
static int nBuiltSmaa = -1;
static bool bBuiltThin;

static GLuint nVao, nVbo;
static GLuint nTexIndex, nTexPalette, nTexZoom, nTexArea, nTexSearch, nTexImage;
static int nAtlasHeight, nPaletteRows, nImageW, nImageH;
static Target Color, Edges, Weights, Smooth;	// atlas sized
static Target UiColor, UiEdges, UiWeights, UiSmooth;	// native resolution
static Target Maps[2][3];						// Spectrum 512, for the atlas and the UI: edges, and 32 of them per texel along rows and columns
static Target Scratch, Frame;					// output sized
static Target Canvas;							// sRGB: the layers are blended as light there, then copied to Frame
static bool bDrawingUi;							// never linear: small letters would lose their dark borders
static const Target* pOnto = &Frame;			// where the layers and the texts go
static Target Last, Halfway, Final;			// frame generation: the previous frame, the generated one, with the fix layer
static Target Luma[2][3], Flow[3];				// native resolution and less, one texel per cell
static UINT64 nLastHash;
static bool bLastValid;

// what the textures hold
static bool bDone;								// a finished frame
static UINT32 nDoneSerial;
static UINT64 nDoneText;
static bool bDoneGen;							// Frame and Last are without the fix layer
static UINT64 nUiHeld;							// the text in UiSmooth
static std::vector<UINT32> LastText;
static UINT64 nLastText;
static NeoGLOptions DoneOpt;
static GLuint nDoneAtlas;
static Program pLuma, pFlow, pHalfway;
static Program pPalettize, pFxaa, pSpectrum, pMaps[3], pEdges, pWeights, pBlend, pPick, pEasu, pRcas, pImage, pOut;
static std::vector<Vertex> Vertices;

static GLuint Compile(GLenum nType, const std::string& sSource, const char* pszName)
{
	GLuint s = gl.CreateShader(nType);
	const char* p = sSource.c_str();
	gl.ShaderSource(s, 1, &p, NULL);
	gl.CompileShader(s);

	GLint ok = 0;
	gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char szLog[2048] = "";
		gl.GetShaderInfoLog(s, sizeof(szLog), NULL, szLog);
		log_cb(RETRO_LOG_ERROR, "[FBNeo] layer shader %s: %s\n", pszName, szLog);
		gl.DeleteShader(s);
		return 0;
	}
	return s;
}

static bool Build(Program& p, const char* pszName, const std::string& sVertex, const std::string& sFragment)
{
	const std::string sHeader = "#version 330 core\n";

	if (p.nId) gl.DeleteProgram(p.nId);
	memset(&p, 0, sizeof(p));

	GLuint v = Compile(GL_VERTEX_SHADER, sHeader + sVertex, pszName);
	GLuint f = Compile(GL_FRAGMENT_SHADER, sHeader + NeoPsLinear + sFragment, pszName);
	if (v && f) {
		p.nId = gl.CreateProgram();
		gl.AttachShader(p.nId, v);
		gl.AttachShader(p.nId, f);
		gl.BindAttribLocation(p.nId, 0, "aPos");
		gl.BindAttribLocation(p.nId, 1, "aSrc");
		gl.BindAttribLocation(p.nId, 2, "aQuad");
		gl.BindAttribLocation(p.nId, 3, "aLine");
		gl.LinkProgram(p.nId);
	}
	if (v) gl.DeleteShader(v);
	if (f) gl.DeleteShader(f);
	if (!p.nId) return false;

	GLint ok = 0;
	gl.GetProgramiv(p.nId, GL_LINK_STATUS, &ok);
	if (!ok) {
		char szLog[2048] = "";
		gl.GetProgramInfoLog(p.nId, sizeof(szLog), NULL, szLog);
		log_cb(RETRO_LOG_ERROR, "[FBNeo] layer program %s: %s\n", pszName, szLog);
		gl.DeleteProgram(p.nId);
		p.nId = 0;
		return false;
	}

	gl.UseProgram(p.nId);
	// texture units are fixed
	static const char* const pszUnits[] = { "tSource", "tBlend", "tArea", "tSearch", "tPalette", "tZoom", "tIndex",
		"tPrev", "tCur", "tPrevY", "tCurY", "tFlow", "tRows", "tCols" };
	for (int i = 0; i < NEO_UNITS; i++) {
		GLint u = gl.GetUniformLocation(p.nId, pszUnits[i]);
		if (u >= 0) gl.Uniform1i(u, i);
	}
	p.uSize    = gl.GetUniformLocation(p.nId, "uSize");
	p.uMetrics = gl.GetUniformLocation(p.nId, "uMetrics");
	p.uRatio   = gl.GetUniformLocation(p.nId, "uRatio");
	p.uScale   = gl.GetUniformLocation(p.nId, "uScale");
	p.uZoom    = gl.GetUniformLocation(p.nId, "uZoom");
	p.uSharp   = gl.GetUniformLocation(p.nId, "uSharp");
	p.uTint    = gl.GetUniformLocation(p.nId, "uTint");
	p.uFlip    = gl.GetUniformLocation(p.nId, "uFlip");
	p.uEnds    = gl.GetUniformLocation(p.nId, "uEnds");
	p.uThin    = gl.GetUniformLocation(p.nId, "uThin");
	p.uBorrow  = gl.GetUniformLocation(p.nId, "uBorrow");
	p.uLevel   = gl.GetUniformLocation(p.nId, "uLevel");
	p.uLinear  = gl.GetUniformLocation(p.nId, "uLinear");
	p.uRadius  = gl.GetUniformLocation(p.nId, "uRadius");
	return true;
}

static bool BuildSmaa(int nPreset, bool bThin)
{
	static const char* const pszPreset[] = { "LOW", "LOW", "MEDIUM", "HIGH", "ULTRA" };

	// Corner detection takes every step of an outline one pixel wide for a corner, and hardly smooths it
	std::string sLib = std::string("uniform vec4 uMetrics;\n#define SMAA_RT_METRICS uMetrics\n#define SMAA_GLSL_3\n")
		+ (bThin ? "#define SMAA_DISABLE_CORNER_DETECTION\n" : "") + "#define SMAA_PRESET_" + pszPreset[nPreset] + "\n";
	std::string sBody;
	for (size_t i = 0; i < sizeof(SmaaShaderSource) / sizeof(SmaaShaderSource[0]); i++) sBody += SmaaShaderSource[i];

	std::string sVs = sLib + "#define SMAA_INCLUDE_PS 0\n" + sBody;
	std::string sPs = sLib + "#define SMAA_INCLUDE_VS 0\n" + sBody;

	nBuiltSmaa = nPreset;
	bBuiltThin = bThin;
	return Build(pEdges,   "smaa edges",   sVs + NeoVsSmaaEdges,   sPs + NeoPsSmaaEdges)
		&& Build(pWeights, "smaa weights", sVs + NeoVsSmaaWeights, sPs + NeoPsSmaaWeights)
		&& Build(pBlend,   "smaa blend",   sVs + NeoVsSmaaBlend,   sPs + NeoPsSmaaBlend);
}

static GLuint NewTexture(GLenum nFilter)
{
	GLuint t;
	gl.GenTextures(1, &t);
	gl.BindTexture(GL_TEXTURE_2D, t);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nFilter);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nFilter);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	return t;
}

// nFormat: GL_R8UI or GL_R32UI for whole numbers
static bool SizeTarget(Target& t, int w, int h, GLenum nFormat = GL_RGBA8)
{
	if (t.nTex && t.w == w && t.h == h) return true;

	gl.ActiveTexture(GL_TEXTURE0);
	if (!t.nTex) {
		t.nTex = NewTexture(nFormat == GL_RGBA8 ? GL_LINEAR : GL_NEAREST);
		gl.GenFramebuffers(1, &t.nFbo);
	}
	gl.BindTexture(GL_TEXTURE_2D, t.nTex);
	if (&t == &Canvas) nFormat = GL_SRGB8_ALPHA8;
	const bool bWhole = (nFormat == GL_R8UI || nFormat == GL_R32UI);
	gl.TexImage2D(GL_TEXTURE_2D, 0, nFormat, w, h, 0, bWhole ? GL_RED_INTEGER : GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	gl.BindFramebuffer(GL_FRAMEBUFFER, t.nFbo);
	gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.nTex, 0);
	t.w = w;
	t.h = h;
	return gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static bool SizeAtlas(int nHeight)
{
	if (nHeight <= nAtlasHeight) return true;

	int h = nAtlasHeight ? nAtlasHeight : 1024;
	while (h < nHeight) h *= 2;

	gl.ActiveTexture(GL_TEXTURE0);
	gl.BindTexture(GL_TEXTURE_2D, nTexIndex);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R16UI, NEO_LAYER_ATLAS_WIDTH, h, 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, NULL);
	nAtlasHeight = h;
	return SizeTarget(Color, NEO_LAYER_ATLAS_WIDTH, h) && SizeTarget(Edges, NEO_LAYER_ATLAS_WIDTH, h)
		&& SizeTarget(Weights, NEO_LAYER_ATLAS_WIDTH, h) && SizeTarget(Smooth, NEO_LAYER_ATLAS_WIDTH, h);
}

static void ForgetObjects()
{
	bReady = false;
	nBuiltSmaa = -1;
	nVao = nVbo = 0;
	nTexIndex = nTexPalette = nTexZoom = nTexArea = nTexSearch = nTexImage = 0;
	nAtlasHeight = nPaletteRows = nImageW = nImageH = 0;
	Target* t[] = { &Color, &Edges, &Weights, &Smooth, &UiColor, &UiEdges, &UiWeights, &UiSmooth, &Scratch, &Frame, &Canvas };
	for (int i = 0; i < 11; i++) memset(t[i], 0, sizeof(Target));
	memset(&Last, 0, sizeof(Last));
	memset(&Halfway, 0, sizeof(Halfway));
	memset(&Final, 0, sizeof(Final));
	memset(Maps, 0, sizeof(Maps));
	memset(Luma, 0, sizeof(Luma));
	memset(Flow, 0, sizeof(Flow));
	bLastValid = bDone = false;
	Program* p[] = { &pPalettize, &pFxaa, &pSpectrum, &pMaps[0], &pMaps[1], &pMaps[2], &pEdges, &pWeights, &pBlend, &pPick, &pEasu, &pRcas, &pImage, &pOut };
	for (int i = 0; i < 14; i++) memset(p[i], 0, sizeof(Program));
}

static bool LoadFunctions()
{
#ifdef _WIN32
	HMODULE hGL = GetModuleHandleA("opengl32.dll");
#endif
	bool bOk = true;
#define F(type, name) \
	gl.name = (type)hw.get_proc_address("gl" #name); \
	F_FALLBACK(type, name) \
	if (!gl.name) { log_cb(RETRO_LOG_ERROR, "[FBNeo] gl" #name " is missing\n"); bOk = false; }
#ifdef _WIN32
	// OpenGL 1.1 functions are only exported by the dll
 #define F_FALLBACK(type, name) if (!gl.name && hGL) gl.name = (type)GetProcAddress(hGL, "gl" #name);
#else
 #define F_FALLBACK(type, name)
#endif
	GL_FUNCS(F)
#undef F_FALLBACK
#undef F
	return bOk;
}

// columns shown for each horizontal zoom factor, see PLOTLINE in neo_sprite_render.h
static const UINT16 nZoomColumns[16] = {
	0x0100, 0x0110, 0x1110, 0x1114, 0x5114, 0x5154, 0x5554, 0x5555,
	0x5755, 0x575d, 0xd75d, 0xd7dd, 0xf7dd, 0xf7df, 0xffdf, 0xffff
};

static void ContextReset()
{
	// the previous context is gone, and its objects with it
	ForgetObjects();
	if (!LoadFunctions()) return;

	gl.GenVertexArrays(1, &nVao);
	gl.BindVertexArray(nVao);
	gl.GenBuffers(1, &nVbo);
	gl.BindBuffer(GL_ARRAY_BUFFER, nVbo);
	const int n[] = { 2, 2, 4, 3 };
	size_t nOffset = 0;
	for (int i = 0; i < 4; i++) {
		gl.EnableVertexAttribArray(i);
		gl.VertexAttribPointer(i, n[i], GL_FLOAT, GL_FALSE, sizeof(Vertex), (const void*)nOffset);
		nOffset += n[i] * sizeof(float);
	}

	gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
	gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	gl.ActiveTexture(GL_TEXTURE0);

	nTexIndex   = NewTexture(GL_NEAREST);
	nTexPalette = NewTexture(GL_NEAREST);
	nTexImage   = NewTexture(GL_NEAREST);
	nTexArea    = NewTexture(GL_LINEAR);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RG8, 160, 560, 0, GL_RG, GL_UNSIGNED_BYTE, SmaaAreaTex);
	nTexSearch  = NewTexture(GL_NEAREST);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, 64, 16, 0, GL_RED, GL_UNSIGNED_BYTE, SmaaSearchTex);

	// hardware zoom tables: 256 lines for y, then 16 for x
	std::vector<UINT8> Zoom(256 * 272, 0);
	memcpy(&Zoom[0], NeoZoomROM, 256 * 256);
	for (int z = 0; z < 16; z++) {
		for (int x = 0, c = 0; x < 16; x++) {
			if (nZoomColumns[z] & (1 << x)) Zoom[(256 + z) * 256 + c++] = x;
		}
	}
	nTexZoom = NewTexture(GL_NEAREST);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, 256, 272, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, &Zoom[0]);

	const std::string sQuad = NeoVsQuad, sFull = NeoVsFull;
	bReady = Build(pPalettize, "palettize", sQuad, NeoPsPalettize)
		&& Build(pFxaa,  "fxaa",  sQuad, NeoPsFxaa)
		&& Build(pMaps[0], "spectrum 512 edges", sQuad, NeoPsSpectrumEdges)
		&& Build(pMaps[1], "spectrum 512 rows", sQuad, NeoPsSpectrumRows)
		&& Build(pMaps[2], "spectrum 512 columns", sQuad, NeoPsSpectrumCols)
		&& Build(pSpectrum, "spectrum 512", sQuad, NeoPsSpectrum)
		&& Build(pPick,  "pick",  sQuad, NeoPsPick)
		&& Build(pEasu,  "easu",  sQuad, NeoPsEasu)
		&& Build(pRcas,  "rcas",  sQuad, NeoPsRcas)
		&& Build(pImage, "image", sFull, NeoPsImage)
		&& Build(pOut,   "out",   sFull, NeoPsOut)
		&& Build(pLuma,  "luma",  sFull, NeoPsLuma)
		&& Build(pFlow,  "flow",  sFull, NeoPsFlow)
		&& Build(pHalfway, "halfway", sFull, NeoPsHalfway)
		&& (NeoGLOpt.nAa != NEO_AA_SMAA || BuildSmaa(NeoGLOpt.nSmaa, NeoGLOpt.bThin))
		&& SizeAtlas(1024);

	gl.BindFramebuffer(GL_FRAMEBUFFER, hw.get_current_framebuffer());
	gl.BindVertexArray(0);
	gl.UseProgram(0);
	log_cb(bReady ? RETRO_LOG_INFO : RETRO_LOG_ERROR, "[FBNeo] Neo Geo layer renderer %s\n", bReady ? "ready" : "failed to start");
}

static void ContextDestroy()
{
	if (bReady) {
		Target* t[] = { &Color, &Edges, &Weights, &Smooth, &UiColor, &UiEdges, &UiWeights, &UiSmooth, &Scratch, &Frame, &Canvas };
		for (int i = 0; i < 11; i++) {
			if (t[i]->nFbo) gl.DeleteFramebuffers(1, &t[i]->nFbo);
			if (t[i]->nTex) gl.DeleteTextures(1, &t[i]->nTex);
		}
		for (int i = 0; i < 6; i++) {
			if (Maps[i / 3][i % 3].nFbo) gl.DeleteFramebuffers(1, &Maps[i / 3][i % 3].nFbo);
			if (Maps[i / 3][i % 3].nTex) gl.DeleteTextures(1, &Maps[i / 3][i % 3].nTex);
		}
		Program* p[] = { &pPalettize, &pFxaa, &pSpectrum, &pMaps[0], &pMaps[1], &pMaps[2], &pEdges, &pWeights, &pBlend, &pPick, &pEasu, &pRcas, &pImage, &pOut };
		for (int i = 0; i < 14; i++) if (p[i]->nId) gl.DeleteProgram(p[i]->nId);
		GLuint x[] = { nTexIndex, nTexPalette, nTexZoom, nTexArea, nTexSearch, nTexImage };
		gl.DeleteTextures(6, x);
		gl.DeleteBuffers(1, &nVbo);
		gl.DeleteVertexArrays(1, &nVao);
	}
	ForgetObjects();
}

bool NeoGLRequest(retro_environment_t environ_cb)
{
	if (bRequested) return true;		// the game restarted, the context is still there

	memset(&hw, 0, sizeof(hw));
	hw.context_type = RETRO_HW_CONTEXT_OPENGL_CORE;
	hw.version_major = 3;
	hw.version_minor = 3;
	hw.context_reset = ContextReset;
	hw.context_destroy = ContextDestroy;
	hw.bottom_left_origin = true;

	bRequested = environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw);
	return bRequested;
}

void NeoGLRelease()
{
	bRequested = false;
	NeoLayersExit();
}

bool NeoGLActive()	{ return bRequested; }
int NeoGLScale()	{ return bRequested ? NeoGLOpt.nScale : 1; }

static void Bind(int nUnit, GLuint nTex)
{
	gl.ActiveTexture(GL_TEXTURE0 + nUnit);
	gl.BindTexture(GL_TEXTURE_2D, nTex);
}

static void Use(const Program& p, const Target& t)
{
	gl.BindFramebuffer(GL_FRAMEBUFFER, t.nFbo);
	gl.Viewport(0, 0, t.w, t.h);
	gl.UseProgram(p.nId);
	gl.Uniform2f(p.uSize, (float)t.w, (float)t.h);
	gl.Uniform1i(p.uLinear, (NeoGLOpt.bLinear && !bDrawingUi) ? 2 : 0);
	gl.Disable(GL_FRAMEBUFFER_SRGB);
}

// For drawing on the picture. bGamma: blend the colours as they are, like the game expects for its see-through tiles
static void UseOnto(const Program& p, bool bGamma)
{
	Use(p, *pOnto);
	if (pOnto != &Canvas || bGamma || bDrawingUi) return;
	gl.Uniform1i(p.uLinear, 3);
	gl.Enable(GL_FRAMEBUFFER_SRGB);
}

// Copy Canvas to t, and go back to drawing on Frame
static void EndCanvas(const Target& t)
{
	pOnto = &Frame;
	gl.Disable(GL_BLEND);
	gl.Scissor(0, 0, t.w, t.h);
	Use(pOut, t);
	Bind(0, Canvas.nTex);
	gl.Uniform1i(pOut.uFlip, -1);
	gl.Uniform1i(pOut.uLinear, 1);
	gl.DrawArrays(GL_TRIANGLES, 0, 3);
}

static void Upload()
{
	if (Vertices.empty()) return;
	gl.BufferData(GL_ARRAY_BUFFER, Vertices.size() * sizeof(Vertex), &Vertices[0], GL_STREAM_DRAW);
}

static void PushQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const float* q, float r0, float r1, float r2)
{
	const float c[6][2] = { {0,0}, {1,0}, {0,1}, {0,1}, {1,0}, {1,1} };
	for (int i = 0; i < 6; i++) {
		Vertex v = { c[i][0] ? x1 : x0, c[i][1] ? y1 : y0, c[i][0] ? u1 : u0, c[i][1] ? v1 : v0,
			{ q[0], q[1], q[2], q[3] }, { r0, r1, r2 } };
		Vertices.push_back(v);
	}
}

// The maps of Spectrum 512 for an area to filter, inside one layer: its edges, then what holds them along rows and columns.
// The search ends at the outline of the layer at the latest, so what the maps hold elsewhere doesn't matter
struct MapArea { int x0, y0, x1, y1; int nTop, nBottom; };	// nTop, nBottom: the lines of the layer
static std::vector<MapArea> MapAreas;

static void PushMaps()
{
	const float q[4] = { 0, 0, 0, 0 };
	for (int i = 0; i < 3; i++) {
		for (size_t k = 0; k < MapAreas.size(); k++) {
			const MapArea& a = MapAreas[k];
			// a search goes up to 32 lines away
			const int y0 = std::max(a.y0 - 33, a.nTop), y1 = std::min(a.y1 + 33, a.nBottom);
			if (i == 0) PushQuad(a.x0, y0, a.x1, y1, 0, 0, 0, 0, q, 0, 0, 0);
			if (i == 1) PushQuad(a.x0 / 32 * 2, std::max(a.y0 - 1, a.nTop), (a.x1 + 31) / 32 * 2 + 2, a.y1, 0, 0, 0, 0, q, 0, 0, 0);
			if (i == 2) PushQuad(a.x0, y0 / 32 * 2, a.x1, (y1 + 31) / 32 * 2 + 2, 0, 0, 0, 0, q, 0, 0, 0);
		}
	}
}

// FXAA, SMAA or Spectrum 512, returns the texture with the result. The nCount uploaded vertices from nFirst cover what's needed,
// for Spectrum 512 the ones of PushMaps() follow.
// bBorrow: leave out the borrowed texels (tIndex)
static GLuint Antialias(const Target& tColor, const Target& tEdges, const Target& tWeights, const Target& tSmooth, GLint nFirst, GLsizei nCount, bool bBorrow)
{
	if (NeoGLOpt.nAa == NEO_AA_OFF) return tColor.nTex;

	if (NeoGLOpt.nAa == NEO_AA_FXAA) {
		Bind(0, tColor.nTex);
		Use(pFxaa, tSmooth);
		gl.Uniform1i(pFxaa.uEnds, NeoGLOpt.bEnds);
		gl.Uniform1i(pFxaa.uThin, NeoGLOpt.bThin);
		gl.Uniform1i(pFxaa.uBorrow, bBorrow);
		gl.DrawArrays(GL_TRIANGLES, nFirst, nCount);
		return tSmooth.nTex;
	}

	if (NeoGLOpt.nAa == NEO_AA_SPECTRUM) {
		Target* m = Maps[&tColor == &UiColor];
		const int w = tColor.w, h = tColor.h;
		if (!SizeTarget(m[0], w, h, GL_R8UI) || !SizeTarget(m[1], ((w + 31) / 32 + 1) * 2, h, GL_R32UI)
			|| !SizeTarget(m[2], w, ((h + 31) / 32 + 1) * 2, GL_R32UI)) return tColor.nTex;
		const GLsizei nMap = (GLsizei)MapAreas.size() * 6;
		for (int i = 0; i < 3; i++) {
			Bind(0, i == 0 ? tColor.nTex : m[0].nTex);
			Use(pMaps[i], m[i]);
			gl.Scissor(0, 0, m[i].w, m[i].h);
			gl.DrawArrays(GL_TRIANGLES, nFirst + nCount + i * nMap, nMap);
		}
		gl.Scissor(0, 0, w, h);
		Bind(0, tColor.nTex);
		Bind(12, m[1].nTex);
		Bind(13, m[2].nTex);
		Use(pSpectrum, tSmooth);
		gl.Uniform1i(pSpectrum.uBorrow, bBorrow);
		gl.DrawArrays(GL_TRIANGLES, nFirst, nCount);
		return tSmooth.nTex;
	}

	const Program* p[3] = { &pEdges, &pWeights, &pBlend };
	const Target* t[3] = { &tEdges, &tWeights, &tSmooth };
	Bind(2, nTexArea);
	Bind(3, nTexSearch);
	for (int i = 0; i < 3; i++) {
		Bind(0, i == 1 ? tEdges.nTex : tColor.nTex);
		Bind(1, i == 2 ? tWeights.nTex : 0);
		Use(*p[i], *t[i]);
		gl.Uniform4f(p[i]->uMetrics, 1.0f / tColor.w, 1.0f / tColor.h, (float)tColor.w, (float)tColor.h);
		if (i < 2) gl.Clear(GL_COLOR_BUFFER_BIT);	// these discard pixels
		else {
			gl.Uniform1i(p[i]->uEnds, NeoGLOpt.bEnds);
			gl.Uniform1i(p[i]->uBorrow, bBorrow);
		}
		gl.DrawArrays(GL_TRIANGLES, 0, 3);
	}
	return tSmooth.nTex;
}

// The lines of a layer that are shown, in the atlas. Games scrolling a floor line by line make a slice for each line:
// most of the lines there are only for the filters to look at
static bool ShownLines(const NeoLayerFrame& f, const NeoLayer& l, int& v0, int& v1)
{
	const NeoLayerSlice& s = f.Slices[l.nSlice];
	const bool bFull = (l.nYZoom == 0xff);
	const float ry = 256.0f / (l.nYZoom + 1);
	// what FSR1 reads around them
	const float fPad = bFull ? ((l.nXZoom != 0x0f || NeoGLOpt.nScale > 1) ? 5.0f : 0.0f) : 3.0f + 3.0f * ry;

	float a = 1e9f, b = -1e9f;
	for (int k = 0; k < l.nQuads; k++) {
		const NeoLayerQuad& q = f.Quads[l.nFirstQuad + k];
		const int y0 = std::max((int)q.y, (int)s.nStart - 1), y1 = std::min((int)(q.y + q.h), (int)s.nEnd + 1);
		if (y1 <= y0) continue;
		const float t = q.v + (bFull ? 0 : q.nZoomLine * ry);
		a = std::min(a, q.vh ? t + (y0 - q.y) * ry : (float)q.v);
		b = std::max(b, q.vh ? t + (y1 - q.y) * ry : q.v + 1.0f);
	}
	v0 = std::max((int)floorf(a - fPad), (int)l.v - NEO_LAYER_GUTTER);
	v1 = std::min((int)ceilf(b + fPad), (int)(l.v + l.h) + NEO_LAYER_GUTTER);
	return v1 > v0;
}

// Unscaled layers: indices -> colours -> FXAA or SMAA. Layers can't touch each other in the atlas, so this handles all of them at once
static GLuint FilterAtlas(const NeoLayerFrame& f)
{
	const int w = NEO_LAYER_ATLAS_WIDTH, h = f.nAtlasHeight;

	Bind(0, nTexIndex);
	gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED_INTEGER, GL_UNSIGNED_SHORT, &f.Atlas[0]);

	int nRows = (int)(f.Palettes.size() / 4096);
	Bind(4, nTexPalette);
	if (nRows > nPaletteRows) {
		nPaletteRows = nRows < 16 ? 16 : 256;
		gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4096, nPaletteRows, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
	}
	gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4096, nRows, GL_BGRA, GL_UNSIGNED_BYTE, &f.Palettes[0]);

	Vertices.clear();
	for (size_t i = 0; i < f.Layers.size(); i++) {
		const NeoLayer& l = f.Layers[i];
		if (l.bShared) continue;
		float q[4] = { (float)f.Slices[l.nSlice].nPalette, 0, 0, 0 };
		const int g = NEO_LAYER_GUTTER;		// borrowed texels, and room for the filters
		PushQuad(l.u - g, l.v - g, l.u + l.w + g, l.v + l.h + g, 0, 0, 0, 0, q, 0, 0, 0);
	}
	const GLsizei nAll = (GLsizei)Vertices.size();
	// slices sharing a layer mostly need the same lines of it
	struct Lines { int u, v, w, h, v0, v1; };
	static std::vector<Lines> Shown;
	Shown.clear();
	for (size_t i = 0; i < f.Layers.size(); i++) {
		const NeoLayer& l = f.Layers[i];
		Lines n = { l.u, l.v, l.w, l.h, 0, 0 };
		if (ShownLines(f, l, n.v0, n.v1)) Shown.push_back(n);
	}
	std::sort(Shown.begin(), Shown.end(), [](const Lines& a, const Lines& b) { return a.v != b.v ? a.v < b.v : a.u != b.u ? a.u < b.u : a.v0 < b.v0; });
	MapAreas.clear();
	for (size_t i = 0; i < Shown.size(); ) {
		Lines n = Shown[i];
		for (i++; i < Shown.size() && Shown[i].v == n.v && Shown[i].u == n.u && Shown[i].v0 <= n.v1; i++) n.v1 = std::max(n.v1, Shown[i].v1);
		const float q[4] = { 0, 0, 0, 0 };
		const int g = NEO_LAYER_GUTTER;
		PushQuad(n.u - g, n.v0, n.u + n.w + g, n.v1, 0, 0, 0, 0, q, 0, 0, 0);
		const MapArea a = { n.u - g, n.v0, n.u + n.w + g, n.v1, n.v - g, n.v + n.h + g };
		MapAreas.push_back(a);
	}
	const GLsizei nShown = (GLsizei)Vertices.size() - nAll;
	if (NeoGLOpt.nAa == NEO_AA_SPECTRUM) PushMaps();
	Upload();

	gl.Disable(GL_BLEND);
	gl.Enable(GL_SCISSOR_TEST);
	gl.Scissor(0, 0, w, h);
	gl.ClearColor(0, 0, 0, 0);

	Use(pPalettize, Color);
	gl.Uniform1i(pPalettize.uBorrow, NeoGLOpt.nAa != NEO_AA_OFF);
	gl.Clear(GL_COLOR_BUFFER_BIT);
	gl.DrawArrays(GL_TRIANGLES, 0, nAll);

	Bind(6, nTexIndex);
	return Antialias(Color, Edges, Weights, Smooth, nAll, nShown, true);
}

static void SetTint(const Program& p, int nLayer)
{
	if (nLayer < 0) {
		gl.Uniform4f(p.uTint, 0, 0, 0, 0);
	} else {
		float h = fmodf(nLayer * 0.618034f, 1.0f) * 6.0f;
		float c[3] = { fabsf(h - 3) - 1, 2 - fabsf(h - 2), 2 - fabsf(h - 4) };
		for (int i = 0; i < 3; i++) c[i] = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
		gl.Uniform4f(p.uTint, c[0], c[1], c[2], 0.5f);
	}
}

struct Draw {
	int nLayer;
	int x0, y0, x1, y1;			// output pixels
	int nDepth;					// above everything it overlaps
	bool bFsr;
	bool bGamma;
	int nZoom, nOdd;
};

// layers next to each other in this order, with the same key, are drawn together
static bool SameBatch(const Draw& a, const Draw& b)
{
	return a.nDepth == b.nDepth && a.nOdd == b.nOdd && a.bFsr == b.bFsr && a.bGamma == b.bGamma && a.nZoom == b.nZoom && !NeoGLOpt.bShowLayers;
}

static bool DrawBefore(const Draw& a, const Draw& b)
{
	if (a.nDepth != b.nDepth) return a.nDepth < b.nDepth;
	if (a.nOdd != b.nOdd) return a.nOdd < b.nOdd;
	if (a.bFsr != b.bFsr) return a.bFsr < b.bFsr;
	if (a.bGamma != b.bGamma) return a.bGamma < b.bGamma;
	if (a.nZoom != b.nZoom) return a.nZoom < b.nZoom;
	return a.nLayer < b.nLayer;
}

// Vertices of a layer, cut to the output lines [nTop, nBottom)
static void PushLayer(const NeoLayerFrame& f, const Draw& d, int nTop, int nBottom)
{
	const int S = NeoGLOpt.nScale;
	const NeoLayer& l = f.Layers[d.nLayer];
	const NeoLayerQuad* Q = &f.Quads[l.nFirstQuad];
	const float ry = 256.0f / (l.nYZoom + 1);

	int x0 = Q[0].x, x1 = Q[0].x + Q[0].w, y0 = Q[0].y, y1 = Q[0].y + Q[0].h;
	for (int k = 1; k < l.nQuads; k++) {
		x0 = std::min(x0, (int)Q[k].x); x1 = std::max(x1, (int)(Q[k].x + Q[k].w));
		y0 = std::min(y0, (int)Q[k].y); y1 = std::max(y1, (int)(Q[k].y + Q[k].h));
	}

	// the filters soften the outline of a layer, this takes some room around it
	const float fPad = d.bFsr ? 1.0f : 0.0f;

	for (int k = 0; k < l.nQuads; k++) {
		const NeoLayerQuad& q = Q[k];
		const float rx = 16.0f / (q.nXZoom + 1);
		float ax = q.x - (q.x == x0 ? fPad : 0), bx = q.x + q.w + (q.x + q.w == x1 ? fPad : 0);
		float ay = q.y - (q.y == y0 ? fPad : 0), by = q.y + q.h + (q.y + q.h == y1 ? fPad : 0);
		ay = std::max(ay, (float)nTop / S);
		by = std::min(by, (float)nBottom / S);
		if (by <= ay) continue;
		float fTop = q.v + (l.nYZoom == 0xff ? 0 : q.nZoomLine * ry);
		float v0 = fTop + (ay - q.y) * ry, v1 = fTop + (by - q.y) * ry;
		if (q.vh == 0) v0 = v1 = q.v + 0.5f;
		const float p[4] = { (float)q.x, (float)q.y, (float)q.u, (float)q.v };
		PushQuad(ax * S, ay * S, bx * S, by * S, q.u + (ax - q.x) * rx, v0, q.u + (bx - q.x) * rx, v1, p,
			l.nYZoom == 0xff ? 0.0f : (float)q.nZoomLine, q.vh == 0 ? 1.0f : 0.0f, (float)q.nXZoom);
	}
}

static void DrawLayers(const NeoLayerFrame& f, GLuint nAtlas)
{
	const int S = NeoGLOpt.nScale;
	const int nW = f.nWidth * S, nH = f.nHeight * S;
	static std::vector<Draw> Draws;
	Draws.clear();

	size_t nSliceDraws = 0;		// first one of the slice
	for (size_t i = 0; i < f.Layers.size(); i++) {
		const NeoLayer& l = f.Layers[i];
		const NeoLayerSlice& s = f.Slices[l.nSlice];
		if (l.nQuads == 0) continue;
		if (!Draws.empty() && f.Layers[Draws.back().nLayer].nSlice != l.nSlice) nSliceDraws = Draws.size();

		Draw d;
		const bool bZoomed = l.nXZoom != 0x0f || l.nYZoom != 0xff;
		d.nLayer = (int)i;
		d.bFsr = NeoGLOpt.nFsr != NEO_FSR_OFF && (bZoomed || (NeoGLOpt.nFsr == NEO_FSR_ALL && S > 1));
		d.bGamma = l.bBlends;
		d.nZoom = l.nYZoom;
		d.nOdd = l.nSlice & 1;

		const NeoLayerQuad* Q = &f.Quads[l.nFirstQuad];
		int x0 = Q[0].x, x1 = Q[0].x + Q[0].w, y0 = Q[0].y, y1 = Q[0].y + Q[0].h;
		for (int k = 1; k < l.nQuads; k++) {
			x0 = std::min(x0, (int)Q[k].x); x1 = std::max(x1, (int)(Q[k].x + Q[k].w));
			y0 = std::min(y0, (int)Q[k].y); y1 = std::max(y1, (int)(Q[k].y + Q[k].h));
		}
		const int p = d.bFsr ? 1 : 0;
		d.x0 = std::max(x0 - p, 0) * S;
		d.x1 = std::min(x1 + p, (int)f.nWidth) * S;
		d.y0 = std::max(y0 - p, (int)s.nStart) * S;
		d.y1 = std::min(y1 + p, (int)s.nEnd) * S;
		if (d.x1 <= d.x0 || d.y1 <= d.y0) continue;

		// Slices never cover each other. In a slice, layers also have to stay out of the pixels RCAS reads
		d.nDepth = 0;
		for (size_t k = nSliceDraws; k < Draws.size(); k++) {
			const Draw& o = Draws[k];
			if (o.nDepth >= d.nDepth && d.x0 <= o.x1 && o.x0 <= d.x1 && d.y0 <= o.y1 && o.y0 <= d.y1) d.nDepth = o.nDepth + 1;
		}
		Draws.push_back(d);
	}
	std::sort(Draws.begin(), Draws.end(), DrawBefore);

	const bool bRcas = NeoGLOpt.fSharpness >= 0;
	struct Batch { size_t nDraw; int nFirst, nCount, nFirstRect, nRects; int x0, y0, x1, y1; };
	static std::vector<Batch> Batches;
	Batches.clear();
	Vertices.clear();

	for (size_t i = 0; i < Draws.size(); ) {
		size_t e = i + 1;
		while (e < Draws.size() && SameBatch(Draws[i], Draws[e])) e++;

		// RCAS needs the neighbours too. With odd and even slices apart, this doesn't draw over another slice
		const int nExtra = (Draws[i].bFsr && bRcas) ? 1 : 0;
		Batch b = { i, (int)Vertices.size(), 0, 0, 0, nW, nH, 0, 0 };
		for (size_t k = i; k < e; k++) {
			const Draw& d = Draws[k];
			PushLayer(f, d, d.y0 - nExtra, d.y1 + nExtra);
			b.x0 = std::min(b.x0, d.x0); b.x1 = std::max(b.x1, d.x1);
			b.y0 = std::min(b.y0, d.y0); b.y1 = std::max(b.y1, d.y1);
		}
		b.nCount = (int)Vertices.size() - b.nFirst;
		if (nExtra) {
			const float q[4] = { 0, 0, 0, 0 };
			b.nFirstRect = (int)Vertices.size();
			for (size_t k = i; k < e; k++) PushQuad(Draws[k].x0, Draws[k].y0, Draws[k].x1, Draws[k].y1, 0, 0, 0, 0, q, 0, 0, 0);
			b.nRects = (int)Vertices.size() - b.nFirstRect;
		}
		Batches.push_back(b);
		i = e;
	}
	Upload();

	gl.BlendEquation(GL_FUNC_ADD);
	gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	gl.ClearColor(0, 0, 0, 0);
	Bind(5, nTexZoom);

	for (size_t i = 0; i < Batches.size(); i++) {
		const Batch& b = Batches[i];
		const Draw& d = Draws[b.nDraw];
		const int nTint = NeoGLOpt.bShowLayers ? d.nLayer - f.Slices[f.Layers[d.nLayer].nSlice].nFirstLayer : -1;

		Bind(0, nAtlas);

		if (!d.bFsr) {
			gl.Enable(GL_BLEND);
			gl.Scissor(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0);
			UseOnto(pPick, d.bGamma);
			gl.Uniform1i(pPick.uScale, S);
			gl.Uniform1i(pPick.uZoom, d.nZoom);
			SetTint(pPick, nTint);
			gl.DrawArrays(GL_TRIANGLES, b.nFirst, b.nCount);
			continue;
		}

		// EASU straight to the frame, or to a scratch texture for RCAS
		if (bRcas) {
			int x0 = std::max(b.x0 - 1, 0), y0 = std::max(b.y0 - 1, 0);
			gl.Disable(GL_BLEND);
			gl.Scissor(x0, y0, std::min(b.x1 + 1, nW) - x0, std::min(b.y1 + 1, nH) - y0);
			Use(pEasu, Scratch);
			gl.Clear(GL_COLOR_BUFFER_BIT);
		} else {
			gl.Enable(GL_BLEND);
			gl.Scissor(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0);
			UseOnto(pEasu, d.bGamma);
		}
		gl.Uniform2f(pEasu.uRatio, 16.0f / S, 256.0f / ((d.nZoom + 1) * S));
		SetTint(pEasu, nTint);
		gl.DrawArrays(GL_TRIANGLES, b.nFirst, b.nCount);

		if (bRcas) {
			gl.Enable(GL_BLEND);
			Bind(0, Scratch.nTex);
			UseOnto(pRcas, d.bGamma);
			gl.Uniform1f(pRcas.uSharp, powf(2.0f, -NeoGLOpt.fSharpness));
			gl.DrawArrays(GL_TRIANGLES, b.nFirstRect, b.nRects);
		}
	}
}

static void UploadImage(const void* pPixels, int w, int h, int nPitch)
{
	Bind(0, nTexImage);
	if (w != nImageW || h != nImageH) {
		gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
		nImageW = w;
		nImageH = h;
	}
	gl.PixelStorei(GL_UNPACK_ROW_LENGTH, nPitch / 4);
	gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, pPixels);
	gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

// Draw a native resolution picture over the frame, skipping pixels where the top byte isn't 0
static void DrawImage(const void* pPixels, int w, int h, int nPitch)
{
	UploadImage(pPixels, w, h, nPitch);

	gl.Enable(GL_BLEND);
	gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	gl.Scissor(0, 0, pOnto->w, pOnto->h);
	Use(pImage, *pOnto);
	gl.Uniform1i(pImage.uScale, NeoGLOpt.nScale);
	gl.DrawArrays(GL_TRIANGLES, 0, 3);
}

// The fix layer, with the same filters as the sprites. bFiltered: that's already done
static void DrawUiLayer(const UINT32* pPixels, int w, int h, bool bFiltered)
{
	const int S = NeoGLOpt.nScale;

	// only the tiles in use and the ones around them have something to draw
	static const int CELL = 8;
	const int cw = (w + CELL - 1) / CELL, ch = (h + CELL - 1) / CELL;
	static std::vector<UINT8> Used;
	Used.assign(cw * ch, 0);
	bool bAny = false;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			if (pPixels[y * w + x] >> 24) continue;
			bAny = true;
			for (int cy = std::max(y / CELL - 1, 0); cy <= std::min(y / CELL + 1, ch - 1); cy++) {
				for (int cx = std::max(x / CELL - 1, 0); cx <= std::min(x / CELL + 1, cw - 1); cx++) Used[cy * cw + cx] = 1;
			}
			x |= CELL - 1;		// next tile
		}
	}
	if (!bAny) return;

	if (!SizeTarget(UiColor, w, h) || !SizeTarget(UiSmooth, w, h)
		|| (NeoGLOpt.nAa == NEO_AA_SMAA && (!SizeTarget(UiEdges, w, h) || !SizeTarget(UiWeights, w, h)))) {
		DrawImage(pPixels, w, h, w * 4);
		return;
	}

	const float q[4] = { 0, 0, 0, 0 };
	if (!bFiltered) {
		UploadImage(pPixels, w, h, w * 4);
		gl.Disable(GL_BLEND);
		gl.Scissor(0, 0, w, h);
		gl.ClearColor(0, 0, 0, 0);
		Use(pImage, UiColor);
		gl.Uniform1i(pImage.uScale, 1);
		gl.DrawArrays(GL_TRIANGLES, 0, 3);
		Vertices.clear();
		PushQuad(0, 0, w, h, 0, 0, 0, 0, q, 0, 0, 0);
		const MapArea a = { 0, 0, w, h, 0, h };
		MapAreas.assign(1, a);
		if (NeoGLOpt.nAa == NEO_AA_SPECTRUM) PushMaps();
		Upload();
		Antialias(UiColor, UiEdges, UiWeights, UiSmooth, 0, 6, false);
	}
	const GLuint nTex = (NeoGLOpt.nAa == NEO_AA_OFF) ? UiColor.nTex : UiSmooth.nTex;

	Vertices.clear();
	for (int cy = 0; cy < ch; cy++) {
		for (int cx = 0; cx < cw; cx++) {
			if (!Used[cy * cw + cx]) continue;
			int x0 = cx * CELL, y0 = cy * CELL, y1 = std::min(y0 + CELL, h);
			while (cx < cw && Used[cy * cw + cx]) cx++;
			int x1 = std::min(cx * CELL, w);
			PushQuad(x0 * S, y0 * S, x1 * S, y1 * S, x0, y0, x1, y1, q, 0, 0, 15);
		}
	}
	const GLsizei nCount = (GLsizei)Vertices.size();

	Upload();
	Bind(0, nTex);
	gl.Scissor(0, 0, pOnto->w, pOnto->h);
	gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	gl.ClearColor(0, 0, 0, 0);

	if (NeoGLOpt.nUi != NEO_UI_AA_FSR || S == 1) {
		Bind(5, nTexZoom);
		gl.Enable(GL_BLEND);
		UseOnto(pPick, false);
		gl.Uniform1i(pPick.uScale, S);
		gl.Uniform1i(pPick.uZoom, 255);
		SetTint(pPick, -1);
		gl.DrawArrays(GL_TRIANGLES, 0, nCount);
		return;
	}

	const bool bRcas = NeoGLOpt.fSharpness >= 0;
	if (bRcas) Use(pEasu, Scratch);
	else UseOnto(pEasu, false);
	if (bRcas) gl.Clear(GL_COLOR_BUFFER_BIT);
	else gl.Enable(GL_BLEND);
	gl.Uniform2f(pEasu.uRatio, 16.0f / S, 1.0f / S);
	SetTint(pEasu, -1);
	gl.DrawArrays(GL_TRIANGLES, 0, nCount);

	if (bRcas) {
		gl.Enable(GL_BLEND);
		Bind(0, Scratch.nTex);
		UseOnto(pRcas, false);
		gl.Uniform1f(pRcas.uSharp, powf(2.0f, -NeoGLOpt.fSharpness));
		gl.DrawArrays(GL_TRIANGLES, 0, nCount);
	}
}

static void FillPass(const Program& p, const Target& t, GLuint nSource)
{
	Use(p, t);
	if (nSource) Bind(0, nSource);
	gl.DrawArrays(GL_TRIANGLES, 0, 3);
}

static void DrawUi(const UINT32* pPixels, int w, int h, bool bFiltered)
{
	bDrawingUi = true;
	DrawUiLayer(pPixels, w, h, bFiltered);
	bDrawingUi = false;
}

// Games running at 30 pictures per second show each one twice. Everything is shown one frame later here, and every first
// frame of a new picture is replaced by one halfway from the previous picture. Returns the texture to show
static GLuint GenerateFrame(int nWidth, int nHeight, UINT64 nHash)
{
	const int w = Frame.w, h = Frame.h;
	const bool bValid = bLastValid && Last.nTex && Last.w == w && Last.h == h;
	const bool bChanged = !bValid || nHash != nLastHash;
	const bool bHalfway = bValid && bChanged;

	bLastValid = true;
	nLastHash = nHash;

	GLuint nShow = bValid ? Last.nTex : Frame.nTex;
	const int cw = (nWidth + NEO_FRAMEGEN_CELL - 1) / NEO_FRAMEGEN_CELL, ch = (nHeight + NEO_FRAMEGEN_CELL - 1) / NEO_FRAMEGEN_CELL;
	bool bReadyHere = bHalfway && SizeTarget(Halfway, w, h);
	for (int i = 0; i < 3 && bReadyHere; i++) {
		bReadyHere = SizeTarget(Luma[0][i], nWidth >> i, nHeight >> i) && SizeTarget(Luma[1][i], nWidth >> i, nHeight >> i) && SizeTarget(Flow[i], i == 2 ? (cw + 1) / 2 : cw, i == 2 ? (ch + 1) / 2 : ch);
	}

	if (bReadyHere) {
		gl.Disable(GL_BLEND);
		gl.Disable(GL_SCISSOR_TEST);

		for (int n = 0; n < 2; n++) {
			for (int i = 0; i < 3; i++) FillPass(pLuma, Luma[n][i], i ? Luma[n][i - 1].nTex : n ? Frame.nTex : Last.nTex);
		}

		static const int nRadius[3][2] = { { 1, 1 }, { 1, 1 }, { 10, 6 } };
		for (int i = 2; i >= 0; i--) {
			Bind(9, Luma[0][i].nTex);
			Bind(10, Luma[1][i].nTex);
			Bind(11, i < 2 ? Flow[i + 1].nTex : 0);
			Use(pFlow, Flow[i]);
			gl.Uniform1i(pFlow.uLevel, 1 << i);
			gl.Uniform2i(pFlow.uRadius, nRadius[i][0], nRadius[i][1]);
			gl.DrawArrays(GL_TRIANGLES, 0, 3);
		}

		Bind(7, Last.nTex);
		Bind(8, Frame.nTex);
		Bind(11, Flow[0].nTex);
		Use(pHalfway, Halfway);
		gl.Uniform1i(pHalfway.uScale, w / nWidth);
		gl.DrawArrays(GL_TRIANGLES, 0, 3);
		nShow = Halfway.nTex;
	}

	std::swap(Frame, Last);		// the textures keep their content, nShow stays valid
	return nShow;
}

// The fix layer stays out of the frame generation and goes on top of the result. It's late by the same frame as the
// sprites, texts often hide what happens behind them
static GLuint AddText(GLuint nShow, const NeoLayerFrame& f, UINT64 nText, int nWidth, int nHeight, bool bLate, bool bSameOpt)
{
	if (!bSameOpt) nUiHeld = 0;
	if (!bLate) {
		LastText.clear();
		if (f.bText) LastText = f.Text;
		nLastText = nText;
	}

	if (!LastText.empty() && SizeTarget(Final, Frame.w, Frame.h)) {
		gl.Disable(GL_BLEND);
		gl.Disable(GL_SCISSOR_TEST);
		pOnto = &Final;
		Use(pOut, *pOnto);
		Bind(0, nShow);
		gl.Uniform1i(pOut.uFlip, -1);
		gl.DrawArrays(GL_TRIANGLES, 0, 3);

		gl.Enable(GL_SCISSOR_TEST);
		if (NeoGLOpt.nUi != NEO_UI_OFF) DrawUi(&LastText[0], nWidth, nHeight, nUiHeld == nLastText);
		else DrawImage(&LastText[0], nWidth, nHeight, nWidth * 4);
		pOnto = &Frame;
		nUiHeld = nLastText;
		nShow = Final.nTex;
	}

	if (bLate) {
		if (nText != nLastText) {
			LastText.clear();
			if (f.bText) LastText = f.Text;
		}
		nLastText = nText;
	}
	return nShow;
}

void NeoGLPresent(retro_video_refresh_t video_cb, const void* pPixels, int nWidth, int nHeight, int nPitch)
{
	const int S = NeoGLOpt.nScale;
	const int w = nWidth * S, h = nHeight * S;

	if (!pPixels || !bReady) {
		video_cb(NULL, w, h, 0);
		return;
	}

	gl.BindVertexArray(nVao);
	gl.BindBuffer(GL_ARRAY_BUFFER, nVbo);
	gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
	gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	gl.Disable(GL_DEPTH_TEST);
	gl.Disable(GL_STENCIL_TEST);
	gl.Disable(GL_CULL_FACE);
	gl.Disable(GL_FRAMEBUFFER_SRGB);
	gl.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	for (int i = 0; i < NEO_UNITS; i++) gl.BindSampler(i, 0);

	if (NeoGLOpt.nAa == NEO_AA_SMAA && (NeoGLOpt.nSmaa != nBuiltSmaa || NeoGLOpt.bThin != bBuiltThin) && !BuildSmaa(NeoGLOpt.nSmaa, NeoGLOpt.bThin)) bReady = false;

	NeoLayersEndFrame();
	const NeoLayerFrame& f = NeoLayersFrame;
	bool bLayers = bReady && bNeoLayersEnabled && f.bValid && f.nWidth == nWidth && f.nHeight == nHeight && SizeAtlas(f.nAtlasHeight);
	bool bShow = true;
	if (bNeoLayersEnabled && !bLayers) {
		// the regular renderer takes over, from the next frame if it wasn't running
		bShow = nNeoLayersFallback > 0 && nNeoLayersFallback < 60;
		if (!bShow) nNeoLayersFallback = 60;
	}

	if (bShow && SizeTarget(Scratch, w, h) && SizeTarget(Frame, w, h)) {
		// Games often show each picture twice, don't draw it again
		const UINT64 nText = (bLayers && f.bText) ? NeoHash(1, &f.Text[0], f.Text.size() * sizeof(f.Text[0])) : 0;
		const bool bGen = NeoGLOpt.bFrameGen && bReady && NeoGameStarted();
		const bool bTextLater = bGen && bLayers;
		if (bTextLater != bDoneGen) bDone = bLastValid = false;
		bDoneGen = bTextLater;
		const bool bLate = bLastValid;
		const bool bSameOpt = bDone && bLayers && !memcmp(&DoneOpt, &NeoGLOpt, sizeof(NeoGLOpt));
		const bool bSameSprites = bSameOpt && nDoneSerial == f.nSerial;
		const bool bSameText = bSameOpt && nDoneText == nText;
		GLuint nShow;

		if (bSameSprites && (bSameText || bTextLater)) {
			nShow = bLastValid ? Last.nTex : Frame.nTex;
		} else {
			if (!bSameSprites) nDoneAtlas = (bLayers && !f.Layers.empty()) ? FilterAtlas(f) : 0;

			gl.Enable(GL_SCISSOR_TEST);
			gl.Scissor(0, 0, w, h);
			const bool bCanvas = NeoGLOpt.bLinear && bLayers && SizeTarget(Canvas, w, h);
			pOnto = bCanvas ? &Canvas : &Frame;
			gl.BindFramebuffer(GL_FRAMEBUFFER, pOnto->nFbo);
			float c[3];
			for (int i = 0; i < 3; i++) {
				c[i] = ((f.nBackground >> (16 - i * 8)) & 255) / 255.0f;
				if (bCanvas) c[i] = c[i] < 0.04045f ? c[i] / 12.92f : powf((c[i] + 0.055f) / 1.055f, 2.4f);
			}
			// some drivers convert the colour even when that's off, so let all of them do it
			if (bCanvas) gl.Enable(GL_FRAMEBUFFER_SRGB);
			gl.ClearColor(c[0], c[1], c[2], 1);
			gl.Clear(GL_COLOR_BUFFER_BIT);
			gl.Disable(GL_FRAMEBUFFER_SRGB);

			if (nDoneAtlas) DrawLayers(f, nDoneAtlas);
			if (!bLayers) DrawImage(pPixels, nWidth, nHeight, nPitch);
			else if (f.bText && !bTextLater) {
				if (NeoGLOpt.nUi != NEO_UI_OFF && nPitch == nWidth * 4) DrawUi(&f.Text[0], nWidth, nHeight, bSameText);
				else DrawImage(&f.Text[0], nWidth, nHeight, nPitch);
			}

			if (bCanvas) EndCanvas(Frame);

			bDone = bLayers;
			nDoneSerial = f.nSerial;
			nDoneText = nText;
			memcpy(&DoneOpt, &NeoGLOpt, sizeof(NeoGLOpt));

			nShow = Frame.nTex;
			if (bGen) nShow = GenerateFrame(nWidth, nHeight, bLayers ? f.nMoves : NeoHash(0, pPixels, (size_t)nPitch * nHeight));
			else bLastValid = false;
		}
		if (bTextLater) nShow = AddText(nShow, f, nText, nWidth, nHeight, bLate, bSameOpt);

		// OpenGL has the first line at the bottom
		gl.Disable(GL_BLEND);
		gl.Disable(GL_SCISSOR_TEST);
		Bind(0, nShow);
		gl.BindFramebuffer(GL_FRAMEBUFFER, hw.get_current_framebuffer());
		gl.Viewport(0, 0, w, h);
		gl.UseProgram(pOut.nId);
		gl.Uniform1i(pOut.uFlip, h - 1);
		gl.Uniform1i(pOut.uLinear, 0);
		gl.DrawArrays(GL_TRIANGLES, 0, 3);
	}

	for (int i = NEO_UNITS - 1; i >= 0; i--) Bind(i, 0);
	gl.BindBuffer(GL_ARRAY_BUFFER, 0);
	gl.BindVertexArray(0);
	gl.UseProgram(0);
	gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);

	video_cb(RETRO_HW_FRAME_BUFFER_VALID, w, h, 0);
}

#endif // NEO_LAYER_RENDERER
