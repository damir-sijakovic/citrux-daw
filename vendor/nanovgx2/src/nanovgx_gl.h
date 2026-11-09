//
// NanoVGX: modified fork of NanoVG (https://github.com/memononen/nanovg).
// Altered source: adds multi-stop gradients and grayscale, fixes leaks. See README.md.
//
// Copyright (c) 2009-2013 Mikko Mononen memon@inside.org
//
// This software is provided 'as-is', without any express or implied
// warranty.  In no event will the authors be held liable for any damages
// arising from the use of this software.
// Permission is granted to anyone to use this software for any purpose,
// including commercial applications, and to alter it and redistribute it
// freely, subject to the following restrictions:
// 1. The origin of this software must not be misrepresented; you must not
//    claim that you wrote the original software. If you use this software
//    in a product, an acknowledgment in the product documentation would be
//    appreciated but is not required.
// 2. Altered source versions must be plainly marked as such, and must not be
//    misrepresented as being the original software.
// 3. This notice may not be removed or altered from any source distribution.
//
#ifndef NANOVG_GL_H
#define NANOVG_GL_H

#ifdef __cplusplus
extern "C" {
#endif

// Create flags

enum NVGcreateFlags {
	// Flag indicating if geometry based anti-aliasing is used (may not be needed when using MSAA).
	NVG_ANTIALIAS 		= 1<<0,
	// Flag indicating if strokes should be drawn using stencil buffer. The rendering will be a little
	// slower, but path overlaps (i.e. self-intersecting or sharp turns) will be drawn just once.
	NVG_STENCIL_STROKES	= 1<<1,
	// Flag indicating that additional debug checks are done.
	NVG_DEBUG 			= 1<<2,
};

#if defined NANOVG_GL2_IMPLEMENTATION
#  define NANOVG_GL2 1
#  define NANOVG_GL_IMPLEMENTATION 1
#elif defined NANOVG_GL3_IMPLEMENTATION
#  define NANOVG_GL3 1
#  define NANOVG_GL_IMPLEMENTATION 1
#  define NANOVG_GL_USE_UNIFORMBUFFER 1
#elif defined NANOVG_GLES2_IMPLEMENTATION
#  define NANOVG_GLES2 1
#  define NANOVG_GL_IMPLEMENTATION 1
#elif defined NANOVG_GLES3_IMPLEMENTATION
#  define NANOVG_GLES3 1
#  define NANOVG_GL_IMPLEMENTATION 1
#endif

#define NANOVG_GL_USE_STATE_FILTER (1)

// NanoVGX2: Slug text needs integer textures and texelFetch (GL3 / GLES3).
#if defined NANOVG_GL3 || defined NANOVG_GLES3
#  define NANOVG_GL_SLUG 1
#else
#  define NANOVG_GL_SLUG 0
#endif

// Creates NanoVG contexts for different OpenGL (ES) versions.
// Flags should be combination of the create flags above.

#if defined NANOVG_GL2

NVGcontext* nvgCreateGL2(int flags);
void nvgDeleteGL2(NVGcontext* ctx);

int nvglCreateImageFromHandleGL2(NVGcontext* ctx, GLuint textureId, int w, int h, int flags);
GLuint nvglImageHandleGL2(NVGcontext* ctx, int image);

#endif

#if defined NANOVG_GL3

NVGcontext* nvgCreateGL3(int flags);
void nvgDeleteGL3(NVGcontext* ctx);

int nvglCreateImageFromHandleGL3(NVGcontext* ctx, GLuint textureId, int w, int h, int flags);
GLuint nvglImageHandleGL3(NVGcontext* ctx, int image);

#endif

#if defined NANOVG_GLES2

NVGcontext* nvgCreateGLES2(int flags);
void nvgDeleteGLES2(NVGcontext* ctx);

int nvglCreateImageFromHandleGLES2(NVGcontext* ctx, GLuint textureId, int w, int h, int flags);
GLuint nvglImageHandleGLES2(NVGcontext* ctx, int image);

#endif

#if defined NANOVG_GLES3

NVGcontext* nvgCreateGLES3(int flags);
void nvgDeleteGLES3(NVGcontext* ctx);

int nvglCreateImageFromHandleGLES3(NVGcontext* ctx, GLuint textureId, int w, int h, int flags);
GLuint nvglImageHandleGLES3(NVGcontext* ctx, int image);

#endif

// NanoVGX: when enabled, everything is drawn in grayscale (luminance), images included.
// Takes effect from the next nvgEndFrame().
void nvglSetGrayscale(NVGcontext* ctx, int enabled);

// These are additional flags on top of NVGimageFlags.
enum NVGimageFlagsGL {
	NVG_IMAGE_NODELETE			= 1<<16,	// Do not delete GL texture handle.
};

#ifdef __cplusplus
}
#endif

#endif /* NANOVG_GL_H */

#ifdef NANOVG_GL_IMPLEMENTATION

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "nanovgx.h"

enum GLNVGuniformLoc {
	GLNVG_LOC_VIEWSIZE,
	GLNVG_LOC_TEX,
	GLNVG_LOC_FRAG,
	GLNVG_LOC_GRAYSCALE,
	GLNVG_LOC_CURVETEX,		// NanoVGX2: Slug
	GLNVG_LOC_BANDTEX,
	GLNVG_LOC_CLIPMASK,		// NanoVGX2: clip mask
	GLNVG_LOC_CLIPPARAMS,
	GLNVG_LOC_CLIPSIZE,
	GLNVG_MAX_LOCS
};

enum GLNVGshaderType {
	NSVG_SHADER_FILLGRAD,
	NSVG_SHADER_FILLIMG,
	NSVG_SHADER_SIMPLE,
	NSVG_SHADER_IMG,
	NSVG_SHADER_FILLSTOPS,	// NanoVGX multi-stop gradient
	NSVG_SHADER_SLUG,		// NanoVGX2 Slug text
	NSVG_SHADER_LCD			// NanoVGX2 subpixel (LCD) text
};

// NanoVGX2: dual-source blend factor for LCD text (GL 3.3 / GL_EXT_blend_func_extended).
#define GLNVG_ONE_MINUS_SRC1_COLOR 0x88FA

#define GLNVG_STR2(x) #x
#define GLNVG_STR(x) GLNVG_STR2(x)

#if NANOVG_GL_USE_UNIFORMBUFFER
enum GLNVGuniformBindings {
	GLNVG_FRAG_BINDING = 0,
};
#endif

struct GLNVGshader {
	GLuint prog;
	GLuint frag;
	GLuint vert;
	GLint loc[GLNVG_MAX_LOCS];
};
typedef struct GLNVGshader GLNVGshader;

struct GLNVGtexture {
	int id;
	GLuint tex;
	int width, height;
	int type;
	int flags;
};
typedef struct GLNVGtexture GLNVGtexture;

struct GLNVGblend
{
	GLenum srcRGB;
	GLenum dstRGB;
	GLenum srcAlpha;
	GLenum dstAlpha;
};
typedef struct GLNVGblend GLNVGblend;

enum GLNVGcallType {
	GLNVG_NONE = 0,
	GLNVG_FILL,
	GLNVG_CONVEXFILL,
	GLNVG_STROKE,
	GLNVG_TRIANGLES,
	GLNVG_SLUG,			// NanoVGX2: triangles in slugVerts, drawn with slugShader
	GLNVG_CLIP,			// NanoVGX2: intersect the clip mask with a path
	GLNVG_CLIPRESET,	// NanoVGX2: turn clipping off
	GLNVG_LAYERBEGIN,	// NanoVGX2: draw into the next layer
	GLNVG_LAYEREND,		// NanoVGX2: composite the layer into the one below
};

struct GLNVGcall {
	int type;
	int image;
	int pathOffset;
	int pathCount;
	int triangleOffset;
	int triangleCount;
	int uniformOffset;
	GLNVGblend blendFunc;
	int layer;		// NanoVGX2: GLNVG_LAYEREND, index in GLNVGcontext.layerCalls
};
typedef struct GLNVGcall GLNVGcall;

// NanoVGX2: offscreen render target (layers, clip mask, blur).
#define GLNVG_MAX_LAYERS 8
typedef struct GLNVGtarget {
	GLuint fbo, tex, rb;
	int width, height;
	int failed;
} GLNVGtarget;

typedef struct GLNVGlayerCall {
	NVGlayerEffect effect;
	float alpha;
	float bounds[4];
} GLNVGlayerCall;

enum GLNVGfxLoc {
	GLNVG_FX_SRC, GLNVG_FX_MODE, GLNVG_FX_COLOR, GLNVG_FX_OPACITY, GLNVG_FX_ORIGIN,
	GLNVG_FX_INVSIZE, GLNVG_FX_DIR, GLNVG_FX_SIGMA, GLNVG_FX_GRAYSCALE, GLNVG_FX_MAX
};

struct GLNVGpath {
	int fillOffset;
	int fillCount;
	int strokeOffset;
	int strokeCount;
};
typedef struct GLNVGpath GLNVGpath;

struct GLNVGfragUniforms {
	#if NANOVG_GL_USE_UNIFORMBUFFER
		float scissorMat[12]; // matrices are actually 3 vec4s
		float paintMat[12];
		struct NVGcolor innerCol;
		struct NVGcolor outerCol;
		float scissorExt[2];
		float scissorScale[2];
		float extent[2];
		float radius;
		float feather;
		float strokeMult;
		float strokeThr;
		int texType;
		int type;
		// NanoVGX gradients (std140: vec4 aligned)
		float gradInfo[4];	// type, nstops, repeat, use ramp texture
		float stopData[NVG_MAX_GRADIENT_STOPS][4];	// offset, hint exponent, (stop 0 only: start, end)
		float stopCol[NVG_MAX_GRADIENT_STOPS][4];	// premultiplied
	#else
		// note: after modifying layout or size of uniform array,
		// don't forget to also update the fragment shader source!
		#define NANOVG_GL_UNIFORMARRAY_SIZE (12 + 2*NVG_MAX_GRADIENT_STOPS)
		#define NANOVG_GL_UNIFORMARRAY_BASE_SIZE 12	// up to gradInfo, without the stop arrays
		union {
			struct {
				float scissorMat[12]; // matrices are actually 3 vec4s
				float paintMat[12];
				struct NVGcolor innerCol;
				struct NVGcolor outerCol;
				float scissorExt[2];
				float scissorScale[2];
				float extent[2];
				float radius;
				float feather;
				float strokeMult;
				float strokeThr;
				float texType;
				float type;
				float gradInfo[4];
				float stopData[NVG_MAX_GRADIENT_STOPS][4];
				float stopCol[NVG_MAX_GRADIENT_STOPS][4];
			};
			float uniformArray[NANOVG_GL_UNIFORMARRAY_SIZE][4];
		};
	#endif
};
typedef struct GLNVGfragUniforms GLNVGfragUniforms;

struct GLNVGcontext {
	GLNVGshader shader;
	float grayscale;	// NanoVGX
	GLNVGtexture* textures;
	float view[2];
	int ntextures;
	int ctextures;
	int textureId;
	GLuint vertBuf;
#if defined NANOVG_GL3
	GLuint vertArr;
#endif
#if NANOVG_GL_USE_UNIFORMBUFFER
	GLuint fragBuf;
#endif
	int fragSize;
	int flags;

	// Per frame buffers
	GLNVGcall* calls;
	int ccalls;
	int ncalls;
	GLNVGpath* paths;
	int cpaths;
	int npaths;
	struct NVGvertex* verts;
	int cverts;
	int nverts;
	unsigned char* uniforms;
	int cuniforms;
	int nuniforms;

	// cached state
	#if NANOVG_GL_USE_STATE_FILTER
	GLuint boundTexture;
	GLuint stencilMask;
	GLenum stencilFunc;
	GLint stencilFuncRef;
	GLuint stencilFuncMask;
	GLNVGblend blendFunc;
	#endif

	int dummyTex;

	int dualSource;				// NanoVGX2: the shader has a second output for LCD text
	float devicePixelRatio;		// NanoVGX2

#if NANOVG_GL_SLUG
	// NanoVGX2: layers and clipping (GL3 / GLES3)
	GLNVGshader fxShader;		// composite, blur and shadow passes
	GLint fxLoc[GLNVG_FX_MAX];
	int fxOk;
	GLuint fxVertBuf;
	GLNVGtarget layerTargets[GLNVG_MAX_LAYERS+1];	// [0] unused: depth 0 is the caller's target
	GLNVGtarget clipTarget;
	GLNVGtarget blurTargets[2];
	GLNVGlayerCall* layerCalls;
	int nlayerCalls, clayerCalls;
	int recLayers;				// layers open while recording the frame
	int usesTargets;			// this frame has layer or clip calls
	int clipActive;
	GLint userFbo, userViewport[4];
#endif

	// NanoVGX2: Slug text
	GLNVGshader* curShader;		// program in use during glnvg__renderFlush
#if NANOVG_GL_SLUG
	GLNVGshader slugShader;
	int slugOk;
	GLuint slugCurveTex, slugBandTex;
	int slugCurveCap, slugBandCap;	// allocated texture rows
	GLuint slugVertBuf;
	NVGslugVertex* slugVerts;
	int cslugverts;
	int nslugverts;
#endif
};
typedef struct GLNVGcontext GLNVGcontext;

static int glnvg__maxi(int a, int b) { return a > b ? a : b; }
#if NANOVG_GL_SLUG
static float glnvg__minf(float a, float b) { return a < b ? a : b; }	// NanoVGX2
static float glnvg__maxf(float a, float b) { return a > b ? a : b; }
static float glnvg__absf(float a) { return a >= 0.0f ? a : -a; }
#endif

#ifdef NANOVG_GLES2
static unsigned int glnvg__nearestPow2(unsigned int num)
{
	unsigned n = num > 0 ? num - 1 : 0;
	n |= n >> 1;
	n |= n >> 2;
	n |= n >> 4;
	n |= n >> 8;
	n |= n >> 16;
	n++;
	return n;
}
#endif

static void glnvg__bindTexture(GLNVGcontext* gl, GLuint tex)
{
#if NANOVG_GL_USE_STATE_FILTER
	if (gl->boundTexture != tex) {
		gl->boundTexture = tex;
		glBindTexture(GL_TEXTURE_2D, tex);
	}
#else
	glBindTexture(GL_TEXTURE_2D, tex);
#endif
}

static void glnvg__stencilMask(GLNVGcontext* gl, GLuint mask)
{
#if NANOVG_GL_USE_STATE_FILTER
	if (gl->stencilMask != mask) {
		gl->stencilMask = mask;
		glStencilMask(mask);
	}
#else
	glStencilMask(mask);
#endif
}

static void glnvg__stencilFunc(GLNVGcontext* gl, GLenum func, GLint ref, GLuint mask)
{
#if NANOVG_GL_USE_STATE_FILTER
	if ((gl->stencilFunc != func) ||
		(gl->stencilFuncRef != ref) ||
		(gl->stencilFuncMask != mask)) {

		gl->stencilFunc = func;
		gl->stencilFuncRef = ref;
		gl->stencilFuncMask = mask;
		glStencilFunc(func, ref, mask);
	}
#else
	glStencilFunc(func, ref, mask);
#endif
}
static void glnvg__blendFuncSeparate(GLNVGcontext* gl, const GLNVGblend* blend)
{
#if NANOVG_GL_USE_STATE_FILTER
	if ((gl->blendFunc.srcRGB != blend->srcRGB) ||
		(gl->blendFunc.dstRGB != blend->dstRGB) ||
		(gl->blendFunc.srcAlpha != blend->srcAlpha) ||
		(gl->blendFunc.dstAlpha != blend->dstAlpha)) {

		gl->blendFunc = *blend;
		glBlendFuncSeparate(blend->srcRGB, blend->dstRGB, blend->srcAlpha,blend->dstAlpha);
	}
#else
	glBlendFuncSeparate(blend->srcRGB, blend->dstRGB, blend->srcAlpha,blend->dstAlpha);
#endif
}

