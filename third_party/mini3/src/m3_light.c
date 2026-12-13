#include "mini3/m3_light.h"
#include <math.h>

void m3_lighting_init(m3_lighting* l) {
    if (!l) return;
    l->directional_count = 0; l->point_count = 0; l->ambient = M3_VEC3(0,0,0);
    for (size_t i=0;i<M3_MAX_DIRECTIONAL_LIGHTS;i++) {
        l->directional[i].direction=M3_VEC3(0,1,0); l->directional[i].color=M3_VEC3(0,0,0);
    }
    for (size_t i=0;i<M3_MAX_POINT_LIGHTS;i++) {
        l->point[i].position=M3_VEC3(0,0,0); l->point[i].color=M3_VEC3(0,0,0);
        l->point[i].constant_attenuation=1; l->point[i].linear_attenuation=0; l->point[i].quadratic_attenuation=0;
    }
}
void m3_lighting_set_ambient(m3_lighting* l,m3_vec3 c) { if(l) l->ambient=c; }
int m3_lighting_add_directional(m3_lighting* l,m3_vec3 dir,m3_vec3 color) {
    if(!l || l->directional_count>=M3_MAX_DIRECTIONAL_LIGHTS) return -1;
    m3_vec3 n; if(!m3_vec3_normalize(dir,&n)) return -1;
    l->directional[l->directional_count++]=(m3_directional_light){n,color}; return 0;
}
int m3_lighting_add_point(m3_lighting* l,m3_vec3 p,m3_vec3 c,float a,float b,float d) {
    if(!l || l->point_count>=M3_MAX_POINT_LIGHTS || !isfinite(a)||!isfinite(b)||!isfinite(d)||
       a<0 || b<0 || d<0 || !(a>0 || b>0 || d>0)) return -1;
    l->point[l->point_count++]=(m3_point_light){p,c,a,b,d}; return 0;
}
