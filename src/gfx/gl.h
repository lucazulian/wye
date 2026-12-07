// The one place that includes OpenGL headers. Wye targets OpenGL 3.3 core,
// the newest version available everywhere (macOS stops at 4.1).
#ifndef WYE_GL_H
#define WYE_GL_H

#ifdef __APPLE__
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#endif