static GLNVGtexture* glnvg__allocTexture(GLNVGcontext* gl)
{
	GLNVGtexture* tex = NULL;
	int i;

	for (i = 0; i < gl->ntextures; i++) {
		if (gl->textures[i].id == 0) {
			tex = &gl->textures[i];
			break;
		}
	}
	if (tex == NULL) {
		if (gl->ntextures+1 > gl->ctextures) {
			GLNVGtexture* textures;
			int ctextures = glnvg__maxi(gl->ntextures+1, 4) +  gl->ctextures/2; // 1.5x Overallocate
			textures = (GLNVGtexture*)realloc(gl->textures, sizeof(GLNVGtexture)*ctextures);
			if (textures == NULL) return NULL;
			gl->textures = textures;
			gl->ctextures = ctextures;
		}
		tex = &gl->textures[gl->ntextures++];
	}

	memset(tex, 0, sizeof(*tex));
	tex->id = ++gl->textureId;

	return tex;
}

static GLNVGtexture* glnvg__findTexture(GLNVGcontext* gl, int id)
{
	int i;
	for (i = 0; i < gl->ntextures; i++)
		if (gl->textures[i].id == id)
			return &gl->textures[i];
	return NULL;
}

static int glnvg__deleteTexture(GLNVGcontext* gl, int id)
{
	int i;
	for (i = 0; i < gl->ntextures; i++) {
		if (gl->textures[i].id == id) {
			if (gl->textures[i].tex != 0 && (gl->textures[i].flags & NVG_IMAGE_NODELETE) == 0)
				glDeleteTextures(1, &gl->textures[i].tex);
			memset(&gl->textures[i], 0, sizeof(gl->textures[i]));
			return 1;
		}
	}
	return 0;
}

static void glnvg__dumpShaderError(GLuint shader, const char* name, const char* type)
{
	GLchar str[512+1];
	GLsizei len = 0;
	glGetShaderInfoLog(shader, 512, &len, str);
	if (len > 512) len = 512;
	str[len] = '\0';
	printf("Shader %s/%s error:\n%s\n", name, type, str);
}

static void glnvg__dumpProgramError(GLuint prog, const char* name)
{
	GLchar str[512+1];
	GLsizei len = 0;
	glGetProgramInfoLog(prog, 512, &len, str);
	if (len > 512) len = 512;
	str[len] = '\0';
	printf("Program %s error:\n%s\n", name, str);
}

static void glnvg__checkError(GLNVGcontext* gl, const char* str)
{
	GLenum err;
	if ((gl->flags & NVG_DEBUG) == 0) return;
	err = glGetError();
	if (err != GL_NO_ERROR) {
		printf("Error %08x after %s\n", err, str);
		return;
	}
}

static int glnvg__createShader(GLNVGshader* shader, const char* name, const char* header, const char* opts, const char* vshader, const char* fshader)
{
	GLint status;
	GLuint prog, vert, frag;
	const char* str[3];
	str[0] = header;
	str[1] = opts != NULL ? opts : "";

	memset(shader, 0, sizeof(*shader));

	prog = glCreateProgram();
	vert = glCreateShader(GL_VERTEX_SHADER);
	frag = glCreateShader(GL_FRAGMENT_SHADER);
	str[2] = vshader;
	glShaderSource(vert, 3, str, 0);
	str[2] = fshader;
	glShaderSource(frag, 3, str, 0);

	glCompileShader(vert);
	glGetShaderiv(vert, GL_COMPILE_STATUS, &status);
	if (status != GL_TRUE) {
		glnvg__dumpShaderError(vert, name, "vert");
		goto error;
	}

	glCompileShader(frag);
	glGetShaderiv(frag, GL_COMPILE_STATUS, &status);
	if (status != GL_TRUE) {
		glnvg__dumpShaderError(frag, name, "frag");
		goto error;
	}

	glAttachShader(prog, vert);
	glAttachShader(prog, frag);

	glBindAttribLocation(prog, 0, "vertex");
	glBindAttribLocation(prog, 1, "tcoord");
	glBindAttribLocation(prog, 2, "aband");		// NanoVGX2: Slug
	glBindAttribLocation(prog, 3, "aglyph");
#if defined NANOVG_GL3 && defined GL_ONE_MINUS_SRC1_COLOR
	// NanoVGX2: GLSL 1.50 has no output index qualifier, so bind the dual-source outputs here.
	if (opts != NULL && strstr(opts, "DUAL_SOURCE") != NULL) {
		glBindFragDataLocationIndexed(prog, 0, 0, "outColor");
		glBindFragDataLocationIndexed(prog, 0, 1, "outBlend");
	}
#endif

	glLinkProgram(prog);
	glGetProgramiv(prog, GL_LINK_STATUS, &status);
	if (status != GL_TRUE) {
		glnvg__dumpProgramError(prog, name);
		goto error;
	}

	shader->prog = prog;
	shader->vert = vert;
	shader->frag = frag;

	return 1;

error:
	// NanoVGX: do not leak the GL objects when compiling or linking fails.
	glDeleteProgram(prog);
	glDeleteShader(vert);
	glDeleteShader(frag);
	return 0;
}

static void glnvg__deleteShader(GLNVGshader* shader)
{
	if (shader->prog != 0)
		glDeleteProgram(shader->prog);
	if (shader->vert != 0)
		glDeleteShader(shader->vert);
	if (shader->frag != 0)
		glDeleteShader(shader->frag);
}

static void glnvg__getUniforms(GLNVGshader* shader)
{
	shader->loc[GLNVG_LOC_VIEWSIZE] = glGetUniformLocation(shader->prog, "viewSize");
	shader->loc[GLNVG_LOC_TEX] = glGetUniformLocation(shader->prog, "tex");

#if NANOVG_GL_USE_UNIFORMBUFFER
	shader->loc[GLNVG_LOC_FRAG] = glGetUniformBlockIndex(shader->prog, "frag");
	shader->loc[GLNVG_LOC_GRAYSCALE] = glGetUniformLocation(shader->prog, "grayscale");
#else
	shader->loc[GLNVG_LOC_FRAG] = glGetUniformLocation(shader->prog, "frag");
	shader->loc[GLNVG_LOC_GRAYSCALE] = glGetUniformLocation(shader->prog, "grayscale");
#endif
	shader->loc[GLNVG_LOC_CURVETEX] = glGetUniformLocation(shader->prog, "curveTex");
	shader->loc[GLNVG_LOC_BANDTEX] = glGetUniformLocation(shader->prog, "bandTex");
	shader->loc[GLNVG_LOC_CLIPMASK] = glGetUniformLocation(shader->prog, "clipMask");
	shader->loc[GLNVG_LOC_CLIPPARAMS] = glGetUniformLocation(shader->prog, "clipParams");
	shader->loc[GLNVG_LOC_CLIPSIZE] = glGetUniformLocation(shader->prog, "clipInvSize");
}

static int glnvg__renderCreateTexture(void* uptr, int type, int w, int h, int imageFlags, const unsigned char* data);

// NanoVGX2: dual-source blending support, for LCD text.
#if defined NANOVG_GLES3 || (defined NANOVG_GL3 && defined GL_ONE_MINUS_SRC1_COLOR)
static int glnvg__hasExtension(const char* name)
{
	GLint i, n = 0;
	glGetIntegerv(GL_NUM_EXTENSIONS, &n);
	for (i = 0; i < n; i++) {
		const char* ext = (const char*)glGetStringi(GL_EXTENSIONS, (GLuint)i);
		if (ext != NULL && strcmp(ext, name) == 0) return 1;
	}
	return 0;
}
#endif

#if defined NANOVG_GLES3
#define GLNVG_DUAL_SOURCE_EXT "#extension GL_EXT_blend_func_extended : require\n"
#else
#define GLNVG_DUAL_SOURCE_EXT ""
#endif

static int glnvg__hasDualSource(void)
{
#if defined NANOVG_GLES3
	return glnvg__hasExtension("GL_EXT_blend_func_extended");
#elif defined NANOVG_GL3 && defined GL_ONE_MINUS_SRC1_COLOR
	GLint major = 0, minor = 0;
	glGetIntegerv(GL_MAJOR_VERSION, &major);
	glGetIntegerv(GL_MINOR_VERSION, &minor);
	return major > 3 || (major == 3 && minor >= 3) || glnvg__hasExtension("GL_ARB_blend_func_extended");
#else
	return 0;
#endif
}

static int glnvg__renderCreate(void* uptr)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	int align = 4;

	// TODO: mediump float may not be enough for GLES2 in iOS.
	// see the following discussion: https://github.com/memononen/nanovg/issues/46
	static const char* shaderHeader =
#if defined NANOVG_GL2
		"#define NANOVG_GL2 1\n"
#elif defined NANOVG_GL3
		"#version 150 core\n"
		"#define NANOVG_GL3 1\n"
#elif defined NANOVG_GLES2
		"#version 100\n"
		"#define NANOVG_GL2 1\n"
#elif defined NANOVG_GLES3
		"#version 300 es\n"
		"#define NANOVG_GL3 1\n"
#endif

	"#define MAXSTOPS " GLNVG_STR(NVG_MAX_GRADIENT_STOPS) "\n"
#if NANOVG_GL_SLUG
	"#define CLIP_MASK 1\n"		// NanoVGX2: anti-aliased clipping
#endif
#if NANOVG_GL_USE_UNIFORMBUFFER
	"#define USE_UNIFORMBUFFER 1\n"
#else
	"#define UNIFORMARRAY_SIZE (12+2*MAXSTOPS)\n"
#endif
	"\n";

	static const char* fillVertShader =
		"#ifdef NANOVG_GL3\n"
		"	uniform vec2 viewSize;\n"
		"	in vec2 vertex;\n"
		"	in vec2 tcoord;\n"
		"	out vec2 ftcoord;\n"
		"	out vec2 fpos;\n"
		"#else\n"
		"	uniform vec2 viewSize;\n"
		"	attribute vec2 vertex;\n"
		"	attribute vec2 tcoord;\n"
		"	varying vec2 ftcoord;\n"
		"	varying vec2 fpos;\n"
		"#endif\n"
		"void main(void) {\n"
		"	ftcoord = tcoord;\n"
		"	fpos = vertex;\n"
		"	gl_Position = vec4(2.0*vertex.x/viewSize.x - 1.0, 1.0 - 2.0*vertex.y/viewSize.y, 0, 1);\n"
		"}\n";

#if NANOVG_GL_SLUG
	// NanoVGX2: Slug glyph vertices. The glyph quads are already dilated on the CPU.
	static const char* slugVertShader =
		"	uniform vec2 viewSize;\n"
		"	in vec2 vertex;\n"
		"	in vec2 tcoord;\n"
		"	in vec4 aband;\n"
		"	in vec4 aglyph;\n"
		"	out vec2 ftcoord;\n"
		"	out vec2 fpos;\n"
		"	out vec2 fem;\n"
		"	flat out vec4 fband;\n"
		"	flat out vec4 fglyph;\n"
		"void main(void) {\n"
		"	ftcoord = vec2(0.5, 1.0);	// neutral for the EDGE_AA stroke mask\n"
		"	fem = tcoord;\n"
		"	fpos = vertex;\n"
		"	fband = aband;\n"
		"	fglyph = aglyph;\n"
		"	gl_Position = vec4(2.0*vertex.x/viewSize.x - 1.0, 1.0 - 2.0*vertex.y/viewSize.y, 0, 1);\n"
		"}\n";
#endif

#if NANOVG_GL_SLUG
	// NanoVGX2: layer passes. Mode 0 composites a texture, 1 is one direction of a separable
	// Gaussian blur, 2 composites a drop shadow (the texture's alpha in a colour).
	static const char* fxVertShader =
		"in vec2 vertex;\n"
		"void main(void) {\n"
		"	gl_Position = vec4(vertex, 0.0, 1.0);\n"
		"}\n";
	static const char* fxFragShader =
		"#ifdef GL_ES\n"
		"precision highp float;\n"
		"#endif\n"
		"uniform sampler2D src;\n"
		"uniform int fxMode;\n"
		"uniform vec4 fxColor;\n"
		"uniform float fxOpacity;\n"
		"uniform vec2 fxOrigin;\n"
		"uniform vec2 fxInvSize;\n"
		"uniform vec2 fxDir;\n"
		"uniform float fxSigma;\n"
		"uniform float grayscale;\n"
		"uniform sampler2D clipMask;\n"
		"uniform vec4 clipParams;\n"
		"uniform vec2 clipInvSize;\n"
		"out vec4 outColor;\n"
		"void main(void) {\n"
		"	vec2 uv = (gl_FragCoord.xy - fxOrigin) * fxInvSize;\n"
		"	vec4 c;\n"
		"	if (fxMode == 1) {\n"
		"		// Pairs of taps share one linear fetch, placed between them by weight.\n"
		"		int r = int(min(ceil(fxSigma * 3.0), 128.0));\n"
		"		float k = -0.5 / (fxSigma * fxSigma);\n"
		"		float wsum = 1.0;\n"
		"		c = texture(src, uv);\n"
		"		for (int i = 1; i <= r; i += 2) {\n"
		"			float w1 = exp(k * float(i*i));\n"
		"			float w2 = exp(k * float((i+1)*(i+1)));\n"
		"			float w = w1 + w2;\n"
		"			vec2 o = fxDir * (float(i) + w2 / w);\n"
		"			c += (texture(src, uv + o) + texture(src, uv - o)) * w;\n"
		"			wsum += 2.0 * w;\n"
		"		}\n"
		"		outColor = c / wsum;\n"
		"		return;\n"
		"	}\n"
		"	c = texture(src, uv);\n"
		"	if (fxMode == 2) c = fxColor * c.a;\n"
		"	if (clipParams.x > 0.5) c *= texture(clipMask, (gl_FragCoord.xy - clipParams.yz) * clipInvSize).r;\n"
		"	c *= fxOpacity;\n"
		"	if (grayscale > 0.5) c.rgb = vec3(dot(c.rgb, vec3(0.2126, 0.7152, 0.0722)));\n"
		"	outColor = c;\n"
		"}\n";
