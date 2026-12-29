#include "mini3/m3_skybox.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef enum { SKY_SOLID, SKY_GRADIENT, SKY_CUBE } sky_kind;
struct m3_skybox {
    sky_kind kind;
    uint64_t identity;
    m3_vec3 a, b;
    m3_quat rotation;
    const m3_texture* faces[6];
};

static uint64_t sky_next_identity = 1;
static m3_skybox* sky_new(sky_kind kind) {
    m3_skybox* s=calloc(1,sizeof(*s));
    if(s){
        s->kind=kind;
        s->identity=sky_next_identity++;
        if(!s->identity) s->identity=sky_next_identity++;
        s->rotation=M3_QUAT_IDENTITY;
    }
    return s;
}
m3_skybox* m3_skybox_create_solid(m3_vec3 color) {
    m3_skybox* s=sky_new(SKY_SOLID);if(s)s->a=color;return s;
}
m3_skybox* m3_skybox_create_gradient(m3_vec3 bottom,m3_vec3 top) {
    m3_skybox* s=sky_new(SKY_GRADIENT);if(s){s->a=bottom;s->b=top;}return s;
}
m3_skybox* m3_skybox_create_cubemap(const m3_texture* const faces[6]) {
    if(!faces)return NULL;
    uint32_t size=0;
    for(int i=0;i<6;i++) {
        if(!faces[i] || m3_texture_width(faces[i])!=m3_texture_height(faces[i]))return NULL;
        if(i==0)size=m3_texture_width(faces[i]);
        else if(m3_texture_width(faces[i])!=size)return NULL;
    }
    m3_skybox* s=sky_new(SKY_CUBE);
    if(s)memcpy(s->faces,faces,sizeof(s->faces));
    return s;
}
void m3_skybox_destroy(m3_skybox* s){free(s);}
void m3_skybox_set_rotation(m3_skybox* s,m3_quat q){if(s)s->rotation=m3_quat_normalize(q);}
m3_quat m3_skybox_rotation(const m3_skybox* s){return s?s->rotation:M3_QUAT_IDENTITY;}

int m3_skybox_describe(const m3_skybox* s, m3_skybox_desc* out) {
    if(!s || !out) return 0;
    memset(out, 0, sizeof(*out));
    out->kind = (m3_skybox_kind)s->kind;
    out->identity = s->identity;
    out->a = s->a;
    out->b = s->b;
    if(s->kind == SKY_CUBE) memcpy(out->faces, s->faces, sizeof(out->faces));
    return 1;
}

static void sky_texel(const m3_texture* tex,int x,int y,float out[4]) {
    uint32_t w=m3_texture_width(tex),h=m3_texture_height(tex);
    if(x<0)x=0;
    if(y<0)y=0;
    if(x>=(int)w)x=(int)w-1;
    if(y>=(int)h)y=(int)h-1;
    int channels=m3_texture_get_format(tex)==M3_TEXTURE_RGBA8?4:3;
    const uint8_t* p=m3_texture_pixels(tex)+((size_t)y*w+(size_t)x)*(size_t)channels;
    out[0]=p[0]/255.0f;out[1]=p[1]/255.0f;out[2]=p[2]/255.0f;out[3]=channels==4?p[3]/255.0f:1.0f;
}
static void sky_sample_face(const m3_texture* tex,float u,float v,float out[4]) {
    uint32_t w=m3_texture_width(tex),h=m3_texture_height(tex);
    u=fmaxf(0,fminf(1,u));v=fmaxf(0,fminf(1,v));
    if(m3_texture_get_filter(tex)==M3_TEXTURE_FILTER_NEAREST) {
        int x=(int)floorf(u*w),y=(int)floorf(v*h);sky_texel(tex,x,y,out);return;
    }
    float fx=u*w-.5f,fy=v*h-.5f;int x0=(int)floorf(fx),y0=(int)floorf(fy);float tx=fx-x0,ty=fy-y0;
    float a[4],b[4],c[4],d[4];sky_texel(tex,x0,y0,a);sky_texel(tex,x0+1,y0,b);
    sky_texel(tex,x0,y0+1,c);sky_texel(tex,x0+1,y0+1,d);
    for(int k=0;k<4;k++)out[k]=(a[k]*(1-tx)+b[k]*tx)*(1-ty)+(c[k]*(1-tx)+d[k]*tx)*ty;
}

int m3_skybox_sample(const m3_skybox* s,m3_vec3 direction,float rgb[3]) {
    if(!rgb)return 0;
    if(!s || !m3_vec3_normalize(direction,&direction)){rgb[0]=rgb[1]=rgb[2]=0;return 0;}
    direction=m3_quat_rotate_vec3(m3_quat_conj(s->rotation),direction);
    if(s->kind==SKY_SOLID){rgb[0]=s->a.x;rgb[1]=s->a.y;rgb[2]=s->a.z;return 1;}
    if(s->kind==SKY_GRADIENT) {
        float t=fmaxf(0,fminf(1,(direction.y+1)*.5f));
        rgb[0]=s->a.x+(s->b.x-s->a.x)*t;
        rgb[1]=s->a.y+(s->b.y-s->a.y)*t;
        rgb[2]=s->a.z+(s->b.z-s->a.z)*t;
        return 1;
    }
    float ax=fabsf(direction.x),ay=fabsf(direction.y),az=fabsf(direction.z),u,v,major;
    int face;
    /* Face-local coordinates follow the conventional cubemap orientation:
       +X(-Z,-Y), -X(+Z,-Y), +Y(+X,+Z), -Y(+X,-Z), +Z(+X,-Y), -Z(-X,-Y). */
    if(ax>=ay&&ax>=az) {
        major=ax;if(direction.x>=0){face=M3_CUBEMAP_POSITIVE_X;u=-direction.z;v=-direction.y;}
        else{face=M3_CUBEMAP_NEGATIVE_X;u=direction.z;v=-direction.y;}
    } else if(ay>=az) {
        major=ay;if(direction.y>=0){face=M3_CUBEMAP_POSITIVE_Y;u=direction.x;v=direction.z;}
        else{face=M3_CUBEMAP_NEGATIVE_Y;u=direction.x;v=-direction.z;}
    } else {
        major=az;if(direction.z>=0){face=M3_CUBEMAP_POSITIVE_Z;u=direction.x;v=-direction.y;}
        else{face=M3_CUBEMAP_NEGATIVE_Z;u=-direction.x;v=-direction.y;}
    }
    float rgba[4];
    sky_sample_face(s->faces[face],(u/major+1)*.5f,(v/major+1)*.5f,rgba);
    rgb[0]=rgba[0];rgb[1]=rgba[1];rgb[2]=rgba[2];return 1;
}
