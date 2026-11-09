/* nanovg OpenGL 3 backend, compiled against RmlUi's glad loader so both
   libraries share one set of GL function pointers (loaded by RmlGL3::Initialize). */
#include "RmlUi_Include_GL3.h"
#include "nanovgx.h"
#define NANOVG_GL3_IMPLEMENTATION
#include "nanovgx_gl.h"
#include "nanovgx_gl_utils.h"