#endif

	static const char* fillFragShader =
		"#ifdef GL_ES\n"
		"#if defined(GL_FRAGMENT_PRECISION_HIGH) || defined(NANOVG_GL3)\n"
		" precision highp float;\n"
		"#else\n"
		" precision mediump float;\n"
		"#endif\n"
		"#endif\n"
		"#ifdef NANOVG_GL3\n"
		"#ifdef USE_UNIFORMBUFFER\n"
		"	layout(std140) uniform frag {\n"
		"		mat3 scissorMat;\n"
		"		mat3 paintMat;\n"
		"		vec4 innerCol;\n"
		"		vec4 outerCol;\n"
		"		vec2 scissorExt;\n"
		"		vec2 scissorScale;\n"
		"		vec2 extent;\n"
		"		float radius;\n"
		"		float feather;\n"
		"		float strokeMult;\n"
		"		float strokeThr;\n"
		"		int texType;\n"
		"		int type;\n"
		"		vec4 gradInfo;\n"
		"		vec4 stopData[MAXSTOPS];\n"
		"		vec4 stopCol[MAXSTOPS];\n"
		"	};\n"
		"#else\n" // NANOVG_GL3 && !USE_UNIFORMBUFFER
		"	uniform vec4 frag[UNIFORMARRAY_SIZE];\n"
		"#endif\n"
		"	uniform sampler2D tex;\n"
		"	uniform float grayscale;\n"
		"	in vec2 ftcoord;\n"
		"	in vec2 fpos;\n"
		"#ifdef DUAL_SOURCE\n"	// NanoVGX2: second output, the per-channel blend factor of LCD text
		"#ifdef GL_ES\n"
		"	layout(location = 0, index = 0) out vec4 outColor;\n"
		"	layout(location = 0, index = 1) out vec4 outBlend;\n"
		"#else\n"
		"	out vec4 outColor;\n"
		"	out vec4 outBlend;\n"
		"#endif\n"
		"#else\n"
		"	out vec4 outColor;\n"
		"#endif\n"
		"#else\n" // !NANOVG_GL3
		"	uniform vec4 frag[UNIFORMARRAY_SIZE];\n"
		"	uniform sampler2D tex;\n"
		"	uniform float grayscale;\n"
		"	varying vec2 ftcoord;\n"
		"	varying vec2 fpos;\n"
		"#endif\n"
		"#ifndef USE_UNIFORMBUFFER\n"
		"	#define scissorMat mat3(frag[0].xyz, frag[1].xyz, frag[2].xyz)\n"
		"	#define paintMat mat3(frag[3].xyz, frag[4].xyz, frag[5].xyz)\n"
		"	#define innerCol frag[6]\n"
		"	#define outerCol frag[7]\n"
		"	#define scissorExt frag[8].xy\n"
		"	#define scissorScale frag[8].zw\n"
		"	#define extent frag[9].xy\n"
		"	#define radius frag[9].z\n"
		"	#define feather frag[9].w\n"
		"	#define strokeMult frag[10].x\n"
		"	#define strokeThr frag[10].y\n"
		"	#define texType int(frag[10].z)\n"
		"	#define type int(frag[10].w)\n"
		"	#define gradInfo frag[11]\n"
		"	#define STOPDATA(i) frag[12+(i)]\n"
		"	#define STOPCOL(i) frag[12+MAXSTOPS+(i)]\n"
		"#else\n"
		"	#define STOPDATA(i) stopData[i]\n"
		"	#define STOPCOL(i) stopCol[i]\n"
		"#endif\n"
		"#ifdef NANOVG_GL3\n"
		"	#define TEXTURE texture\n"
		"#else\n"
		"	#define TEXTURE texture2D\n"
		"#endif\n"
		"\n"
		"#ifdef CLIP_MASK\n"
		"// NanoVGX2: clip mask coverage; clipParams = (enabled, target origin x, y).\n"
		"uniform sampler2D clipMask;\n"
		"uniform vec4 clipParams;\n"
		"uniform vec2 clipInvSize;\n"
		"float clipCoverage() {\n"
		"	return clipParams.x > 0.5 ? texture(clipMask, (gl_FragCoord.xy - clipParams.yz) * clipInvSize).r : 1.0;\n"
		"}\n"
		"#endif\n"
		"\n"
		"float sdroundrect(vec2 pt, vec2 ext, float rad) {\n"
		"	vec2 ext2 = ext - vec2(rad,rad);\n"
		"	vec2 d = abs(pt) - ext2;\n"
		"	return min(max(d.x,d.y),0.0) + length(max(d,0.0)) - rad;\n"
		"}\n"
		"\n"
		"// Scissoring\n"
		"float scissorMask(vec2 p) {\n"
		"	vec2 sc = (abs((scissorMat * vec3(p,1.0)).xy) - scissorExt);\n"
		"	sc = vec2(0.5,0.5) - sc * scissorScale;\n"
		"	return clamp(sc.x,0.0,1.0) * clamp(sc.y,0.0,1.0);\n"
		"}\n"
		"// NanoVGX: color of a multi-stop gradient at gradient position t.\n"
		"vec4 stopsColor(float t) {\n"
		"	int n = int(gradInfo.y);\n"
		"	vec4 last = STOPCOL(0);\n"
		"	if (t <= STOPDATA(0).x) return last;\n"
		"	for (int i = 0; i < MAXSTOPS-1; i++) {\n"
		"		if (i >= n-1) break;\n"
		"		if (t <= STOPDATA(i+1).x) {\n"
		"			float o0 = STOPDATA(i).x;\n"
		"			float span = STOPDATA(i+1).x - o0;\n"
		"			float f = span > 0.0 ? (t - o0) / span : 1.0;\n"
		"			float e = STOPDATA(i).y;\n"
		"			if (e != 1.0) f = pow(f, e);\n"
		"			return mix(STOPCOL(i), STOPCOL(i+1), f);\n"
		"		}\n"
		"		last = STOPCOL(i+1);\n"
		"	}\n"
		"	return last;\n"
		"}\n"
		"// NanoVGX: linear (1), radial (2) or conic (3) gradient color at p, tinted by innerCol.\n"
		"vec4 gradientColor(vec2 p) {\n"
		"	vec2 pt = (paintMat * vec3(p,1.0)).xy;\n"
		"	float t;\n"
		"	if (gradInfo.x < 1.5) t = pt.x;\n"
		"	else if (gradInfo.x < 2.5) t = length(pt);\n"
		"	else t = fract(atan(pt.y, pt.x) * 0.15915494309);\n"
		"	float t0 = STOPDATA(0).z;\n"
		"	float t1 = STOPDATA(0).w;\n"
		"	if (gradInfo.z > 0.5 && t1 > t0) t = t0 + mod(t - t0, t1 - t0);\n"
		"	vec4 color;\n"
		"	if (gradInfo.w > 0.5) {\n"
		"		float u = t1 > t0 ? clamp((t - t0) / (t1 - t0), 0.0, 1.0) : 0.0;\n"
		"		color = TEXTURE(tex, vec2(u, 0.5));\n"
		"	} else {\n"
		"		color = stopsColor(t);\n"
		"	}\n"
		"	return color * innerCol;\n"
		"}\n"
		"\n"
		"#ifdef SLUG\n"
		"// NanoVGX2: Slug glyph coverage. Port of the reference pixel shader for the Slug\n"
		"// algorithm, https://github.com/EricLengyel/Slug, Copyright 2017 Eric Lengyel (MIT).\n"
		"#ifdef GL_ES\n"
		"precision highp int;\n"
		"#endif\n"
		"uniform highp sampler2D curveTex;\n"
		"uniform highp usampler2D bandTex;\n"
		"in vec2 fem;\n"
		"flat in vec4 fband;\n"
		"flat in vec4 fglyph;\n"
		"// Which roots of a sample-relative curve change the winding number (bits 0 and 8),\n"
		"// from the signs of the three control point coordinates.\n"
		"uint slugRootCode(float y1, float y2, float y3) {\n"
		"	uint shift = (y1 < 0.0 ? 1u : 0u) | (y2 < 0.0 ? 2u : 0u) | (y3 < 0.0 ? 4u : 0u);\n"
		"	return (0x2E74u >> shift) & 0x0101u;\n"
		"}\n"
		"// x coordinates where the curve crosses y = 0.\n"
		"vec2 slugSolveHoriz(vec4 p12, vec2 p3) {\n"
		"	vec2 a = p12.xy - p12.zw * 2.0 + p3;\n"
		"	vec2 b = p12.xy - p12.zw;\n"
		"	float d = sqrt(max(b.y * b.y - a.y * p12.y, 0.0));\n"
		"	float t1 = (b.y - d) / a.y;\n"
		"	float t2 = (b.y + d) / a.y;\n"
		"	if (abs(a.y) < 1.0 / 65536.0) { t1 = p12.y * 0.5 / b.y; t2 = t1; }\n"
		"	return vec2((a.x * t1 - b.x * 2.0) * t1 + p12.x, (a.x * t2 - b.x * 2.0) * t2 + p12.x);\n"
		"}\n"
		"// y coordinates where the curve crosses x = 0.\n"
		"vec2 slugSolveVert(vec4 p12, vec2 p3) {\n"
		"	vec2 a = p12.xy - p12.zw * 2.0 + p3;\n"
		"	vec2 b = p12.xy - p12.zw;\n"
		"	float d = sqrt(max(b.x * b.x - a.x * p12.x, 0.0));\n"
		"	float t1 = (b.x - d) / a.x;\n"
		"	float t2 = (b.x + d) / a.x;\n"
		"	if (abs(a.x) < 1.0 / 65536.0) { t1 = p12.x * 0.5 / b.x; t2 = t1; }\n"
		"	return vec2((a.y * t1 - b.y * 2.0) * t1 + p12.y, (a.y * t2 - b.y * 2.0) * t2 + p12.y);\n"
		"}\n"
		"ivec2 slugBandLoc(ivec2 glyphLoc, uint offset) {\n"
		"	ivec2 loc = ivec2(glyphLoc.x + int(offset), glyphLoc.y);\n"
		"	loc.y += loc.x >> SLUG_LOG_W;\n"
		"	loc.x &= (1 << SLUG_LOG_W) - 1;\n"
		"	return loc;\n"
		"}\n"
		"// pixelsPerEm comes from fwidth(rc), taken at the start of main(): derivatives are\n"
		"// undefined after the conditional discard of EDGE_AA.\n"
		"float slugCoverage(vec2 rc, vec2 pixelsPerEm) {\n"
		"	ivec4 glyphData = ivec4(fglyph);\n"
		"	ivec2 bandMax = ivec2(glyphData.z, glyphData.w & 0xFF);\n"
		"	ivec2 bandIndex = clamp(ivec2(rc * fband.xy + fband.zw), ivec2(0, 0), bandMax);\n"
		"	ivec2 glyphLoc = glyphData.xy;\n"
		"	float xcov = 0.0, xwgt = 0.0, ycov = 0.0, ywgt = 0.0;\n"
		"	// Horizontal ray. Curves are sorted by descending max x.\n"
		"	uvec2 hband = texelFetch(bandTex, ivec2(glyphLoc.x + bandIndex.y, glyphLoc.y), 0).xy;\n"
		"	ivec2 hloc = slugBandLoc(glyphLoc, hband.y);\n"
		"	for (int i = 0; i < int(hband.x); i++) {\n"
		"		ivec2 cl = ivec2(texelFetch(bandTex, ivec2(hloc.x + i, hloc.y), 0).xy);\n"
		"		vec4 p12 = texelFetch(curveTex, cl, 0) - vec4(rc, rc);\n"
		"		vec2 p3 = texelFetch(curveTex, ivec2(cl.x + 1, cl.y), 0).xy - rc;\n"
		"		if (max(max(p12.x, p12.z), p3.x) * pixelsPerEm.x < -0.5) break;\n"
		"		uint code = slugRootCode(p12.y, p12.w, p3.y);\n"
		"		if (code != 0u) {\n"
		"			vec2 r = slugSolveHoriz(p12, p3) * pixelsPerEm.x;\n"
		"			if ((code & 1u) != 0u) {\n"
		"				xcov += clamp(r.x + 0.5, 0.0, 1.0);\n"
		"				xwgt = max(xwgt, clamp(1.0 - abs(r.x) * 2.0, 0.0, 1.0));\n"
		"			}\n"
		"			if (code > 1u) {\n"
		"				xcov -= clamp(r.y + 0.5, 0.0, 1.0);\n"
		"				xwgt = max(xwgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));\n"
		"			}\n"
		"		}\n"
		"	}\n"
		"	// Vertical ray. Its band headers follow the horizontal ones.\n"
		"	uvec2 vband = texelFetch(bandTex, ivec2(glyphLoc.x + bandMax.y + 1 + bandIndex.x, glyphLoc.y), 0).xy;\n"
		"	ivec2 vloc = slugBandLoc(glyphLoc, vband.y);\n"
		"	for (int i = 0; i < int(vband.x); i++) {\n"
		"		ivec2 cl = ivec2(texelFetch(bandTex, ivec2(vloc.x + i, vloc.y), 0).xy);\n"
		"		vec4 p12 = texelFetch(curveTex, cl, 0) - vec4(rc, rc);\n"
		"		vec2 p3 = texelFetch(curveTex, ivec2(cl.x + 1, cl.y), 0).xy - rc;\n"
		"		if (max(max(p12.y, p12.w), p3.y) * pixelsPerEm.y < -0.5) break;\n"
		"		uint code = slugRootCode(p12.x, p12.z, p3.x);\n"
		"		if (code != 0u) {\n"
		"			vec2 r = slugSolveVert(p12, p3) * pixelsPerEm.y;\n"
		"			if ((code & 1u) != 0u) {\n"
		"				ycov -= clamp(r.x + 0.5, 0.0, 1.0);\n"
		"				ywgt = max(ywgt, clamp(1.0 - abs(r.x) * 2.0, 0.0, 1.0));\n"
		"			}\n"
		"			if (code > 1u) {\n"
		"				ycov += clamp(r.y + 0.5, 0.0, 1.0);\n"
		"				ywgt = max(ywgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));\n"
		"			}\n"
		"		}\n"
		"	}\n"
		"	// Weighted mix of both rays; nonzero fill rule.\n"
		"	float coverage = max(abs(xcov * xwgt + ycov * ywgt) / max(xwgt + ywgt, 1.0 / 65536.0), min(abs(xcov), abs(ycov)));\n"
		"	return clamp(coverage, 0.0, 1.0);\n"
		"}\n"
		"#endif\n"
		"\n"
		"// NanoVGX2: text coverage adjustment (nvgTextContrast), in extent.x for text draws.\n"
		"// Linear version from https://arkanis.de/weblog/2023-08-14-simple-good-quality-subpixel-text-rendering-in-opengl-with-stb-truetype-and-dual-source-blending/\n"
		"vec3 textContrast(vec3 c) {\n"
		"	float k = extent.x;\n"
		"	return k >= 0.0 ? min(c * (1.0 + k), 1.0) : max(1.0 - (1.0 - c) * (1.0 - k), 0.0);\n"
		"}\n"
		"\n"
		"#ifdef EDGE_AA\n"
		"// Stroke - from [0..1] to clipped pyramid, where the slope is 1px.\n"
		"float strokeMask() {\n"
		"	return min(1.0, (1.0-abs(ftcoord.x*2.0-1.0))*strokeMult) * min(1.0, ftcoord.y);\n"
		"}\n"
		"#endif\n"
		"\n"
		"void main(void) {\n"
		"   vec4 result;\n"
		"	vec3 lcdBlend = vec3(-1.0);	// NanoVGX2: per-channel blend factor, when >= 0\n"
		"#ifdef SLUG\n"
		"	vec2 slugPixelsPerEm = 1.0 / fwidth(fem);\n"
		"#endif\n"
		"	float scissor = scissorMask(fpos);\n"
		"#ifdef EDGE_AA\n"
		"	float strokeAlpha = strokeMask();\n"
		"	if (strokeAlpha < strokeThr) discard;\n"
		"#else\n"
		"	float strokeAlpha = 1.0;\n"
		"#endif\n"
		"	if (type == 0) {			// Gradient\n"
		"		// Calculate gradient color using box gradient\n"
		"		vec2 pt = (paintMat * vec3(fpos,1.0)).xy;\n"
		"		float d = clamp((sdroundrect(pt, extent, radius) + feather*0.5) / feather, 0.0, 1.0);\n"
		"		vec4 color = mix(innerCol,outerCol,d);\n"
		"		// Combine alpha\n"
		"		color *= strokeAlpha * scissor;\n"
		"		result = color;\n"
		"	} else if (type == 1) {		// Image\n"
		"		// Calculate color fron texture\n"
		"		vec2 pt = (paintMat * vec3(fpos,1.0)).xy / extent;\n"
		"#ifdef NANOVG_GL3\n"
		"		vec4 color = texture(tex, pt);\n"
		"#else\n"
		"		vec4 color = texture2D(tex, pt);\n"
		"#endif\n"
		"		if (texType == 1) color = vec4(color.xyz*color.w,color.w);"
		"		if (texType == 2) color = vec4(color.x);"
		"		// Apply color tint and alpha.\n"
		"		color *= innerCol;\n"
		"		// Combine alpha\n"
		"		color *= strokeAlpha * scissor;\n"
		"		result = color;\n"
		"	} else if (type == 2) {		// Stencil fill\n"
		"		result = vec4(1,1,1,1);\n"
		"	} else if (type == 3) {		// Textured tris\n"
		"#ifdef NANOVG_GL3\n"
		"		vec4 color = texture(tex, ftcoord);\n"
		"#else\n"
		"		vec4 color = texture2D(tex, ftcoord);\n"
		"#endif\n"
		"		if (texType == 1) color = vec4(color.xyz*color.w,color.w);"
		"		if (texType == 2) color = vec4(textContrast(vec3(color.x)).x);"
		"		color *= scissor;\n"
		"		if (gradInfo.x > 0.5) result = color * gradientColor(fpos);\n"
		"		else result = color * innerCol;\n"
		"	} else if (type == 4) {		// NanoVGX multi-stop gradient\n"
		"		result = gradientColor(fpos) * strokeAlpha * scissor;\n"
		"#ifdef SLUG\n"
		"	} else if (type == 5) {		// NanoVGX2 Slug text\n"
		"		vec4 color = gradInfo.x > 0.5 ? gradientColor(fpos) : innerCol;\n"
		"		result = color * (textContrast(vec3(slugCoverage(fem, slugPixelsPerEm))).x * scissor);\n"
		"#endif\n"
		"	} else if (type == 6) {		// NanoVGX2 LCD text: R, G, B coverage in 3 texels per pixel\n"
		"		vec3 cov = textContrast(vec3(TEXTURE(tex, ftcoord - vec2(radius, 0.0)).x, TEXTURE(tex, ftcoord).x,\n"
		"						TEXTURE(tex, ftcoord + vec2(radius, 0.0)).x)) * scissor;\n"
		"		vec4 color = gradInfo.x > 0.5 ? gradientColor(fpos) : innerCol;\n"
		"		float avg = (cov.r + cov.g + cov.b) / 3.0;\n"
		"		result = color * avg;\n"
		"		if (feather > 0.5) {	// subpixel: color is premultiplied, so dst*(1 - a*cov) per channel\n"
		"			result = vec4(color.rgb * cov, color.a * avg);\n"
		"			lcdBlend = color.a * cov;\n"
		"		}\n"
		"	}\n"
		"#ifdef CLIP_MASK\n"
		"	{\n"
		"		float clipCov = clipCoverage();\n"
		"		result *= clipCov;\n"
		"		if (lcdBlend.r >= 0.0) lcdBlend *= clipCov;\n"
		"	}\n"
		"#endif\n"
		"	// NanoVGX: luminance of the (premultiplied) result\n"
		"	if (grayscale > 0.5) {\n"
		"		result.rgb = vec3(dot(result.rgb, vec3(0.2126, 0.7152, 0.0722)));\n"
		"		if (lcdBlend.r >= 0.0) lcdBlend = vec3(dot(lcdBlend, vec3(0.2126, 0.7152, 0.0722)));\n"
		"	}\n"
		"#ifdef DUAL_SOURCE\n"
		"	outBlend = lcdBlend.r >= 0.0 ? vec4(lcdBlend, result.a) : vec4(result.a);\n"
		"#endif\n"
		"#ifdef NANOVG_GL3\n"
		"	outColor = result;\n"
		"#else\n"
		"	gl_FragColor = result;\n"
		"#endif\n"
		"}\n";

	glnvg__checkError(gl, "init");

	{
		const char* aa = (gl->flags & NVG_ANTIALIAS) ? "#define EDGE_AA 1\n" : "";
		// NanoVGX2: with dual-source blending, LCD text blends each colour channel separately.
		gl->dualSource = glnvg__hasDualSource();
		if (gl->dualSource) {
			char opts[160];
			snprintf(opts, sizeof(opts), "%s#define DUAL_SOURCE 1\n%s", aa, GLNVG_DUAL_SOURCE_EXT);
			if (glnvg__createShader(&gl->shader, "shader", shaderHeader, opts, fillVertShader, fillFragShader) == 0)
				gl->dualSource = 0;
		}
		if (!gl->dualSource &&
			glnvg__createShader(&gl->shader, "shader", shaderHeader, aa, fillVertShader, fillFragShader) == 0)
			return 0;
	}

	glnvg__checkError(gl, "uniform locations");
	glnvg__getUniforms(&gl->shader);
	gl->curShader = &gl->shader;

