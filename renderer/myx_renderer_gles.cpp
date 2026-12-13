/* SPDX-License-Identifier: GPL-3.0-only */
/* Native Android GLES2 backend for Mini3's renderer vtable. */
#ifdef __ANDROID__
#include "myx_renderer_gles.h"
extern "C" {
#include "mini3/m3_geometry.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_material.h"
}
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <android/log.h>
#include <cstdlib>
#include <cstddef>
#include <cstring>
#include <vector>
#include <utility>
#include <new>

namespace {
struct G { GLuint vbo=0, ibo=0; GLsizei count=0; GLenum indexType=GL_UNSIGNED_SHORT; };
struct S { GLuint program=0; GLint mvp=-1, model=-1, diffuse=-1, ambient=-1, lightdir=-1, lightcolor=-1, texture=-1, hasTexture=-1; };
struct B { EGLDisplay display=EGL_NO_DISPLAY; EGLConfig config=nullptr; EGLContext context=EGL_NO_CONTEXT; EGLSurface surface=EGL_NO_SURFACE; ANativeWindow* window=nullptr; int width=0,height=0; S shader[2]; GLuint overlayProgram=0,overlayTexture=0; int overlayW=0,overlayH=0; std::vector<std::pair<const m3_texture*,GLuint>> textures; };
struct V { float p[3], n[3], c[3], uv[2]; };

GLuint compile(GLenum type, const char *src) {
    GLuint sh=glCreateShader(type); glShaderSource(sh,1,&src,nullptr); glCompileShader(sh);
    GLint ok=0; glGetShaderiv(sh,GL_COMPILE_STATUS,&ok);
    if (!ok) { GLint n=0; glGetShaderiv(sh,GL_INFO_LOG_LENGTH,&n); std::vector<char> log((size_t)(n>1?n:2)); glGetShaderInfoLog(sh,n,nullptr,log.data()); __android_log_print(ANDROID_LOG_ERROR,"myx-gles","shader compile: %s",log.data()); glDeleteShader(sh); return 0; }
    return sh;
}
GLuint program_create() {
    static const char *vs="attribute vec3 aPos;attribute vec3 aNormal;attribute vec3 aColor;attribute vec2 aUv;uniform mat4 uMvp;uniform mat4 uModel;uniform vec3 uAmbient;uniform vec3 uLightDir;uniform vec3 uLightColor;varying vec3 vColor;varying vec2 vUv;void main(){vec3 n=normalize(mat3(uModel)*aNormal);float d=max(dot(n,normalize(uLightDir)),0.0);vColor=aColor*(uAmbient+uLightColor*d);vUv=aUv;gl_Position=uMvp*vec4(aPos,1.0);} ";
    static const char *fs="precision mediump float;uniform vec3 uDiffuse;uniform sampler2D uTexture;uniform float uHasTexture;varying vec3 vColor;varying vec2 vUv;void main(){vec4 t=mix(vec4(1.0),texture2D(uTexture,vUv),uHasTexture);gl_FragColor=vec4(clamp(vColor*uDiffuse*t.rgb,0.0,1.0),t.a);} ";
    GLuint v=compile(GL_VERTEX_SHADER,vs), f=compile(GL_FRAGMENT_SHADER,fs); if(!v||!f){if(v)glDeleteShader(v);if(f)glDeleteShader(f);return 0;}
    GLuint p=glCreateProgram(); glAttachShader(p,v);glAttachShader(p,f);glBindAttribLocation(p,0,"aPos");glBindAttribLocation(p,1,"aNormal");glBindAttribLocation(p,2,"aColor");glBindAttribLocation(p,3,"aUv");glLinkProgram(p);glDeleteShader(v);glDeleteShader(f);
    GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);if(!ok){GLint n=0;glGetProgramiv(p,GL_INFO_LOG_LENGTH,&n);std::vector<char> log((size_t)(n>1?n:2));glGetProgramInfoLog(p,n,nullptr,log.data());__android_log_print(ANDROID_LOG_ERROR,"myx-gles","program link: %s",log.data());glDeleteProgram(p);return 0;} return p;
}
bool make_current(B *b) { return b && b->display!=EGL_NO_DISPLAY && b->surface!=EGL_NO_SURFACE && eglMakeCurrent(b->display,b->surface,b->surface,b->context)==EGL_TRUE; }
bool bind_window(B *b, ANativeWindow *w) {
    if(!b||!w)return false;
    if(b->surface!=EGL_NO_SURFACE){eglMakeCurrent(b->display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);eglDestroySurface(b->display,b->surface);b->surface=EGL_NO_SURFACE;}
    if(b->window){ANativeWindow_release(b->window);b->window=nullptr;}
    ANativeWindow_acquire(w);b->window=w;
    EGLint format=0;eglGetConfigAttrib(b->display,b->config,EGL_NATIVE_VISUAL_ID,&format);ANativeWindow_setBuffersGeometry(w,0,0,format);
    b->surface=eglCreateWindowSurface(b->display,b->config,w,nullptr); if(b->surface==EGL_NO_SURFACE)return false;
    if(!make_current(b))return false;
    EGLint ww=0,hh=0;eglQuerySurface(b->display,b->surface,EGL_WIDTH,&ww);eglQuerySurface(b->display,b->surface,EGL_HEIGHT,&hh);b->width=ww;b->height=hh;glViewport(0,0,ww,hh);return true;
}
void *create(void *user,const m3_renderer_caps*) {
    auto *b=new(std::nothrow) B();if(!b)return nullptr;
    b->display=eglGetDisplay(EGL_DEFAULT_DISPLAY);if(b->display==EGL_NO_DISPLAY||!eglInitialize(b->display,nullptr,nullptr)) {delete b;return nullptr;}
    const EGLint attrs[]={EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};EGLConfig cfg;EGLint n=0;
    if(!eglChooseConfig(b->display,attrs,&cfg,1,&n)||n<1){eglTerminate(b->display);delete b;return nullptr;}
    b->config=cfg;const EGLint ca[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};b->context=eglCreateContext(b->display,cfg,EGL_NO_CONTEXT,ca);
    if(b->context==EGL_NO_CONTEXT){eglTerminate(b->display);delete b;return nullptr;}
    if(user&&!bind_window(b,(ANativeWindow*)user)){eglDestroyContext(b->display,b->context);eglTerminate(b->display);delete b;return nullptr;}
    for(auto &s:b->shader){s.program=program_create();if(!s.program){for(auto &q:b->shader)if(q.program)glDeleteProgram(q.program);if(b->surface!=EGL_NO_SURFACE)eglDestroySurface(b->display,b->surface);eglDestroyContext(b->display,b->context);eglTerminate(b->display);delete b;return nullptr;}s.mvp=glGetUniformLocation(s.program,"uMvp");s.model=glGetUniformLocation(s.program,"uModel");s.diffuse=glGetUniformLocation(s.program,"uDiffuse");s.ambient=glGetUniformLocation(s.program,"uAmbient");s.lightdir=glGetUniformLocation(s.program,"uLightDir");s.lightcolor=glGetUniformLocation(s.program,"uLightColor");s.texture=glGetUniformLocation(s.program,"uTexture");s.hasTexture=glGetUniformLocation(s.program,"uHasTexture");}
    if (b->surface != EGL_NO_SURFACE) eglMakeCurrent(b->display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    return b;
}
void destroy(void *p){auto*b=(B*)p;if(!b)return;if(b->display!=EGL_NO_DISPLAY){eglMakeCurrent(b->display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);for(auto&s:b->shader)if(s.program)glDeleteProgram(s.program);for(auto&t:b->textures)glDeleteTextures(1,&t.second);if(b->overlayTexture)glDeleteTextures(1,&b->overlayTexture);if(b->overlayProgram)glDeleteProgram(b->overlayProgram);if(b->surface!=EGL_NO_SURFACE)eglDestroySurface(b->display,b->surface);if(b->context!=EGL_NO_CONTEXT)eglDestroyContext(b->display,b->context);eglTerminate(b->display);}if(b->window)ANativeWindow_release(b->window);delete b;}
bool viewport(void*p,int32_t x,int32_t y,int32_t w,int32_t h){auto*b=(B*)p;if(w<=0||h<=0||!make_current(b))return false;b->width=w;b->height=h;glViewport(x,y,w,h);return true;}
void *geometry(void*p,const m3_mesh*m){auto*b=(B*)p;if(!make_current(b)||!m)return nullptr;auto*g=new(std::nothrow)G();if(!g)return nullptr;size_t vc=m3_mesh_vertex_count(m),ic=m3_mesh_index_count(m);const auto*pos=m3_mesh_positions(m);const auto*norm=m3_mesh_normals(m);const auto*col=m3_mesh_colors(m);const auto*uv=m3_mesh_uvs(m);const auto*idx=m3_mesh_indices(m);if(!pos||!idx||ic>0x7fffffff||vc>65535){delete g;return nullptr;}std::vector<V> v(vc);for(size_t i=0;i<vc;i++){memcpy(v[i].p,&pos[i],sizeof(v[i].p));if(norm)memcpy(v[i].n,&norm[i],sizeof(v[i].n));else v[i].n[1]=1.f;if(col)memcpy(v[i].c,&col[i],sizeof(v[i].c));else v[i].c[0]=v[i].c[1]=v[i].c[2]=1.f;if(uv){v[i].uv[0]=uv[i*2];v[i].uv[1]=uv[i*2+1];}}glGenBuffers(1,&g->vbo);glBindBuffer(GL_ARRAY_BUFFER,g->vbo);glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)(v.size()*sizeof(V)),v.data(),GL_STATIC_DRAW);std::vector<uint16_t> ix(ic);for(size_t i=0;i<ic;i++){if(idx[i]>=vc){glDeleteBuffers(1,&g->vbo);delete g;return nullptr;}ix[i]=(uint16_t)idx[i];}glGenBuffers(1,&g->ibo);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,g->ibo);glBufferData(GL_ELEMENT_ARRAY_BUFFER,(GLsizeiptr)(ic*sizeof(uint16_t)),ix.data(),GL_STATIC_DRAW);g->count=(GLsizei)ic;if(glGetError()!=GL_NO_ERROR){glDeleteBuffers(1,&g->vbo);glDeleteBuffers(1,&g->ibo);delete g;return nullptr;}return g;}
void destroy_geometry(void*p,void*q){if(!q)return;auto*g=(G*)q;if(make_current((B*)p)){glDeleteBuffers(1,&g->vbo);glDeleteBuffers(1,&g->ibo);}delete g;}
void *shader(void*p,m3_shading_mode mode){auto*b=(B*)p;return b&&mode<=M3_SHADING_GOURAUD?&b->shader[(int)mode]:nullptr;}
void destroy_shader(void*,void*){}
GLuint texture_for(B*b,const m3_texture*t){if(!t)return 0;for(auto&e:b->textures)if(e.first==t)return e.second;GLuint id=0;glGenTextures(1,&id);if(!id)return 0;glBindTexture(GL_TEXTURE_2D,id);GLenum fmt=m3_texture_get_format(t)==M3_TEXTURE_RGBA8?GL_RGBA:GL_RGB;glPixelStorei(GL_UNPACK_ALIGNMENT,1);glTexImage2D(GL_TEXTURE_2D,0,(GLint)fmt,(GLsizei)m3_texture_width(t),(GLsizei)m3_texture_height(t),0,fmt,GL_UNSIGNED_BYTE,m3_texture_pixels(t));glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,m3_texture_get_filter(t)==M3_TEXTURE_FILTER_LINEAR?GL_LINEAR:GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,m3_texture_get_filter(t)==M3_TEXTURE_FILTER_LINEAR?GL_LINEAR:GL_NEAREST);GLint wrap=m3_texture_get_wrap(t)==M3_TEXTURE_WRAP_CLAMP?GL_CLAMP_TO_EDGE:GL_REPEAT;glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,wrap);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,wrap);if(glGetError()!=GL_NO_ERROR){glDeleteTextures(1,&id);return 0;}b->textures.emplace_back(t,id);return id;}
void begin(void*p,const m3_frame*){auto*b=(B*)p;if(!make_current(b))return;glViewport(0,0,b->width,b->height);glEnable(GL_DEPTH_TEST);glDepthFunc(GL_LEQUAL);glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);}
void submit(void*p,const m3_frame*f,const m3_draw_item*d,void*gp,void*sp){auto*b=(B*)p;auto*g=(G*)gp;auto*s=(S*)sp;if(!make_current(b)||!f||!d||!g||!s)return;glUseProgram(s->program);m3_mat4 mvp=m3_mat4_multiply(f->proj,m3_mat4_multiply(f->view,d->model));glUniformMatrix4fv(s->mvp,1,GL_FALSE,mvp.m);glUniformMatrix4fv(s->model,1,GL_FALSE,d->model.m);m3_vec3 dc=m3_material_diffuse(d->material);glUniform3f(s->diffuse,dc.x,dc.y,dc.z);const m3_texture*tex=m3_material_texture(d->material);GLuint tid=tex?texture_for(b,tex):0;glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,tid);glUniform1i(s->texture,0);glUniform1f(s->hasTexture,tex&&tid?1.f:0.f);glUniform3f(s->ambient, f->lights.ambient.x,f->lights.ambient.y,f->lights.ambient.z);if(f->lights.directional_count){auto l=f->lights.directional[0];glUniform3f(s->lightdir,l.direction.x,l.direction.y,l.direction.z);glUniform3f(s->lightcolor,l.color.x,l.color.y,l.color.z);}else{glUniform3f(s->lightdir,0,1,0);glUniform3f(s->lightcolor,0,0,0);}glBindBuffer(GL_ARRAY_BUFFER,g->vbo);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,g->ibo);glEnableVertexAttribArray(0);glEnableVertexAttribArray(1);glEnableVertexAttribArray(2);glEnableVertexAttribArray(3);glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(V),(void*)offsetof(V,p));glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,sizeof(V),(void*)offsetof(V,n));glVertexAttribPointer(2,3,GL_FLOAT,GL_FALSE,sizeof(V),(void*)offsetof(V,c));glVertexAttribPointer(3,2,GL_FLOAT,GL_FALSE,sizeof(V),(void*)offsetof(V,uv));glDrawElements(GL_TRIANGLES,g->count,g->indexType,0);}
void end(void*,const m3_frame*){}
const m3_renderer_interface iface={create,destroy,viewport,geometry,destroy_geometry,shader,destroy_shader,begin,submit,end};
}
const m3_renderer_interface *myx_gles_renderer_interface(void){return &iface;}
bool myx_gles_read_rgba(void *ptr,uint8_t *pixels,int width,int height){auto*b=(B*)ptr;if(!pixels||width!=b->width||height!=b->height||!make_current(b))return false;std::vector<uint8_t> raw((size_t)width*(size_t)height*4);glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,raw.data());if(glGetError()!=GL_NO_ERROR)return false;for(int y=0;y<height;y++)memcpy(pixels+(size_t)y*width*4,raw.data()+(size_t)(height-1-y)*width*4,(size_t)width*4);return true;}
bool myx_gles_draw_rgba_overlay(void *ptr,const uint8_t*pixels,int width,int height){auto*b=(B*)ptr;if(!pixels||width!=b->width||height!=b->height||!make_current(b))return false;if(!b->overlayProgram){static const char*vs="attribute vec2 p;attribute vec2 t;varying vec2 uv;void main(){uv=t;gl_Position=vec4(p,0.0,1.0);}";static const char*fs="precision mediump float;uniform sampler2D image;varying vec2 uv;void main(){gl_FragColor=texture2D(image,uv);}";GLuint v=compile(GL_VERTEX_SHADER,vs),f=compile(GL_FRAGMENT_SHADER,fs);if(!v||!f){if(v)glDeleteShader(v);if(f)glDeleteShader(f);return false;}b->overlayProgram=glCreateProgram();glAttachShader(b->overlayProgram,v);glAttachShader(b->overlayProgram,f);glBindAttribLocation(b->overlayProgram,0,"p");glBindAttribLocation(b->overlayProgram,1,"t");glLinkProgram(b->overlayProgram);glDeleteShader(v);glDeleteShader(f);GLint ok=0;glGetProgramiv(b->overlayProgram,GL_LINK_STATUS,&ok);if(!ok){glDeleteProgram(b->overlayProgram);b->overlayProgram=0;return false;}glGenTextures(1,&b->overlayTexture);}glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,b->overlayTexture);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);glPixelStorei(GL_UNPACK_ALIGNMENT,1);if(b->overlayW!=width||b->overlayH!=height){glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels);b->overlayW=width;b->overlayH=height;}else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,pixels);glUseProgram(b->overlayProgram);glUniform1i(glGetUniformLocation(b->overlayProgram,"image"),0);static const GLfloat q[]={-1,-1,0,1, 1,-1,1,1, -1,1,0,0, 1,1,1,0};glBindBuffer(GL_ARRAY_BUFFER,0);glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);glDisable(GL_DEPTH_TEST);glEnableVertexAttribArray(0);glEnableVertexAttribArray(1);glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,4*sizeof(GLfloat),q);glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,4*sizeof(GLfloat),q+2);glDrawArrays(GL_TRIANGLE_STRIP,0,4);glDisable(GL_BLEND);glEnable(GL_DEPTH_TEST);return glGetError()==GL_NO_ERROR;}
bool myx_gles_present(void*ptr){auto*b=(B*)ptr;if(!make_current(b))return false;if(eglSwapBuffers(b->display,b->surface)==EGL_TRUE)return true;EGLint e=eglGetError();__android_log_print(ANDROID_LOG_ERROR,"myx-gles","eglSwapBuffers failed: 0x%x",e);return false;}
#endif
