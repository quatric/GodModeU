/* softgl GLU replacement. Public domain (see GL/gl.h). projectM includes
 * <GL/glu.h> but its renderer calls no GLU function; gluOrtho2D is given
 * for convenience. */
#ifndef SOFTGL_GLU_H
#define SOFTGL_GLU_H
#include <GL/gl.h>
#ifdef __cplusplus
extern "C" {
#endif
void gluOrtho2D(GLdouble l, GLdouble r, GLdouble b, GLdouble t);
#ifdef __cplusplus
}
#endif
#endif