#if NANOVG_GL_SLUG
	// NanoVGX2: Slug text program. If it does not compile, Slug fonts use the atlas.
	{
		const char* slugOpts = (gl->flags & NVG_ANTIALIAS)
			? "#define EDGE_AA 1\n#define SLUG 1\n#define SLUG_LOG_W " GLNVG_STR(NVG_SLUG_TEXTURE_WIDTH_LOG2) "\n"
			: "#define SLUG 1\n#define SLUG_LOG_W " GLNVG_STR(NVG_SLUG_TEXTURE_WIDTH_LOG2) "\n";
		gl->slugOk = glnvg__createShader(&gl->slugShader, "slug", shaderHeader, slugOpts, slugVertShader, fillFragShader);
		if (gl->slugOk) {
			glnvg__getUniforms(&gl->slugShader);
#if NANOVG_GL_USE_UNIFORMBUFFER
			glUniformBlockBinding(gl->slugShader.prog, gl->slugShader.loc[GLNVG_LOC_FRAG], GLNVG_FRAG_BINDING);
#endif
			glGenBuffers(1, &gl->slugVertBuf);
		}
	}

	// NanoVGX2: layer and clip passes. Without them, layers and clipping are not offered.
	gl->fxOk = glnvg__createShader(&gl->fxShader, "fx", shaderHeader, NULL, fxVertShader, fxFragShader);
	if (gl->fxOk) {
		static const char* names[GLNVG_FX_MAX] = {
			"src", "fxMode", "fxColor", "fxOpacity", "fxOrigin", "fxInvSize", "fxDir", "fxSigma", "grayscale"
		};
		int i;
		glnvg__getUniforms(&gl->fxShader);
		for (i = 0; i < GLNVG_FX_MAX; i++)
			gl->fxLoc[i] = glGetUniformLocation(gl->fxShader.prog, names[i]);
		glGenBuffers(1, &gl->fxVertBuf);
	}
#endif

	// Create dynamic vertex array
#if defined NANOVG_GL3
	glGenVertexArrays(1, &gl->vertArr);
#endif
	glGenBuffers(1, &gl->vertBuf);

#if NANOVG_GL_USE_UNIFORMBUFFER
	// Create UBOs
	glUniformBlockBinding(gl->shader.prog, gl->shader.loc[GLNVG_LOC_FRAG], GLNVG_FRAG_BINDING);
	glGenBuffers(1, &gl->fragBuf);
	glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &align);
#endif
	gl->fragSize = sizeof(GLNVGfragUniforms) + align - sizeof(GLNVGfragUniforms) % align;

	// Some platforms does not allow to have samples to unset textures.
	// Create empty one which is bound when there's no texture specified.
	gl->dummyTex = glnvg__renderCreateTexture(gl, NVG_TEXTURE_ALPHA, 1, 1, 0, NULL);

	glnvg__checkError(gl, "create done");

	glFinish();

	return 1;
}

static int glnvg__renderCreateTexture(void* uptr, int type, int w, int h, int imageFlags, const unsigned char* data)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGtexture* tex = glnvg__allocTexture(gl);

	if (tex == NULL) return 0;

#ifdef NANOVG_GLES2
	// Check for non-power of 2.
	if (glnvg__nearestPow2(w) != (unsigned int)w || glnvg__nearestPow2(h) != (unsigned int)h) {
		// No repeat
		if ((imageFlags & NVG_IMAGE_REPEATX) != 0 || (imageFlags & NVG_IMAGE_REPEATY) != 0) {
			printf("Repeat X/Y is not supported for non power-of-two textures (%d x %d)\n", w, h);
			imageFlags &= ~(NVG_IMAGE_REPEATX | NVG_IMAGE_REPEATY);
		}
		// No mips.
		if (imageFlags & NVG_IMAGE_GENERATE_MIPMAPS) {
			printf("Mip-maps is not support for non power-of-two textures (%d x %d)\n", w, h);
			imageFlags &= ~NVG_IMAGE_GENERATE_MIPMAPS;
		}
	}
#endif

	glGenTextures(1, &tex->tex);
	tex->width = w;
	tex->height = h;
	tex->type = type;
	tex->flags = imageFlags;
	glnvg__bindTexture(gl, tex->tex);

	glPixelStorei(GL_UNPACK_ALIGNMENT,1);
#ifndef NANOVG_GLES2
	glPixelStorei(GL_UNPACK_ROW_LENGTH, tex->width);
	glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
	glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
#endif

#if defined (NANOVG_GL2)
	// GL 1.4 and later has support for generating mipmaps using a tex parameter.
	if (imageFlags & NVG_IMAGE_GENERATE_MIPMAPS) {
		glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
	}
#endif

	if (type == NVG_TEXTURE_RGBA)
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
	else
#if defined(NANOVG_GLES2) || defined (NANOVG_GL2)
		glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, w, h, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, data);
#elif defined(NANOVG_GLES3)
		glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, data);
#else
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, data);
#endif

	if (imageFlags & NVG_IMAGE_GENERATE_MIPMAPS) {
		if (imageFlags & NVG_IMAGE_NEAREST) {
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
		} else {
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		}
	} else {
		if (imageFlags & NVG_IMAGE_NEAREST) {
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		} else {
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		}
	}

	if (imageFlags & NVG_IMAGE_NEAREST) {
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	} else {
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	}

	if (imageFlags & NVG_IMAGE_REPEATX)
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	else
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);

	if (imageFlags & NVG_IMAGE_REPEATY)
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	else
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
#ifndef NANOVG_GLES2
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
	glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
#endif

	// The new way to build mipmaps on GLES and GL3
#if !defined(NANOVG_GL2)
	if (imageFlags & NVG_IMAGE_GENERATE_MIPMAPS) {
		glGenerateMipmap(GL_TEXTURE_2D);
	}
#endif

	glnvg__checkError(gl, "create tex");
	glnvg__bindTexture(gl, 0);

	return tex->id;
}


static int glnvg__renderDeleteTexture(void* uptr, int image)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	return glnvg__deleteTexture(gl, image);
}

static int glnvg__renderUpdateTexture(void* uptr, int image, int x, int y, int w, int h, const unsigned char* data)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGtexture* tex = glnvg__findTexture(gl, image);

	if (tex == NULL) return 0;
	glnvg__bindTexture(gl, tex->tex);

	glPixelStorei(GL_UNPACK_ALIGNMENT,1);

#ifndef NANOVG_GLES2
	glPixelStorei(GL_UNPACK_ROW_LENGTH, tex->width);
	glPixelStorei(GL_UNPACK_SKIP_PIXELS, x);
	glPixelStorei(GL_UNPACK_SKIP_ROWS, y);
#else
	// No support for all of skip, need to update a whole row at a time.
	if (tex->type == NVG_TEXTURE_RGBA)
		data += y*tex->width*4;
	else
		data += y*tex->width;
	x = 0;
	w = tex->width;
#endif

	if (tex->type == NVG_TEXTURE_RGBA)
		glTexSubImage2D(GL_TEXTURE_2D, 0, x,y, w,h, GL_RGBA, GL_UNSIGNED_BYTE, data);
	else
#if defined(NANOVG_GLES2) || defined(NANOVG_GL2)
		glTexSubImage2D(GL_TEXTURE_2D, 0, x,y, w,h, GL_LUMINANCE, GL_UNSIGNED_BYTE, data);
#else
		glTexSubImage2D(GL_TEXTURE_2D, 0, x,y, w,h, GL_RED, GL_UNSIGNED_BYTE, data);
#endif

	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
#ifndef NANOVG_GLES2
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
	glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
#endif

	glnvg__bindTexture(gl, 0);

	return 1;
}

static int glnvg__renderGetTextureSize(void* uptr, int image, int* w, int* h)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGtexture* tex = glnvg__findTexture(gl, image);
	if (tex == NULL) return 0;
	*w = tex->width;
	*h = tex->height;
	return 1;
}

static void glnvg__xformToMat3x4(float* m3, float* t)
{
	m3[0] = t[0];
	m3[1] = t[1];
	m3[2] = 0.0f;
	m3[3] = 0.0f;
	m3[4] = t[2];
	m3[5] = t[3];
	m3[6] = 0.0f;
	m3[7] = 0.0f;
	m3[8] = t[4];
	m3[9] = t[5];
	m3[10] = 1.0f;
	m3[11] = 0.0f;
}

static NVGcolor glnvg__premulColor(NVGcolor c)
{
	c.r *= c.a;
	c.g *= c.a;
	c.b *= c.a;
	return c;
}

static int glnvg__convertPaint(GLNVGcontext* gl, GLNVGfragUniforms* frag, NVGpaint* paint,
							   NVGscissor* scissor, float width, float fringe, float strokeThr)
{
	GLNVGtexture* tex = NULL;
	float invxform[6];

	memset(frag, 0, sizeof(*frag));

	frag->innerCol = glnvg__premulColor(paint->innerColor);
	frag->outerCol = glnvg__premulColor(paint->outerColor);

	if (scissor->extent[0] < -0.5f || scissor->extent[1] < -0.5f) {
		memset(frag->scissorMat, 0, sizeof(frag->scissorMat));
		frag->scissorExt[0] = 1.0f;
		frag->scissorExt[1] = 1.0f;
		frag->scissorScale[0] = 1.0f;
		frag->scissorScale[1] = 1.0f;
	} else {
		nvgTransformInverse(invxform, scissor->xform);
		glnvg__xformToMat3x4(frag->scissorMat, invxform);
		frag->scissorExt[0] = scissor->extent[0];
		frag->scissorExt[1] = scissor->extent[1];
		frag->scissorScale[0] = sqrtf(scissor->xform[0]*scissor->xform[0] + scissor->xform[2]*scissor->xform[2]) / fringe;
		frag->scissorScale[1] = sqrtf(scissor->xform[1]*scissor->xform[1] + scissor->xform[3]*scissor->xform[3]) / fringe;
	}

	memcpy(frag->extent, paint->extent, sizeof(frag->extent));
	frag->strokeMult = (width*0.5f + fringe*0.5f) / fringe;
	frag->strokeThr = strokeThr;

	if (paint->gradType != NVG_GRADIENT_NONE) {
		int i, n = paint->nstops;
		frag->type = NSVG_SHADER_FILLSTOPS;
		frag->gradInfo[0] = (float)paint->gradType;
		frag->gradInfo[1] = (float)n;
		frag->gradInfo[2] = (paint->gradFlags & NVG_GRADIENT_REPEAT) ? 1.0f : 0.0f;
		frag->gradInfo[3] = n == 0 ? 1.0f : 0.0f;
		if (n == 0) {
			// Color ramp texture covering [rampStart, rampEnd].
			if (glnvg__findTexture(gl, paint->image) == NULL) return 0;
			frag->stopData[0][2] = paint->rampStart;
			frag->stopData[0][3] = paint->rampEnd;
		} else {
			for (i = 0; i < n; i++) {
				NVGcolor c = glnvg__premulColor(paint->stopColors[i]);
				frag->stopData[i][0] = paint->stopOffsets[i];
				frag->stopData[i][1] = paint->stopHintExps[i];
				frag->stopCol[i][0] = c.r;
				frag->stopCol[i][1] = c.g;
				frag->stopCol[i][2] = c.b;
				frag->stopCol[i][3] = c.a;
			}
			frag->stopData[0][2] = paint->stopOffsets[0];
			frag->stopData[0][3] = paint->stopOffsets[n-1];
			// Text: the image is the font atlas sampled by the triangle shader.
			if (paint->image != 0 && (tex = glnvg__findTexture(gl, paint->image)) != NULL) {
				#if NANOVG_GL_USE_UNIFORMBUFFER
				frag->texType = tex->type == NVG_TEXTURE_RGBA ? ((tex->flags & NVG_IMAGE_PREMULTIPLIED) ? 0 : 1) : 2;
				#else
				frag->texType = tex->type == NVG_TEXTURE_RGBA ? ((tex->flags & NVG_IMAGE_PREMULTIPLIED) ? 0.0f : 1.0f) : 2.0f;
				#endif
			}
		}
		nvgTransformInverse(invxform, paint->xform);
	} else if (paint->image != 0) {
		tex = glnvg__findTexture(gl, paint->image);
		if (tex == NULL) return 0;
		if ((tex->flags & NVG_IMAGE_FLIPY) != 0) {
			float m1[6], m2[6];
			nvgTransformTranslate(m1, 0.0f, frag->extent[1] * 0.5f);
			nvgTransformMultiply(m1, paint->xform);
			nvgTransformScale(m2, 1.0f, -1.0f);
			nvgTransformMultiply(m2, m1);
			nvgTransformTranslate(m1, 0.0f, -frag->extent[1] * 0.5f);
			nvgTransformMultiply(m1, m2);
			nvgTransformInverse(invxform, m1);
		} else {
			nvgTransformInverse(invxform, paint->xform);
		}
		frag->type = NSVG_SHADER_FILLIMG;

		#if NANOVG_GL_USE_UNIFORMBUFFER
		if (tex->type == NVG_TEXTURE_RGBA)
			frag->texType = (tex->flags & NVG_IMAGE_PREMULTIPLIED) ? 0 : 1;
		else
			frag->texType = 2;
		#else
		if (tex->type == NVG_TEXTURE_RGBA)
			frag->texType = (tex->flags & NVG_IMAGE_PREMULTIPLIED) ? 0.0f : 1.0f;
		else
			frag->texType = 2.0f;
		#endif
//		printf("frag->texType = %d\n", frag->texType);
	} else {
		frag->type = NSVG_SHADER_FILLGRAD;
		frag->radius = paint->radius;
		frag->feather = paint->feather;
		nvgTransformInverse(invxform, paint->xform);
	}

	glnvg__xformToMat3x4(frag->paintMat, invxform);

	return 1;
}

