#include <string.h>
#include "test.h"
#include "mini3/m3_skybox.h"
#include "../backends/software/m3_software.h"

#define W 32
static m3_mesh* test_triangle(void) {
    const m3_vec3 p[3]={{-1,-1,-2},{1,-1,-2},{0,1,-2}};
    const uint32_t ix[3]={0,1,2}; m3_mesh_desc d={0};
    d.positions=p;d.indices=ix;d.vertex_count=3;d.index_count=3;return m3_mesh_create(&d);
}
static m3_software* render(const m3_lighting* lights,const m3_skybox* sky,const m3_camera* camera,int geometry,m3_vec3 emission) {
    const m3_renderer_interface*r=m3_software_renderer_get_interface();m3_software*b=m3_software_create();
    if(!b||!r->set_viewport(b,0,0,W,W))return b;
    m3_frame f={0};f.view=camera?m3_camera_view(camera):m3_mat4_identity();
    f.proj=camera?m3_camera_projection(camera):m3_mat4_perspective(90,1,.1f,20);
    if(lights)f.lights=*lights;else m3_lighting_init(&f.lights);m3_frame_set_skybox(&f,sky);
    r->begin_frame(b,&f);
    if(geometry){m3_mesh*m=test_triangle();m3_material*mat=m3_material_create(M3_VEC3(.8f,.4f,.2f),M3_SHADING_FLAT);m3_material_set_emissive(mat,emission);
        m3_draw_item d={m,mat,m3_mat4_identity()};void*g=r->create_geometry(b,m);void*s=r->create_shader(b,M3_SHADING_FLAT);
        r->submit(b,&f,&d,g,s);r->destroy_shader(b,s);r->destroy_geometry(b,g);m3_material_destroy(mat);m3_mesh_destroy(m);}
    r->end_frame(b,&f);return b;
}
static void pixel(m3_software*b,float c[3]){CHECK(m3_software_get_pixel(b,W/2,W/2,c));}

