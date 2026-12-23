/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WEBGL_H
#define WEBGL_H
/*
 * WebGL 1.0 und WebGL 2.0 (+ OES_element_index_uint, OES_vertex_array_object, ANGLE_instanced_arrays, OES_standard_derivatives u. a.) als Software-Rasterizer.
 * Alles selbst geschrieben: Zustand, Puffer, Texturen (2D, Cube, 3D, 2D-Array, Float-/Ganzzahl-/Tiefenformate, Sampler-Objekte), Framebuffer mit mehreren
 * Farbzielen, Vertex-/Fragment-Verarbeitung (Shader laufen im GLSL-Interpreter glsl.c, GLSL ES 1.00 und 3.00), Clipping, Rasterisierung mit
 * perspektivisch korrekter Interpolation, Tiefen-/Schablonen-/Blend-Stufen, Uniform-Bloecke, Transform Feedback, Abfragen, Instanzierung.
 * Gehoert (wie glsl.c) zur QuickJS-Gruppe des Makefiles: braucht SSE2-Gleitkomma.
 *
 * Die Argumente der Operationen (a[] = Zahlen in Reihenfolge, s = Zeichenkette, buf = ArrayBuffer) stehen in qjs_prelude.js (Abschnitt WebGL);
 * Rueckgabe: eine Zahl, eine Liste (optional mit Zeichenkette zuerst), ein ArrayBuffer oder true/undefined.
 */
#include <stdint.h>

struct dom_node;

#define GL_OPLIST(X) \
    X(init) X(viewport) X(scissor) X(enable) X(disable) X(isenabled) X(clearcolor) X(cleardepth) X(clearstencil) X(clear) X(colormask) X(depthmask) X(depthfunc) X(depthrange) \
    X(stencilfunc) X(stencilop) X(stencilmask) X(blendfunc) X(blendequation) X(blendcolor) X(cullface) X(frontface) X(linewidth) X(polygonoffset) X(pixelstorei) \
    X(getparameter) X(geterror) X(readpixels) X(finish) \
    X(createbuffer) X(bindbuffer) X(bufferdata) X(buffersubdata) X(deletebuffer) X(isbuffer) X(getbufferparameter) \
    X(enableattrib) X(disableattrib) X(attribpointer) X(attrib4f) X(attribdivisor) \
    X(createshader) X(shadersource) X(compileshader) X(getshaderparam) X(getshaderlog) X(getshadersource) X(deleteshader) \
    X(createprogram) X(attachshader) X(detachshader) X(linkprogram) X(useprogram) X(getprogramparam) X(getprogramlog) X(bindattriblocation) X(getattriblocation) \
    X(getuniformlocation) X(getactiveattrib) X(getactiveuniform) X(uniform) X(uniformmatrix) X(getuniform) X(deleteprogram) X(validateprogram) \
    X(createtexture) X(bindtexture) X(activetexture) X(teximage) X(texsubimage) X(texparameter) X(gettexparameter) X(generatemipmap) X(deletetexture) X(copytex) \
    X(createframebuffer) X(bindframebuffer) X(framebuffertexture) X(framebufferrenderbuffer) X(checkframebuffer) X(deleteframebuffer) \
    X(createrenderbuffer) X(bindrenderbuffer) X(renderbufferstorage) X(deleterenderbuffer) \
    X(createvao) X(bindvao) X(deletevao) \
    X(drawarrays) X(drawelements) X(drawarrays_inst) X(drawelements_inst) X(release) \
    /* WebGL 2 */ \
    X(attribipointer) X(attribi4) X(bindbufferbase) X(bindbufferrange) X(copybuffersub) X(getbuffersub) \
    X(texstorage) X(copytexsub3d) X(getfbattachparam) X(getrbparam) X(drawbuffers) X(readbuffer) X(clearbuffer) X(blitfb) X(getinternalformat) \
    X(createsampler) X(deletesampler) X(bindsampler) X(samplerparam) X(getsamplerparam) \
    X(createtf) X(deletetf) X(bindtf) X(begintf) X(endtf) X(pausetf) X(resumetf) X(tfvaryings) X(gettfvarying) \
    X(createquery) X(deletequery) X(beginquery) X(endquery) X(getquery) X(getqueryparam) \
    X(getuniformblockindex) X(getublockparam) X(getublockname) X(ublockbinding) X(getuniformindices) X(getactiveuniforms) X(getfragdataloc) \
    X(getindexed) X(getvertexattrib) X(gettexlevelparam)

enum {
#define X(n) GLO_##n,
    GL_OPLIST(X)
#undef X
    GLO_ANZ
};

struct gl_ret { double v[8]; int nv; char str[1024]; int has_str; void* bytes; unsigned nbytes; };

/* Rueckgabe: 1 = ok (Ergebnis in r), 0 = nicht moeglich. a = Zahlen, s = Zeichenkette, buf = ArrayBuffer-Inhalt */
int gl_op(struct dom_node* n, int op, const double* a, int na, const char* s, const void* buf, unsigned blen, struct gl_ret* r);
void gl_knoten_frei(struct dom_node* n);
#endif