static GLNVGfragUniforms* nvg__fragUniformPtr(GLNVGcontext* gl, int i);

static void glnvg__setUniforms(GLNVGcontext* gl, int uniformOffset, int image)
{
	GLNVGtexture* tex = NULL;
#if NANOVG_GL_USE_UNIFORMBUFFER
	glBindBufferRange(GL_UNIFORM_BUFFER, GLNVG_FRAG_BINDING, gl->fragBuf, uniformOffset, sizeof(GLNVGfragUniforms));
#else
	GLNVGfragUniforms* frag = nvg__fragUniformPtr(gl, uniformOffset);
	// Only gradient paints need the stop arrays, but gradInfo must always be uploaded
	// because uniform values persist between draw calls.
	glUniform4fv(gl->curShader->loc[GLNVG_LOC_FRAG],
				 frag->gradInfo[0] > 0.5f ? NANOVG_GL_UNIFORMARRAY_SIZE : NANOVG_GL_UNIFORMARRAY_BASE_SIZE,
				 &(frag->uniformArray[0][0]));
#endif

	if (image != 0) {
		tex = glnvg__findTexture(gl, image);
	}
	// If no image is set, use empty texture
	if (tex == NULL) {
		tex = glnvg__findTexture(gl, gl->dummyTex);
	}
	glnvg__bindTexture(gl, tex != NULL ? tex->tex : 0);
	glnvg__checkError(gl, "tex paint tex");
}

static void glnvg__renderViewport(void* uptr, float width, float height, float devicePixelRatio)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	gl->view[0] = width;
	gl->view[1] = height;
	gl->devicePixelRatio = devicePixelRatio;
}

static void glnvg__fill(GLNVGcontext* gl, GLNVGcall* call)
{
	GLNVGpath* paths = &gl->paths[call->pathOffset];
	int i, npaths = call->pathCount;

	// Draw shapes
	glEnable(GL_STENCIL_TEST);
	glnvg__stencilMask(gl, 0xff);
	glnvg__stencilFunc(gl, GL_ALWAYS, 0, 0xff);
	glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);

	// set bindpoint for solid loc
	glnvg__setUniforms(gl, call->uniformOffset, 0);
	glnvg__checkError(gl, "fill simple");

	glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_KEEP, GL_INCR_WRAP);
	glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, GL_DECR_WRAP);
	glDisable(GL_CULL_FACE);
	for (i = 0; i < npaths; i++)
		glDrawArrays(GL_TRIANGLE_FAN, paths[i].fillOffset, paths[i].fillCount);
	glEnable(GL_CULL_FACE);

	// Draw anti-aliased pixels
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

	glnvg__setUniforms(gl, call->uniformOffset + gl->fragSize, call->image);
	glnvg__checkError(gl, "fill fill");

	if (gl->flags & NVG_ANTIALIAS) {
		glnvg__stencilFunc(gl, GL_EQUAL, 0x00, 0xff);
		glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
		// Draw fringes
		for (i = 0; i < npaths; i++)
			glDrawArrays(GL_TRIANGLE_STRIP, paths[i].strokeOffset, paths[i].strokeCount);
	}

	// Draw fill
	glnvg__stencilFunc(gl, GL_NOTEQUAL, 0x0, 0xff);
	glStencilOp(GL_ZERO, GL_ZERO, GL_ZERO);
	glDrawArrays(GL_TRIANGLE_STRIP, call->triangleOffset, call->triangleCount);

	glDisable(GL_STENCIL_TEST);
}

static void glnvg__convexFill(GLNVGcontext* gl, GLNVGcall* call)
{
	GLNVGpath* paths = &gl->paths[call->pathOffset];
	int i, npaths = call->pathCount;

	glnvg__setUniforms(gl, call->uniformOffset, call->image);
	glnvg__checkError(gl, "convex fill");

	for (i = 0; i < npaths; i++) {
		glDrawArrays(GL_TRIANGLE_FAN, paths[i].fillOffset, paths[i].fillCount);
		// Draw fringes
		if (paths[i].strokeCount > 0) {
			glDrawArrays(GL_TRIANGLE_STRIP, paths[i].strokeOffset, paths[i].strokeCount);
		}
	}
}

static void glnvg__stroke(GLNVGcontext* gl, GLNVGcall* call)
{
	GLNVGpath* paths = &gl->paths[call->pathOffset];
	int npaths = call->pathCount, i;

	if (gl->flags & NVG_STENCIL_STROKES) {

		glEnable(GL_STENCIL_TEST);
		glnvg__stencilMask(gl, 0xff);

		// Fill the stroke base without overlap
		glnvg__stencilFunc(gl, GL_EQUAL, 0x0, 0xff);
		glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
		glnvg__setUniforms(gl, call->uniformOffset + gl->fragSize, call->image);
		glnvg__checkError(gl, "stroke fill 0");
		for (i = 0; i < npaths; i++)
			glDrawArrays(GL_TRIANGLE_STRIP, paths[i].strokeOffset, paths[i].strokeCount);

		// Draw anti-aliased pixels.
		glnvg__setUniforms(gl, call->uniformOffset, call->image);
		glnvg__stencilFunc(gl, GL_EQUAL, 0x00, 0xff);
		glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
		for (i = 0; i < npaths; i++)
			glDrawArrays(GL_TRIANGLE_STRIP, paths[i].strokeOffset, paths[i].strokeCount);

		// Clear stencil buffer.
		glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		glnvg__stencilFunc(gl, GL_ALWAYS, 0x0, 0xff);
		glStencilOp(GL_ZERO, GL_ZERO, GL_ZERO);
		glnvg__checkError(gl, "stroke fill 1");
		for (i = 0; i < npaths; i++)
			glDrawArrays(GL_TRIANGLE_STRIP, paths[i].strokeOffset, paths[i].strokeCount);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

		glDisable(GL_STENCIL_TEST);

//		glnvg__convertPaint(gl, nvg__fragUniformPtr(gl, call->uniformOffset + gl->fragSize), paint, scissor, strokeWidth, fringe, 1.0f - 0.5f/255.0f);

	} else {
		glnvg__setUniforms(gl, call->uniformOffset, call->image);
		glnvg__checkError(gl, "stroke fill");
		// Draw Strokes
		for (i = 0; i < npaths; i++)
			glDrawArrays(GL_TRIANGLE_STRIP, paths[i].strokeOffset, paths[i].strokeCount);
	}
}

static void glnvg__triangles(GLNVGcontext* gl, GLNVGcall* call)
{
	glnvg__setUniforms(gl, call->uniformOffset, call->image);
	glnvg__checkError(gl, "triangles fill");

	glDrawArrays(GL_TRIANGLES, call->triangleOffset, call->triangleCount);
}

#if NANOVG_GL_SLUG
static void glnvg__slugTriangles(GLNVGcontext* gl, GLNVGcall* call)
{
	glnvg__setUniforms(gl, call->uniformOffset, 0);
	glnvg__checkError(gl, "slug triangles");
	glDrawArrays(GL_TRIANGLES, call->triangleOffset, call->triangleCount);
}

// Switches the program and vertex layout between NanoVG triangles and Slug glyphs.
static void glnvg__useSlug(GLNVGcontext* gl, int slug)
{
	if (slug) {
		gl->curShader = &gl->slugShader;
		glUseProgram(gl->slugShader.prog);
		glBindBuffer(GL_ARRAY_BUFFER, gl->slugVertBuf);
		glEnableVertexAttribArray(2);
		glEnableVertexAttribArray(3);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(NVGslugVertex), (const GLvoid*)(size_t)0);
		glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(NVGslugVertex), (const GLvoid*)(2*sizeof(float)));
		glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(NVGslugVertex), (const GLvoid*)(4*sizeof(float)));
		glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(NVGslugVertex), (const GLvoid*)(8*sizeof(float)));
	} else {
		gl->curShader = &gl->shader;
		glUseProgram(gl->shader.prog);
		glBindBuffer(GL_ARRAY_BUFFER, gl->vertBuf);
		glDisableVertexAttribArray(2);
		glDisableVertexAttribArray(3);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(NVGvertex), (const GLvoid*)(size_t)0);
		glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(NVGvertex), (const GLvoid*)(0 + 2*sizeof(float)));
	}
}

// Grows the texture to 'rows' rows if needed and uploads the rows from 'dirty' on.
static void glnvg__slugUploadTex(GLNVGcontext* gl, GLuint* tex, int* cap, const unsigned char* data, int rows, int dirty,
								 GLint internalFormat, GLenum format, GLenum type, int texelSize)
{
	if (rows <= 0 || data == NULL) return;
	if (*tex == 0 || rows > *cap) {
		int c = glnvg__maxi(rows, glnvg__maxi(16, *cap * 2));
		if (*tex == 0) glGenTextures(1, tex);
		glBindTexture(GL_TEXTURE_2D, *tex);
		glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, NVG_SLUG_TEXTURE_WIDTH, c, 0, format, type, NULL);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		*cap = c;
		dirty = 0;
	} else {
		glBindTexture(GL_TEXTURE_2D, *tex);
	}
	if (dirty < rows) {
		glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
		glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
		glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
		glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, dirty, NVG_SLUG_TEXTURE_WIDTH, rows - dirty, format, type,
						data + (size_t)dirty * NVG_SLUG_TEXTURE_WIDTH * texelSize);
	}
	glBindTexture(GL_TEXTURE_2D, 0);
#if NANOVG_GL_USE_STATE_FILTER
	gl->boundTexture = 0;
#endif
}

static int glnvg__renderSlugUpdate(void* uptr, const float* curves, int curveRows, int curveDirty,
								   const unsigned short* bands, int bandRows, int bandDirty)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	if (!gl->slugOk) return 0;
	glnvg__slugUploadTex(gl, &gl->slugCurveTex, &gl->slugCurveCap, (const unsigned char*)curves, curveRows, curveDirty,
						 GL_RGBA32F, GL_RGBA, GL_FLOAT, 4 * sizeof(float));
	glnvg__slugUploadTex(gl, &gl->slugBandTex, &gl->slugBandCap, (const unsigned char*)bands, bandRows, bandDirty,
						 GL_RG16UI, GL_RG_INTEGER, GL_UNSIGNED_SHORT, 2 * sizeof(unsigned short));
	glnvg__checkError(gl, "slug update");
	return 1;
}

// ===== NanoVGX2: layers and clipping, run during glnvg__renderFlush =====
// Offscreen targets have the size of the caller's viewport. Depth 0 is the caller's own
// framebuffer; depth n is layerTargets[n]. A target that could not be created is skipped, and
// its drawing goes to the target below.

static void glnvg__deleteTarget(GLNVGtarget* t)
{
	if (t->fbo != 0) glDeleteFramebuffers(1, &t->fbo);
	if (t->tex != 0) glDeleteTextures(1, &t->tex);
	if (t->rb != 0) glDeleteRenderbuffers(1, &t->rb);
	memset(t, 0, sizeof(*t));
}

// (Re)creates the target at w x h. Leaves its framebuffer bound.
static int glnvg__initTarget(GLNVGcontext* gl, GLNVGtarget* t, int w, int h, int stencil)
{
	if (t->fbo != 0 && t->width == w && t->height == h) {
		glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
		return !t->failed;
	}
	glnvg__deleteTarget(t);
	t->width = w;
	t->height = h;
	glGenTextures(1, &t->tex);
	glnvg__bindTexture(gl, t->tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glnvg__bindTexture(gl, 0);
	glGenFramebuffers(1, &t->fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
	if (stencil) {
		glGenRenderbuffers(1, &t->rb);
		glBindRenderbuffer(GL_RENDERBUFFER, t->rb);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t->rb);
		glBindRenderbuffer(GL_RENDERBUFFER, 0);
	}
	t->failed = glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE;
	return !t->failed;
}

// The target actually drawn to at 'depth'.
static int glnvg__targetDepth(GLNVGcontext* gl, int depth)
{
	while (depth > 0 && gl->layerTargets[depth].failed) depth--;
	return depth;
}

static void glnvg__bindTarget(GLNVGcontext* gl, int depth)
{
	depth = glnvg__targetDepth(gl, depth);
	if (depth == 0) {
		glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)gl->userFbo);
		glViewport(gl->userViewport[0], gl->userViewport[1], gl->userViewport[2], gl->userViewport[3]);
	} else {
		glBindFramebuffer(GL_FRAMEBUFFER, gl->layerTargets[depth].fbo);
		glViewport(0, 0, gl->userViewport[2], gl->userViewport[3]);
	}
}

// Clip uniforms of all programs. The mask is in target pixels, from the target's origin.
static void glnvg__clipUniforms(GLNVGcontext* gl, int depth)
{
	GLNVGshader* progs[3];
	float ox = 0.0f, oy = 0.0f;
	int i, n = 0;
	if (glnvg__targetDepth(gl, depth) == 0) {
		ox = (float)gl->userViewport[0];
		oy = (float)gl->userViewport[1];
	}
	progs[n++] = &gl->shader;
	if (gl->slugOk) progs[n++] = &gl->slugShader;
	if (gl->fxOk) progs[n++] = &gl->fxShader;
	for (i = 0; i < n; i++) {
		glUseProgram(progs[i]->prog);
		glUniform1i(progs[i]->loc[GLNVG_LOC_CLIPMASK], 3);
		glUniform4f(progs[i]->loc[GLNVG_LOC_CLIPPARAMS], gl->clipActive ? 1.0f : 0.0f, ox, oy, 0.0f);
		glUniform2f(progs[i]->loc[GLNVG_LOC_CLIPSIZE], 1.0f / gl->userViewport[2], 1.0f / gl->userViewport[3]);
	}
	glUseProgram(gl->curShader->prog);
}

static void glnvg__bindClipMask(GLuint tex)
{
	glActiveTexture(GL_TEXTURE3);
	glBindTexture(GL_TEXTURE_2D, tex);
	glActiveTexture(GL_TEXTURE0);
}

static void glnvg__invalidateBlend(GLNVGcontext* gl)
{
#if NANOVG_GL_USE_STATE_FILTER
	gl->blendFunc.srcRGB = GL_INVALID_ENUM;
	gl->blendFunc.dstRGB = GL_INVALID_ENUM;
	gl->blendFunc.srcAlpha = GL_INVALID_ENUM;
	gl->blendFunc.dstAlpha = GL_INVALID_ENUM;
#else
	NVG_NOTUSED(gl);
#endif
}