TEST(ambient_and_directional_lighting) {
 m3_lighting l;m3_lighting_init(&l);m3_lighting_set_ambient(&l,M3_VEC3(.5f,.5f,.5f));
 m3_software*b=render(&l,NULL,NULL,1,M3_VEC3(0,0,0));float c[3];pixel(b,c);CHECK_NEAR(c[0],.4f,.02f);CHECK_NEAR(c[1],.2f,.02f);CHECK_NEAR(c[2],.1f,.02f);m3_software_destroy(b);
 m3_lighting_init(&l);CHECK(m3_lighting_add_directional(&l,M3_VEC3(0,0,4),M3_VEC3(.5f,.5f,.5f))==0);
 b=render(&l,NULL,NULL,1,M3_VEC3(0,0,0));pixel(b,c);CHECK_NEAR(c[0],.4f,.02f);CHECK_NEAR(c[1],.2f,.02f);CHECK_NEAR(c[2],.1f,.02f);m3_software_destroy(b);
 m3_lighting_init(&l);b=render(&l,NULL,NULL,1,M3_VEC3(.2f,.3f,.4f));pixel(b,c);
 CHECK_NEAR(c[0],.2f,.02f);CHECK_NEAR(c[1],.3f,.02f);CHECK_NEAR(c[2],.4f,.02f);m3_software_destroy(b);
}
TEST(point_attenuation_and_multiple_lights) {
 m3_lighting a,b;m3_lighting_init(&a);m3_lighting_init(&b);
 CHECK(m3_lighting_add_point(&a,M3_VEC3(0,0,0),M3_VEC3(1,1,1),1,0,0)==0);
 CHECK(m3_lighting_add_point(&b,M3_VEC3(0,0,0),M3_VEC3(1,1,1),1,1,0)==0);
 m3_software*ba=render(&a,NULL,NULL,1,M3_VEC3(0,0,0)),*bb=render(&b,NULL,NULL,1,M3_VEC3(0,0,0));float x[3],y[3];pixel(ba,x);pixel(bb,y);
 CHECK(y[0]<x[0]);CHECK_NEAR(y[0],x[0]/3.0f,.025f);m3_software_destroy(ba);m3_software_destroy(bb);
 CHECK(m3_lighting_add_directional(&a,M3_VEC3(0,0,1),M3_VEC3(.25f,.25f,.25f))==0);
 ba=render(&a,NULL,NULL,1,M3_VEC3(0,0,0));pixel(ba,x);CHECK(x[0]>.95f);m3_software_destroy(ba);
 CHECK(m3_lighting_add_point(&a,M3_VEC3(0,0,0),M3_VEC3(1,1,1),0,0,0)==-1);
}
TEST(skybox_cubemap_orientation_and_rotation) {
 const uint8_t colors[6][3]={{255,0,0},{0,255,0},{0,0,255},{255,255,0},{255,0,255},{0,255,255}};
 m3_texture*t[6];const m3_texture*faces[6];
 for(int i=0;i<6;i++){m3_texture_desc d={colors[i],1,1,M3_TEXTURE_RGB8};t[i]=m3_texture_create(&d);faces[i]=t[i];}
 m3_skybox*s=m3_skybox_create_cubemap(faces);CHECK(s!=NULL);float c[3];CHECK(m3_skybox_sample(s,M3_VEC3(-1,0,0),c));CHECK(c[1]>.99f&&c[0]<.01f);
 m3_skybox_set_rotation(s,m3_quat_from_euler(0,M3_PI/2,0));CHECK(m3_skybox_sample(s,M3_VEC3(0,0,1),c));CHECK(c[1]>.99f&&c[0]<.01f);
 m3_skybox_set_rotation(s,M3_QUAT_IDENTITY);
 m3_camera*cam=m3_camera_create(90,1,.1f,20);m3_camera_set_rotation(cam,m3_quat_from_euler(0,M3_PI/2,0));
 m3_software*b=render(NULL,s,cam,0,M3_VEC3(0,0,0));pixel(b,c);CHECK(c[1]>.95f&&c[0]<.05f);m3_software_destroy(b);
 m3_camera_destroy(cam);m3_skybox_destroy(s);for(int i=0;i<6;i++)m3_texture_destroy(t[i]);
}
TEST(skybox_depth_geometry_fallback_and_gradient) {
 m3_skybox*sky=m3_skybox_create_solid(M3_VEC3(.1f,.7f,.2f));m3_software*b=render(NULL,sky,NULL,1,M3_VEC3(.9f,.1f,.1f));float c[3];pixel(b,c);
 CHECK(c[0]>.85f&&c[1]<.15f); /* geometry overlays sky; sky did not claim depth */
 CHECK(m3_software_get_pixel(b,1,1,c));CHECK_NEAR(c[0],.1f,.01f);CHECK_NEAR(c[1],.7f,.01f);m3_software_destroy(b);m3_skybox_destroy(sky);
 b=render(NULL,NULL,NULL,0,M3_VEC3(0,0,0));pixel(b,c);CHECK_NEAR(c[0],.03f,.001f);CHECK_NEAR(c[2],.04f,.001f);m3_software_destroy(b);
 sky=m3_skybox_create_gradient(M3_VEC3(0,0,0),M3_VEC3(1,1,1));CHECK(m3_skybox_sample(sky,M3_VEC3(0,1,0),c));CHECK_NEAR(c[0],1,.001f);
 CHECK(m3_skybox_sample(sky,M3_VEC3(0,-1,0),c));CHECK_NEAR(c[0],0,.001f);m3_skybox_destroy(sky);
}
TEST_MAIN(RUN(ambient_and_directional_lighting),RUN(point_attenuation_and_multiple_lights),
          RUN(skybox_cubemap_orientation_and_rotation),RUN(skybox_depth_geometry_fallback_and_gradient));