// Intersects the clip mask with the call's path: inside keeps the mask, the anti-aliased
// edge scales it, and everything else becomes 0. The mask is the red channel of clipTarget.
static void glnvg__clipBuild(GLNVGcontext* gl, GLNVGcall* call, int depth)
{
	GLNVGpath* paths = &gl->paths[call->pathOffset];
	int i, npaths = call->pathCount;

	if (gl->clipTarget.failed) return;
	glBindFramebuffer(GL_FRAMEBUFFER, gl->clipTarget.fbo);
	glViewport(0, 0, gl->userViewport[2], gl->userViewport[3]);
	glnvg__bindClipMask(0);		// it is the render target now
	glnvg__stencilMask(gl, 0xff);
	glClearStencil(0);
	if (!gl->clipActive) {
		glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
	} else {
		glClear(GL_STENCIL_BUFFER_BIT);
	}
	gl->clipActive = 0;
	glnvg__clipUniforms(gl, depth);

	// Winding numbers, as in glnvg__fill.
	glEnable(GL_STENCIL_TEST);
	glnvg__stencilFunc(gl, GL_ALWAYS, 0, 0xff);
	glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
	glnvg__setUniforms(gl, call->uniformOffset, 0);
	glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_KEEP, GL_INCR_WRAP);
	glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, GL_DECR_WRAP);
	glDisable(GL_CULL_FACE);
	for (i = 0; i < npaths; i++)
		glDrawArrays(GL_TRIANGLE_FAN, paths[i].fillOffset, paths[i].fillCount);
	glEnable(GL_CULL_FACE);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

	// mask *= alpha. The edge marks its pixels, so overlapping edge strips count once.
	glBlendFuncSeparate(GL_ZERO, GL_SRC_ALPHA, GL_ZERO, GL_SRC_ALPHA);
	glnvg__invalidateBlend(gl);
	glnvg__stencilFunc(gl, GL_EQUAL, 0x00, 0xff);
	if (gl->flags & NVG_ANTIALIAS) {
		glnvg__setUniforms(gl, call->uniformOffset + gl->fragSize, 0);
		glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
		for (i = 0; i < npaths; i++)
			glDrawArrays(GL_TRIANGLE_STRIP, paths[i].strokeOffset, paths[i].strokeCount);
	}
	glnvg__setUniforms(gl, call->uniformOffset + 2*gl->fragSize, 0);
	glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
	glDrawArrays(GL_TRIANGLE_STRIP, call->triangleOffset, call->triangleCount);
	glDisable(GL_STENCIL_TEST);

	gl->clipActive = 1;
	glnvg__bindTarget(gl, depth);
	glnvg__bindClipMask(gl->clipTarget.tex);
	glnvg__clipUniforms(gl, depth);
	glnvg__checkError(gl, "clip");
}

static void glnvg__fxBegin(GLNVGcontext* gl)
{
	gl->curShader = &gl->fxShader;
	glUseProgram(gl->fxShader.prog);
	glUniform1i(gl->fxLoc[GLNVG_FX_SRC], 0);
	glUniform1f(gl->fxLoc[GLNVG_FX_GRAYSCALE], gl->grayscale);
	glUniform2f(gl->fxLoc[GLNVG_FX_INVSIZE], 1.0f / gl->userViewport[2], 1.0f / gl->userViewport[3]);
	glDisable(GL_CULL_FACE);
	glDisable(GL_STENCIL_TEST);
	glBindBuffer(GL_ARRAY_BUFFER, gl->fxVertBuf);
}

static void glnvg__fxEnd(GLNVGcontext* gl)
{
	glEnable(GL_CULL_FACE);
	glEnable(GL_BLEND);
	glnvg__useSlug(gl, 0);	// back to the main program and vertex layout
}

// Draws the fx program over rect (minx, miny, maxx, maxy in target pixels, y down).
static void glnvg__fxQuad(GLNVGcontext* gl, const float* rect)
{
	float w = (float)gl->userViewport[2], h = (float)gl->userViewport[3];
	float x0 = rect[0] / w * 2.0f - 1.0f, x1 = rect[2] / w * 2.0f - 1.0f;
	float y0 = 1.0f - rect[1] / h * 2.0f, y1 = 1.0f - rect[3] / h * 2.0f;
	float v[8];
	v[0] = x0; v[1] = y0; v[2] = x1; v[3] = y0;
	v[4] = x0; v[5] = y1; v[6] = x1; v[7] = y1;
	glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STREAM_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (const GLvoid*)0);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// Separable Gaussian blur of 'src' (a target-sized texture) inside rect. Returns the blurred
// texture, or src if the blur targets cannot be created. Leaves blending enabled.
static GLuint glnvg__fxBlur(GLNVGcontext* gl, GLuint src, float sigma, const float* rect)
{
	int w = gl->userViewport[2], h = gl->userViewport[3];
	float pad = ceilf(3.0f * sigma), r1[4];
	if (!glnvg__initTarget(gl, &gl->blurTargets[0], w, h, 0) || !glnvg__initTarget(gl, &gl->blurTargets[1], w, h, 0))
		return src;
	glDisable(GL_BLEND);
	glViewport(0, 0, w, h);
	glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	glUniform1i(gl->fxLoc[GLNVG_FX_MODE], 1);
	glUniform1f(gl->fxLoc[GLNVG_FX_SIGMA], sigma);
	glUniform2f(gl->fxLoc[GLNVG_FX_ORIGIN], 0.0f, 0.0f);

	// Horizontal, over rect grown vertically, so the vertical pass has all of its input.
	glBindFramebuffer(GL_FRAMEBUFFER, gl->blurTargets[0].fbo);
	glClear(GL_COLOR_BUFFER_BIT);
	r1[0] = rect[0]; r1[2] = rect[2];
	r1[1] = glnvg__maxf(rect[1] - pad, 0.0f);
	r1[3] = glnvg__minf(rect[3] + pad, (float)h);
	glUniform2f(gl->fxLoc[GLNVG_FX_DIR], 1.0f / w, 0.0f);
	glnvg__bindTexture(gl, src);
	glnvg__fxQuad(gl, r1);

	glBindFramebuffer(GL_FRAMEBUFFER, gl->blurTargets[1].fbo);
	glClear(GL_COLOR_BUFFER_BIT);
	glUniform2f(gl->fxLoc[GLNVG_FX_DIR], 0.0f, 1.0f / h);
	glnvg__bindTexture(gl, gl->blurTargets[0].tex);
	glnvg__fxQuad(gl, rect);

	glEnable(GL_BLEND);
	return gl->blurTargets[1].tex;
}

static void glnvg__layerBegin(GLNVGcontext* gl, int* depth)
{
	GLNVGtarget* t;
	(*depth)++;
	t = &gl->layerTargets[*depth];
	if (*depth > GLNVG_MAX_LAYERS ||
		!glnvg__initTarget(gl, t, gl->userViewport[2], gl->userViewport[3], 1)) {
		if (*depth <= GLNVG_MAX_LAYERS) t->failed = 1;
		glnvg__bindTarget(gl, *depth);
		glnvg__clipUniforms(gl, *depth);
		return;
	}
	glViewport(0, 0, gl->userViewport[2], gl->userViewport[3]);
	glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	glClearStencil(0);
	glnvg__stencilMask(gl, 0xff);
	glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
	glnvg__clipUniforms(gl, *depth);
}

// Composites layer *depth into the target below: shadow first, then the (blurred) layer.
static void glnvg__layerEnd(GLNVGcontext* gl, GLNVGcall* call, int* depth)
{
	const GLNVGlayerCall* lc = &gl->layerCalls[call->layer];
	const GLNVGtarget* src;
	float dpr = gl->devicePixelRatio, w = (float)gl->userViewport[2], h = (float)gl->userViewport[3];
	float rect[4], ox = 0.0f, oy = 0.0f;
	int from = *depth;

	(*depth)--;
	if (from < 1 || from > GLNVG_MAX_LAYERS) return;
	src = &gl->layerTargets[from];
	glnvg__bindTarget(gl, *depth);
	glnvg__clipUniforms(gl, *depth);
	if (src->failed) return;	// its drawing already went to this target

	rect[0] = glnvg__maxf(floorf(lc->bounds[0] * dpr), 0.0f);
	rect[1] = glnvg__maxf(floorf(lc->bounds[1] * dpr), 0.0f);
	rect[2] = glnvg__minf(ceilf(lc->bounds[2] * dpr), w);
	rect[3] = glnvg__minf(ceilf(lc->bounds[3] * dpr), h);
	if (rect[0] >= rect[2] || rect[1] >= rect[3] || lc->alpha <= 0.0f) return;
	if (glnvg__targetDepth(gl, *depth) == 0) {
		ox = (float)gl->userViewport[0];
		oy = (float)gl->userViewport[1];
	}

	glnvg__fxBegin(gl);
	if (lc->effect.shadowColor.a > 0.0f) {
		NVGcolor c = glnvg__premulColor(lc->effect.shadowColor);
		float sx = lc->effect.shadowOffsetX * dpr, sy = lc->effect.shadowOffsetY * dpr;
		float sigma = lc->effect.shadowBlur * 0.5f * dpr;
		GLuint tex = src->tex;
		if (sigma > 0.01f) {
			// The shadow at a pixel comes from the layer at (pixel - offset).
			float br[4];
			br[0] = glnvg__maxf(rect[0] - glnvg__absf(sx), 0.0f);
			br[1] = glnvg__maxf(rect[1] - glnvg__absf(sy), 0.0f);
			br[2] = glnvg__minf(rect[2] + glnvg__absf(sx), w);
			br[3] = glnvg__minf(rect[3] + glnvg__absf(sy), h);
			tex = glnvg__fxBlur(gl, tex, sigma, br);
			glnvg__bindTarget(gl, *depth);
		}
		glUniform1i(gl->fxLoc[GLNVG_FX_MODE], 2);
		glUniform4f(gl->fxLoc[GLNVG_FX_COLOR], c.r, c.g, c.b, c.a);
		glUniform1f(gl->fxLoc[GLNVG_FX_OPACITY], lc->alpha);
		glUniform2f(gl->fxLoc[GLNVG_FX_ORIGIN], ox + sx, oy - sy);	// GL y is up
		glnvg__bindTexture(gl, tex);
		glnvg__fxQuad(gl, rect);
	}
	{
		float sigma = lc->effect.blur * dpr;
		GLuint tex = src->tex;
		if (sigma > 0.01f) {
			tex = glnvg__fxBlur(gl, tex, sigma, rect);
			glnvg__bindTarget(gl, *depth);
		}
		glUniform1i(gl->fxLoc[GLNVG_FX_MODE], 0);
		glUniform1f(gl->fxLoc[GLNVG_FX_OPACITY], lc->alpha);
		glUniform2f(gl->fxLoc[GLNVG_FX_ORIGIN], ox, oy);
		glnvg__bindTexture(gl, tex);
		glnvg__fxQuad(gl, rect);
	}
	glnvg__fxEnd(gl);
	glnvg__checkError(gl, "layer");
}
#endif

static void glnvg__renderCancel(void* uptr) {
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
#if NANOVG_GL_SLUG
	gl->nslugverts = 0;
	gl->nlayerCalls = 0;
	gl->recLayers = 0;
	gl->usesTargets = 0;
#endif
	gl->nverts = 0;
	gl->npaths = 0;
	gl->ncalls = 0;
	gl->nuniforms = 0;
}

static GLenum glnvg_convertBlendFuncFactor(int factor)
{
	if (factor == NVG_ZERO)
		return GL_ZERO;
	if (factor == NVG_ONE)
		return GL_ONE;
	if (factor == NVG_SRC_COLOR)
		return GL_SRC_COLOR;
	if (factor == NVG_ONE_MINUS_SRC_COLOR)
		return GL_ONE_MINUS_SRC_COLOR;
	if (factor == NVG_DST_COLOR)
		return GL_DST_COLOR;
	if (factor == NVG_ONE_MINUS_DST_COLOR)
		return GL_ONE_MINUS_DST_COLOR;
	if (factor == NVG_SRC_ALPHA)
		return GL_SRC_ALPHA;
	if (factor == NVG_ONE_MINUS_SRC_ALPHA)
		return GL_ONE_MINUS_SRC_ALPHA;
	if (factor == NVG_DST_ALPHA)
		return GL_DST_ALPHA;
	if (factor == NVG_ONE_MINUS_DST_ALPHA)
		return GL_ONE_MINUS_DST_ALPHA;
	if (factor == NVG_SRC_ALPHA_SATURATE)
		return GL_SRC_ALPHA_SATURATE;
	return GL_INVALID_ENUM;
}

static GLNVGblend glnvg__blendCompositeOperation(NVGcompositeOperationState op)
{
	GLNVGblend blend;
	blend.srcRGB = glnvg_convertBlendFuncFactor(op.srcRGB);
	blend.dstRGB = glnvg_convertBlendFuncFactor(op.dstRGB);
	blend.srcAlpha = glnvg_convertBlendFuncFactor(op.srcAlpha);
	blend.dstAlpha = glnvg_convertBlendFuncFactor(op.dstAlpha);
	if (blend.srcRGB == GL_INVALID_ENUM || blend.dstRGB == GL_INVALID_ENUM || blend.srcAlpha == GL_INVALID_ENUM || blend.dstAlpha == GL_INVALID_ENUM)
	{
		blend.srcRGB = GL_ONE;
		blend.dstRGB = GL_ONE_MINUS_SRC_ALPHA;
		blend.srcAlpha = GL_ONE;
		blend.dstAlpha = GL_ONE_MINUS_SRC_ALPHA;
	}
	return blend;
}

static void glnvg__renderFlush(void* uptr)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	int i;

	if (gl->ncalls > 0) {
#if NANOVG_GL_SLUG
		int slugMode = 0;
		int depth = 0;			// NanoVGX2: current layer
#endif

		// Setup require GL state.
		glUseProgram(gl->shader.prog);
		gl->curShader = &gl->shader;

		glEnable(GL_CULL_FACE);
		glCullFace(GL_BACK);
		glFrontFace(GL_CCW);
		glEnable(GL_BLEND);
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_SCISSOR_TEST);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		glStencilMask(0xffffffff);
		glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
		glStencilFunc(GL_ALWAYS, 0, 0xffffffff);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, 0);
		#if NANOVG_GL_USE_STATE_FILTER
		gl->boundTexture = 0;
		gl->stencilMask = 0xffffffff;
		gl->stencilFunc = GL_ALWAYS;
		gl->stencilFuncRef = 0;
		gl->stencilFuncMask = 0xffffffff;
		gl->blendFunc.srcRGB = GL_INVALID_ENUM;
		gl->blendFunc.srcAlpha = GL_INVALID_ENUM;
		gl->blendFunc.dstRGB = GL_INVALID_ENUM;
		gl->blendFunc.dstAlpha = GL_INVALID_ENUM;
		#endif

#if NANOVG_GL_USE_UNIFORMBUFFER
		// Upload ubo for frag shaders
		glBindBuffer(GL_UNIFORM_BUFFER, gl->fragBuf);
		glBufferData(GL_UNIFORM_BUFFER, gl->nuniforms * gl->fragSize, gl->uniforms, GL_STREAM_DRAW);
#endif

		// Upload vertex data
#if defined NANOVG_GL3
		glBindVertexArray(gl->vertArr);
#endif
#if NANOVG_GL_SLUG
		// NanoVGX2: Slug glyph vertices, textures and the per-frame uniforms of its program.
		if (gl->nslugverts > 0) {
			glBindBuffer(GL_ARRAY_BUFFER, gl->slugVertBuf);
			glBufferData(GL_ARRAY_BUFFER, gl->nslugverts * sizeof(NVGslugVertex), gl->slugVerts, GL_STREAM_DRAW);
			glUseProgram(gl->slugShader.prog);
			glUniform1i(gl->slugShader.loc[GLNVG_LOC_TEX], 0);
			glUniform1i(gl->slugShader.loc[GLNVG_LOC_CURVETEX], 1);
			glUniform1i(gl->slugShader.loc[GLNVG_LOC_BANDTEX], 2);
			glUniform2fv(gl->slugShader.loc[GLNVG_LOC_VIEWSIZE], 1, gl->view);
			glUniform1f(gl->slugShader.loc[GLNVG_LOC_GRAYSCALE], gl->grayscale);
			glActiveTexture(GL_TEXTURE1);
			glBindTexture(GL_TEXTURE_2D, gl->slugCurveTex);
			glActiveTexture(GL_TEXTURE2);
			glBindTexture(GL_TEXTURE_2D, gl->slugBandTex);
			glActiveTexture(GL_TEXTURE0);
			glUseProgram(gl->shader.prog);
		}
#endif
		glBindBuffer(GL_ARRAY_BUFFER, gl->vertBuf);
		glBufferData(GL_ARRAY_BUFFER, gl->nverts * sizeof(NVGvertex), gl->verts, GL_STREAM_DRAW);
		glEnableVertexAttribArray(0);
		glEnableVertexAttribArray(1);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(NVGvertex), (const GLvoid*)(size_t)0);
		glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(NVGvertex), (const GLvoid*)(0 + 2*sizeof(float)));

		// Set view and texture just once per frame.
		glUniform1i(gl->shader.loc[GLNVG_LOC_TEX], 0);
		glUniform2fv(gl->shader.loc[GLNVG_LOC_VIEWSIZE], 1, gl->view);
		glUniform1f(gl->shader.loc[GLNVG_LOC_GRAYSCALE], gl->grayscale);

#if NANOVG_GL_SLUG
		// NanoVGX2: layers and clipping draw offscreen; remember the caller's target.
		if (gl->usesTargets) {
			glGetIntegerv(GL_FRAMEBUFFER_BINDING, &gl->userFbo);
			glGetIntegerv(GL_VIEWPORT, gl->userViewport);
			gl->clipActive = 0;
			glnvg__initTarget(gl, &gl->clipTarget, gl->userViewport[2], gl->userViewport[3], 1);
			glnvg__bindTarget(gl, 0);
			glnvg__bindClipMask(gl->clipTarget.tex);
			glnvg__clipUniforms(gl, 0);
		}
#endif

#if NANOVG_GL_USE_UNIFORMBUFFER
		glBindBuffer(GL_UNIFORM_BUFFER, gl->fragBuf);
#endif

		for (i = 0; i < gl->ncalls; i++) {
			GLNVGcall* call = &gl->calls[i];
			glnvg__blendFuncSeparate(gl,&call->blendFunc);
#if NANOVG_GL_SLUG
			if (call->type == GLNVG_CLIP || call->type == GLNVG_CLIPRESET ||
				call->type == GLNVG_LAYERBEGIN || call->type == GLNVG_LAYEREND) {
				if (slugMode) { glnvg__useSlug(gl, 0); slugMode = 0; }
				if (call->type == GLNVG_CLIP) {
					glnvg__clipBuild(gl, call, depth);
				} else if (call->type == GLNVG_CLIPRESET) {
					gl->clipActive = 0;
					glnvg__clipUniforms(gl, depth);
				} else if (call->type == GLNVG_LAYERBEGIN) {
					glnvg__layerBegin(gl, &depth);
				} else {
					glnvg__layerEnd(gl, call, &depth);
				}
				continue;
			}
			if (call->type == GLNVG_SLUG) {
				if (!slugMode) { glnvg__useSlug(gl, 1); slugMode = 1; }
				glnvg__slugTriangles(gl, call);
				continue;
			}
			if (slugMode) { glnvg__useSlug(gl, 0); slugMode = 0; }
#endif
			if (call->type == GLNVG_FILL)
				glnvg__fill(gl, call);
			else if (call->type == GLNVG_CONVEXFILL)
				glnvg__convexFill(gl, call);
			else if (call->type == GLNVG_STROKE)
				glnvg__stroke(gl, call);
			else if (call->type == GLNVG_TRIANGLES)
				glnvg__triangles(gl, call);
		}

#if NANOVG_GL_SLUG
		if (slugMode) glnvg__useSlug(gl, 0);
		if (gl->usesTargets) {
			// NanoVGX2: back to the caller's framebuffer and viewport, clipping off.
			glnvg__bindTarget(gl, 0);
			gl->clipActive = 0;
			glnvg__clipUniforms(gl, 0);
			glnvg__bindClipMask(0);
		}
		if (gl->nslugverts > 0) {
			glActiveTexture(GL_TEXTURE1);
			glBindTexture(GL_TEXTURE_2D, 0);
			glActiveTexture(GL_TEXTURE2);
			glBindTexture(GL_TEXTURE_2D, 0);
			glActiveTexture(GL_TEXTURE0);
		}
#endif
		glDisableVertexAttribArray(0);
		glDisableVertexAttribArray(1);
#if defined NANOVG_GL3
		glBindVertexArray(0);
#endif
		glDisable(GL_CULL_FACE);
			glBindBuffer(GL_ARRAY_BUFFER, 0);
		glUseProgram(0);
		glnvg__bindTexture(gl, 0);
	}

	// Reset calls
#if NANOVG_GL_SLUG
	gl->nslugverts = 0;
	gl->nlayerCalls = 0;
	gl->recLayers = 0;
	gl->usesTargets = 0;
#endif
	gl->nverts = 0;
	gl->npaths = 0;
	gl->ncalls = 0;
	gl->nuniforms = 0;
}

static int glnvg__maxVertCount(const NVGpath* paths, int npaths)
{
	int i, count = 0;
	for (i = 0; i < npaths; i++) {
		count += paths[i].nfill;
		count += paths[i].nstroke;
	}
	return count;
}

static GLNVGcall* glnvg__allocCall(GLNVGcontext* gl)
{
	GLNVGcall* ret = NULL;
	if (gl->ncalls+1 > gl->ccalls) {
		GLNVGcall* calls;
		int ccalls = glnvg__maxi(gl->ncalls+1, 128) + gl->ccalls/2; // 1.5x Overallocate
		calls = (GLNVGcall*)realloc(gl->calls, sizeof(GLNVGcall) * ccalls);
		if (calls == NULL) return NULL;
		gl->calls = calls;
		gl->ccalls = ccalls;
	}
	ret = &gl->calls[gl->ncalls++];
	memset(ret, 0, sizeof(GLNVGcall));
	return ret;
}

static int glnvg__allocPaths(GLNVGcontext* gl, int n)
{
	int ret = 0;
	if (gl->npaths+n > gl->cpaths) {
		GLNVGpath* paths;
		int cpaths = glnvg__maxi(gl->npaths + n, 128) + gl->cpaths/2; // 1.5x Overallocate
		paths = (GLNVGpath*)realloc(gl->paths, sizeof(GLNVGpath) * cpaths);
		if (paths == NULL) return -1;
		gl->paths = paths;
		gl->cpaths = cpaths;
	}
	ret = gl->npaths;
	gl->npaths += n;
	return ret;
}

static int glnvg__allocVerts(GLNVGcontext* gl, int n)
{
	int ret = 0;
	if (gl->nverts+n > gl->cverts) {
		NVGvertex* verts;
		int cverts = glnvg__maxi(gl->nverts + n, 4096) + gl->cverts/2; // 1.5x Overallocate
		verts = (NVGvertex*)realloc(gl->verts, sizeof(NVGvertex) * cverts);
		if (verts == NULL) return -1;
		gl->verts = verts;
		gl->cverts = cverts;
	}
	ret = gl->nverts;
	gl->nverts += n;
	return ret;
}

static int glnvg__allocFragUniforms(GLNVGcontext* gl, int n)
{
	int ret = 0, structSize = gl->fragSize;
	if (gl->nuniforms+n > gl->cuniforms) {
		unsigned char* uniforms;
		int cuniforms = glnvg__maxi(gl->nuniforms+n, 128) + gl->cuniforms/2; // 1.5x Overallocate
		uniforms = (unsigned char*)realloc(gl->uniforms, structSize * cuniforms);
		if (uniforms == NULL) return -1;
		gl->uniforms = uniforms;
		gl->cuniforms = cuniforms;
	}
	ret = gl->nuniforms * structSize;
	gl->nuniforms += n;
	return ret;
}

static GLNVGfragUniforms* nvg__fragUniformPtr(GLNVGcontext* gl, int i)
{
	return (GLNVGfragUniforms*)&gl->uniforms[i];
}

static void glnvg__vset(NVGvertex* vtx, float x, float y, float u, float v)
{
	vtx->x = x;
	vtx->y = y;
	vtx->u = u;
	vtx->v = v;
}

static void glnvg__renderFill(void* uptr, NVGpaint* paint, NVGcompositeOperationState compositeOperation, NVGscissor* scissor, float fringe,
							  const float* bounds, const NVGpath* paths, int npaths)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGcall* call = glnvg__allocCall(gl);
	NVGvertex* quad;
	GLNVGfragUniforms* frag;
	int i, maxverts, offset;

	if (call == NULL) return;

	call->type = GLNVG_FILL;
	call->triangleCount = 4;
	call->pathOffset = glnvg__allocPaths(gl, npaths);
	if (call->pathOffset == -1) goto error;
	call->pathCount = npaths;
	call->image = paint->image;
	call->blendFunc = glnvg__blendCompositeOperation(compositeOperation);

	if (npaths == 1 && paths[0].convex)
	{
		call->type = GLNVG_CONVEXFILL;
		call->triangleCount = 0;	// Bounding box fill quad not needed for convex fill
	}

	// Allocate vertices for all the paths.
	maxverts = glnvg__maxVertCount(paths, npaths) + call->triangleCount;
	offset = glnvg__allocVerts(gl, maxverts);
	if (offset == -1) goto error;

	for (i = 0; i < npaths; i++) {
		GLNVGpath* copy = &gl->paths[call->pathOffset + i];
		const NVGpath* path = &paths[i];
		memset(copy, 0, sizeof(GLNVGpath));
		if (path->nfill > 0) {
			copy->fillOffset = offset;
			copy->fillCount = path->nfill;
			memcpy(&gl->verts[offset], path->fill, sizeof(NVGvertex) * path->nfill);
			offset += path->nfill;
		}
		if (path->nstroke > 0) {
			copy->strokeOffset = offset;
			copy->strokeCount = path->nstroke;
			memcpy(&gl->verts[offset], path->stroke, sizeof(NVGvertex) * path->nstroke);
			offset += path->nstroke;
		}
	}

	// Setup uniforms for draw calls
	if (call->type == GLNVG_FILL) {
		// Quad
		call->triangleOffset = offset;
		quad = &gl->verts[call->triangleOffset];
		glnvg__vset(&quad[0], bounds[2], bounds[3], 0.5f, 1.0f);
		glnvg__vset(&quad[1], bounds[2], bounds[1], 0.5f, 1.0f);
		glnvg__vset(&quad[2], bounds[0], bounds[3], 0.5f, 1.0f);
		glnvg__vset(&quad[3], bounds[0], bounds[1], 0.5f, 1.0f);

		call->uniformOffset = glnvg__allocFragUniforms(gl, 2);
		if (call->uniformOffset == -1) goto error;
		// Simple shader for stencil
		frag = nvg__fragUniformPtr(gl, call->uniformOffset);
		memset(frag, 0, sizeof(*frag));
		frag->strokeThr = -1.0f;
		frag->type = NSVG_SHADER_SIMPLE;
		// Fill shader
		glnvg__convertPaint(gl, nvg__fragUniformPtr(gl, call->uniformOffset + gl->fragSize), paint, scissor, fringe, fringe, -1.0f);
	} else {
		call->uniformOffset = glnvg__allocFragUniforms(gl, 1);
		if (call->uniformOffset == -1) goto error;
		// Fill shader
		glnvg__convertPaint(gl, nvg__fragUniformPtr(gl, call->uniformOffset), paint, scissor, fringe, fringe, -1.0f);
	}

	return;

error:
	// We get here if call alloc was ok, but something else is not.
	// Roll back the last call to prevent drawing it.
	if (gl->ncalls > 0) gl->ncalls--;
}

static void glnvg__renderStroke(void* uptr, NVGpaint* paint, NVGcompositeOperationState compositeOperation, NVGscissor* scissor, float fringe,
								float strokeWidth, const NVGpath* paths, int npaths)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGcall* call = glnvg__allocCall(gl);
	int i, maxverts, offset;

	if (call == NULL) return;

	call->type = GLNVG_STROKE;
	call->pathOffset = glnvg__allocPaths(gl, npaths);
	if (call->pathOffset == -1) goto error;
	call->pathCount = npaths;
	call->image = paint->image;
	call->blendFunc = glnvg__blendCompositeOperation(compositeOperation);

	// Allocate vertices for all the paths.
	maxverts = glnvg__maxVertCount(paths, npaths);
	offset = glnvg__allocVerts(gl, maxverts);
	if (offset == -1) goto error;

	for (i = 0; i < npaths; i++) {
		GLNVGpath* copy = &gl->paths[call->pathOffset + i];
		const NVGpath* path = &paths[i];
		memset(copy, 0, sizeof(GLNVGpath));
		if (path->nstroke) {
			copy->strokeOffset = offset;
			copy->strokeCount = path->nstroke;
			memcpy(&gl->verts[offset], path->stroke, sizeof(NVGvertex) * path->nstroke);
			offset += path->nstroke;
		}
	}

	if (gl->flags & NVG_STENCIL_STROKES) {
		// Fill shader
		call->uniformOffset = glnvg__allocFragUniforms(gl, 2);
		if (call->uniformOffset == -1) goto error;

		glnvg__convertPaint(gl, nvg__fragUniformPtr(gl, call->uniformOffset), paint, scissor, strokeWidth, fringe, -1.0f);
		glnvg__convertPaint(gl, nvg__fragUniformPtr(gl, call->uniformOffset + gl->fragSize), paint, scissor, strokeWidth, fringe, 1.0f - 0.5f/255.0f);

	} else {
		// Fill shader
		call->uniformOffset = glnvg__allocFragUniforms(gl, 1);
		if (call->uniformOffset == -1) goto error;
		glnvg__convertPaint(gl, nvg__fragUniformPtr(gl, call->uniformOffset), paint, scissor, strokeWidth, fringe, -1.0f);
	}

	return;

error:
	// We get here if call alloc was ok, but something else is not.
	// Roll back the last call to prevent drawing it.
	if (gl->ncalls > 0) gl->ncalls--;
}

static void glnvg__renderTriangles(void* uptr, NVGpaint* paint, NVGcompositeOperationState compositeOperation, NVGscissor* scissor,
								   const NVGvertex* verts, int nverts, float fringe)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGcall* call = glnvg__allocCall(gl);
	GLNVGfragUniforms* frag;

	if (call == NULL) return;

	call->type = GLNVG_TRIANGLES;
	call->image = paint->image;
	call->blendFunc = glnvg__blendCompositeOperation(compositeOperation);

	// Allocate vertices for all the paths.
	call->triangleOffset = glnvg__allocVerts(gl, nverts);
	if (call->triangleOffset == -1) goto error;
	call->triangleCount = nverts;

	memcpy(&gl->verts[call->triangleOffset], verts, sizeof(NVGvertex) * nverts);

	// Fill shader
	call->uniformOffset = glnvg__allocFragUniforms(gl, 1);
	if (call->uniformOffset == -1) goto error;
	frag = nvg__fragUniformPtr(gl, call->uniformOffset);
	glnvg__convertPaint(gl, frag, paint, scissor, 1.0f, fringe, -1.0f);
	frag->type = NSVG_SHADER_IMG;
	frag->extent[0] = paint->textContrast;	// NanoVGX2: text shaders do not use extent

	return;

error:
	// We get here if call alloc was ok, but something else is not.
	// Roll back the last call to prevent drawing it.
	if (gl->ncalls > 0) gl->ncalls--;
}

#if NANOVG_GL_SLUG
static void glnvg__renderSlugTriangles(void* uptr, NVGpaint* paint, NVGcompositeOperationState compositeOperation, NVGscissor* scissor,
									   const NVGslugVertex* verts, int nverts)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGcall* call;
	GLNVGfragUniforms* frag;

	if (!gl->slugOk || nverts <= 0) return;
	call = glnvg__allocCall(gl);
	if (call == NULL) return;

	call->type = GLNVG_SLUG;
	call->image = 0;
	call->blendFunc = glnvg__blendCompositeOperation(compositeOperation);

	if (gl->nslugverts + nverts > gl->cslugverts) {
		int c = glnvg__maxi(gl->nslugverts + nverts, 1024) + gl->cslugverts/2;
		NVGslugVertex* v = (NVGslugVertex*)realloc(gl->slugVerts, sizeof(NVGslugVertex) * c);
		if (v == NULL) goto error;
		gl->slugVerts = v;
		gl->cslugverts = c;
	}
	call->triangleOffset = gl->nslugverts;
	call->triangleCount = nverts;
	memcpy(&gl->slugVerts[gl->nslugverts], verts, sizeof(NVGslugVertex) * nverts);
	gl->nslugverts += nverts;

	call->uniformOffset = glnvg__allocFragUniforms(gl, 1);
	if (call->uniformOffset == -1) goto error;
	frag = nvg__fragUniformPtr(gl, call->uniformOffset);
	glnvg__convertPaint(gl, frag, paint, scissor, 1.0f, 1.0f, -1.0f);
	frag->type = NSVG_SHADER_SLUG;
	frag->extent[0] = paint->textContrast;	// NanoVGX2: text shaders do not use extent
	return;

error:
	if (gl->ncalls > 0) gl->ncalls--;
}
#endif

// NanoVGX2: LCD text. The atlas holds R, G and B coverage in three texels per pixel.
static void glnvg__renderTrianglesLCD(void* uptr, NVGpaint* paint, NVGcompositeOperationState compositeOperation, NVGscissor* scissor,
									  const NVGvertex* verts, int nverts, float fringe, int subpixel)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGcall* call;
	GLNVGfragUniforms* frag;
	GLNVGtexture* tex;
	int ncalls = gl->ncalls;

	glnvg__renderTriangles(uptr, paint, compositeOperation, scissor, verts, nverts, fringe);
	if (gl->ncalls == ncalls) return;

	call = &gl->calls[gl->ncalls-1];
	frag = nvg__fragUniformPtr(gl, call->uniformOffset);
	frag->type = NSVG_SHADER_LCD;
	tex = glnvg__findTexture(gl, paint->image);
	frag->radius = (tex != NULL && tex->width > 0) ? 1.0f / tex->width : 0.0f;	// one texel
	frag->feather = 0.0f;
	if (subpixel && gl->dualSource) {
		frag->feather = 1.0f;
		call->blendFunc.srcRGB = GL_ONE;
		call->blendFunc.dstRGB = GLNVG_ONE_MINUS_SRC1_COLOR;
		call->blendFunc.srcAlpha = GL_ONE;
		call->blendFunc.dstAlpha = GL_ONE_MINUS_SRC_ALPHA;
	}
}

#if NANOVG_GL_SLUG
static GLNVGblend glnvg__blendSourceOver(void)
{
	GLNVGblend b;
	b.srcRGB = GL_ONE;
	b.dstRGB = GL_ONE_MINUS_SRC_ALPHA;
	b.srcAlpha = GL_ONE;
	b.dstAlpha = GL_ONE_MINUS_SRC_ALPHA;
	return b;
}

// NanoVGX2: a solid colour paint without scissor, for building the clip mask.
static void glnvg__solidFrag(GLNVGfragUniforms* frag, NVGcolor c)
{
	memset(frag, 0, sizeof(*frag));
	frag->innerCol = glnvg__premulColor(c);
	frag->outerCol = frag->innerCol;
	frag->scissorExt[0] = frag->scissorExt[1] = 1.0f;
	frag->scissorScale[0] = frag->scissorScale[1] = 1.0f;
	frag->feather = 1.0f;
	frag->strokeMult = 1.0f;
	frag->strokeThr = -1.0f;
	frag->type = NSVG_SHADER_FILLGRAD;
}

static int glnvg__renderClip(void* uptr, const NVGpath* paths, int npaths, float fringe)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGcall* call;
	NVGvertex* quad;
	GLNVGfragUniforms* frag;
	int i, maxverts, offset;
	NVG_NOTUSED(fringe);

	if (!gl->fxOk) return 0;
	call = glnvg__allocCall(gl);
	if (call == NULL) return 1;
	gl->usesTargets = 1;
	if (paths == NULL) {
		call->type = GLNVG_CLIPRESET;
		return 1;
	}

	call->type = GLNVG_CLIP;
	call->pathOffset = glnvg__allocPaths(gl, npaths);
	if (call->pathOffset == -1) goto error;
	call->pathCount = npaths;
	call->blendFunc = glnvg__blendSourceOver();

	maxverts = glnvg__maxVertCount(paths, npaths) + 4;
	offset = glnvg__allocVerts(gl, maxverts);
	if (offset == -1) goto error;
	for (i = 0; i < npaths; i++) {
		GLNVGpath* copy = &gl->paths[call->pathOffset + i];
		const NVGpath* path = &paths[i];
		memset(copy, 0, sizeof(GLNVGpath));
		if (path->nfill > 0) {
			copy->fillOffset = offset;
			copy->fillCount = path->nfill;
			memcpy(&gl->verts[offset], path->fill, sizeof(NVGvertex) * path->nfill);
			offset += path->nfill;
		}
		if (path->nstroke > 0) {
			copy->strokeOffset = offset;
			copy->strokeCount = path->nstroke;
			memcpy(&gl->verts[offset], path->stroke, sizeof(NVGvertex) * path->nstroke);
			offset += path->nstroke;
		}
	}
	// A quad over the whole view, for clearing the mask outside the path.
	call->triangleOffset = offset;
	call->triangleCount = 4;
	quad = &gl->verts[offset];
	glnvg__vset(&quad[0], gl->view[0] + 1.0f, gl->view[1] + 1.0f, 0.5f, 1.0f);
	glnvg__vset(&quad[1], gl->view[0] + 1.0f, -1.0f, 0.5f, 1.0f);
	glnvg__vset(&quad[2], -1.0f, gl->view[1] + 1.0f, 0.5f, 1.0f);
	glnvg__vset(&quad[3], -1.0f, -1.0f, 0.5f, 1.0f);

	// Uniforms: stencil pass, edge (white, alpha = coverage), outside (transparent).
	call->uniformOffset = glnvg__allocFragUniforms(gl, 3);
	if (call->uniformOffset == -1) goto error;
	frag = nvg__fragUniformPtr(gl, call->uniformOffset);
	memset(frag, 0, sizeof(*frag));
	frag->strokeThr = -1.0f;
	frag->type = NSVG_SHADER_SIMPLE;
	glnvg__solidFrag(nvg__fragUniformPtr(gl, call->uniformOffset + gl->fragSize), nvgRGBA(255, 255, 255, 255));
	glnvg__solidFrag(nvg__fragUniformPtr(gl, call->uniformOffset + 2*gl->fragSize), nvgRGBA(0, 0, 0, 0));
	return 1;

error:
	if (gl->ncalls > 0) gl->ncalls--;
	return 1;
}

static int glnvg__renderLayerBegin(void* uptr)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGcall* call;
	if (!gl->fxOk || gl->recLayers >= GLNVG_MAX_LAYERS) return 0;
	call = glnvg__allocCall(gl);
	if (call == NULL) return 0;
	call->type = GLNVG_LAYERBEGIN;
	call->blendFunc = glnvg__blendSourceOver();
	gl->recLayers++;
	gl->usesTargets = 1;
	return 1;
}

static void glnvg__renderLayerEnd(void* uptr, const NVGlayerEffect* effect, float alpha,
								  NVGcompositeOperationState compositeOperation, const float* bounds)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	GLNVGcall* call;
	GLNVGlayerCall* lc;
	if (gl->recLayers == 0) return;
	gl->recLayers--;
	if (gl->nlayerCalls + 1 > gl->clayerCalls) {
		int c = glnvg__maxi(16, gl->clayerCalls * 2);
		GLNVGlayerCall* calls = (GLNVGlayerCall*)realloc(gl->layerCalls, sizeof(GLNVGlayerCall) * c);
		if (calls == NULL) return;
		gl->layerCalls = calls;
		gl->clayerCalls = c;
	}
	// Always record the end, even if the call list cannot grow, so layers stay paired.
	call = glnvg__allocCall(gl);
	if (call == NULL) return;
	lc = &gl->layerCalls[gl->nlayerCalls];
	lc->effect = *effect;
	lc->alpha = alpha;
	memcpy(lc->bounds, bounds, sizeof(lc->bounds));
	call->type = GLNVG_LAYEREND;
	call->layer = gl->nlayerCalls++;
	call->blendFunc = glnvg__blendCompositeOperation(compositeOperation);
}
#endif

static void glnvg__renderDelete(void* uptr)
{
	GLNVGcontext* gl = (GLNVGcontext*)uptr;
	int i;
	if (gl == NULL) return;

	glnvg__deleteShader(&gl->shader);
#if NANOVG_GL_SLUG
	if (gl->slugOk) glnvg__deleteShader(&gl->slugShader);
	if (gl->slugCurveTex != 0) glDeleteTextures(1, &gl->slugCurveTex);
	if (gl->slugBandTex != 0) glDeleteTextures(1, &gl->slugBandTex);
	if (gl->slugVertBuf != 0) glDeleteBuffers(1, &gl->slugVertBuf);
	free(gl->slugVerts);
	// NanoVGX2: layers and clipping
	if (gl->fxOk) glnvg__deleteShader(&gl->fxShader);
	if (gl->fxVertBuf != 0) glDeleteBuffers(1, &gl->fxVertBuf);
	for (i = 0; i <= GLNVG_MAX_LAYERS; i++) glnvg__deleteTarget(&gl->layerTargets[i]);
	glnvg__deleteTarget(&gl->clipTarget);
	glnvg__deleteTarget(&gl->blurTargets[0]);
	glnvg__deleteTarget(&gl->blurTargets[1]);
	free(gl->layerCalls);
#endif

#if NANOVG_GL3
#if NANOVG_GL_USE_UNIFORMBUFFER
	if (gl->fragBuf != 0)
		glDeleteBuffers(1, &gl->fragBuf);
#endif
	if (gl->vertArr != 0)
		glDeleteVertexArrays(1, &gl->vertArr);
#endif
	if (gl->vertBuf != 0)
		glDeleteBuffers(1, &gl->vertBuf);

	for (i = 0; i < gl->ntextures; i++) {
		if (gl->textures[i].tex != 0 && (gl->textures[i].flags & NVG_IMAGE_NODELETE) == 0)
			glDeleteTextures(1, &gl->textures[i].tex);
	}
	free(gl->textures);

	free(gl->paths);
	free(gl->verts);
	free(gl->uniforms);
	free(gl->calls);

	free(gl);
}


#if defined NANOVG_GL2
NVGcontext* nvgCreateGL2(int flags)
#elif defined NANOVG_GL3
NVGcontext* nvgCreateGL3(int flags)
#elif defined NANOVG_GLES2
NVGcontext* nvgCreateGLES2(int flags)
#elif defined NANOVG_GLES3
NVGcontext* nvgCreateGLES3(int flags)
#endif
{
	NVGparams params;
	NVGcontext* ctx = NULL;
	GLNVGcontext* gl = (GLNVGcontext*)malloc(sizeof(GLNVGcontext));
	if (gl == NULL) goto error;
	memset(gl, 0, sizeof(GLNVGcontext));

	memset(&params, 0, sizeof(params));
	params.renderCreate = glnvg__renderCreate;
	params.renderCreateTexture = glnvg__renderCreateTexture;
	params.renderDeleteTexture = glnvg__renderDeleteTexture;
	params.renderUpdateTexture = glnvg__renderUpdateTexture;
	params.renderGetTextureSize = glnvg__renderGetTextureSize;
	params.renderViewport = glnvg__renderViewport;
	params.renderCancel = glnvg__renderCancel;
	params.renderFlush = glnvg__renderFlush;
	params.renderFill = glnvg__renderFill;
	params.renderStroke = glnvg__renderStroke;
	params.renderTriangles = glnvg__renderTriangles;
	params.renderDelete = glnvg__renderDelete;
	params.renderTrianglesLCD = glnvg__renderTrianglesLCD;
#if NANOVG_GL_SLUG
	params.renderClip = glnvg__renderClip;
	params.renderLayerBegin = glnvg__renderLayerBegin;
	params.renderLayerEnd = glnvg__renderLayerEnd;
	params.renderSlugUpdate = glnvg__renderSlugUpdate;
	params.renderSlugTriangles = glnvg__renderSlugTriangles;
#endif
	params.userPtr = gl;
	params.edgeAntiAlias = flags & NVG_ANTIALIAS ? 1 : 0;

	gl->flags = flags;

	ctx = nvgCreateInternal(&params);
	if (ctx == NULL) goto error;

	return ctx;

error:
	// 'gl' is freed by nvgDeleteInternal.
	if (ctx != NULL) nvgDeleteInternal(ctx);
	return NULL;
}

#if defined NANOVG_GL2
void nvgDeleteGL2(NVGcontext* ctx)
#elif defined NANOVG_GL3
void nvgDeleteGL3(NVGcontext* ctx)
#elif defined NANOVG_GLES2
void nvgDeleteGLES2(NVGcontext* ctx)
#elif defined NANOVG_GLES3
void nvgDeleteGLES3(NVGcontext* ctx)
#endif
{
	nvgDeleteInternal(ctx);
}

void nvglSetGrayscale(NVGcontext* ctx, int enabled)
{
	GLNVGcontext* gl = (GLNVGcontext*)nvgInternalParams(ctx)->userPtr;
	gl->grayscale = enabled ? 1.0f : 0.0f;
}

#if defined NANOVG_GL2
int nvglCreateImageFromHandleGL2(NVGcontext* ctx, GLuint textureId, int w, int h, int imageFlags)
#elif defined NANOVG_GL3
int nvglCreateImageFromHandleGL3(NVGcontext* ctx, GLuint textureId, int w, int h, int imageFlags)
#elif defined NANOVG_GLES2
int nvglCreateImageFromHandleGLES2(NVGcontext* ctx, GLuint textureId, int w, int h, int imageFlags)
#elif defined NANOVG_GLES3
int nvglCreateImageFromHandleGLES3(NVGcontext* ctx, GLuint textureId, int w, int h, int imageFlags)
#endif
{
	GLNVGcontext* gl = (GLNVGcontext*)nvgInternalParams(ctx)->userPtr;
	GLNVGtexture* tex = glnvg__allocTexture(gl);

	if (tex == NULL) return 0;

	tex->type = NVG_TEXTURE_RGBA;
	tex->tex = textureId;
	tex->flags = imageFlags;
	tex->width = w;
	tex->height = h;

	return tex->id;
}

#if defined NANOVG_GL2
GLuint nvglImageHandleGL2(NVGcontext* ctx, int image)
#elif defined NANOVG_GL3
GLuint nvglImageHandleGL3(NVGcontext* ctx, int image)
#elif defined NANOVG_GLES2
GLuint nvglImageHandleGLES2(NVGcontext* ctx, int image)
#elif defined NANOVG_GLES3
GLuint nvglImageHandleGLES3(NVGcontext* ctx, int image)
#endif
{
	GLNVGcontext* gl = (GLNVGcontext*)nvgInternalParams(ctx)->userPtr;
	GLNVGtexture* tex = glnvg__findTexture(gl, image);
	return tex->tex;
}

#endif /* NANOVG_GL_IMPLEMENTATION */
