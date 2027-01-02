#include "test.h"
#include "mini3/m3_renderer.h"
#include "software/m3_software.h"

static m3_software* render(const m3_mesh* mesh, const m3_material* mat,
                           m3_mat4 view, m3_mat4 proj) {
    const m3_renderer_interface* r = &m3_software_renderer;
    m3_software* b=m3_software_create();
    CHECK(r->set_viewport(b,0,0,64,64));
    void* g=r->create_geometry(b,mesh);
    void* s=r->create_shader(b,m3_material_shading(mat));
    CHECK(g != NULL); CHECK(s != NULL);
    m3_frame f={0}; f.view=view; f.proj=proj;
    m3_lighting_init(&f.lights);
    m3_lighting_set_ambient(&f.lights,M3_VEC3(0.25f,0.25f,0.25f));
    m3_lighting_add_directional(&f.lights,M3_VEC3(0,0,1),M3_VEC3(0.25f,0.25f,0.25f));
    m3_draw_item d={mesh,mat,m3_mat4_identity()};
    r->begin_frame(b,&f); r->submit(b,&f,&d,g,s); r->end_frame(b,&f);
    r->destroy_geometry(b,g); r->destroy_shader(b,s);
    return b;
}
static m3_mesh* triangle(int uv, int perspective) {
    m3_vec3 p[]={{-0.8f,-0.8f,-1},{0.8f,-0.8f,-1},{-0.8f,0.8f,-1}};
    if (perspective) p[1]=M3_VEC3(3.2f,-3.2f,-4);
    float colors[]={0.5f,0.5f,0.5f, 0.5f,0.5f,0.5f, 0.5f,0.5f,0.5f};
    float uvs[]={0,0, 1,0, 0,1}; uint32_t idx[]={0,1,2};
    return m3_mesh_create_with_uvs(&(m3_mesh_desc){.positions=p,.colors=colors,.indices=idx,
        .vertex_count=3,.index_count=3,.uvs=uv ? uvs : NULL});
}
TEST(modulation_and_fallbacks) {
    uint8_t pixel[]={128,64,255,0}; /* alpha intentionally ignored by opaque rasterizer */
    m3_texture* t=m3_texture_create(&(m3_texture_desc){pixel,1,1,M3_TEXTURE_RGBA8});
    for (int mode=0; mode<2; mode++) for (int uv=0; uv<2; uv++) for (int tex=0; tex<2; tex++) {
        m3_mesh* mesh=triangle(uv,0);
        m3_material* mat=m3_material_create(M3_VEC3(0.8f,0.6f,0.4f),(m3_shading_mode)mode);
        if (tex) m3_material_set_texture(mat,t);
        m3_software* b=render(mesh,mat,m3_mat4_identity(),m3_mat4_identity());
        float rgb[3]; CHECK(m3_software_get_pixel(b,20,40,rgb));
        const float diffuse[]={0.8f,0.6f,0.4f};
        for (int c=0;c<3;c++) {
            float expected=diffuse[c]*0.5f; /* ambient + directional */
            if (mode==M3_SHADING_GOURAUD || (uv && tex)) expected*=0.5f;
            if (uv && tex) expected*=pixel[c]/255.0f;
            CHECK_NEAR(rgb[c],expected,1e-6f);
        }
        m3_software_destroy(b); m3_material_destroy(mat); m3_mesh_destroy(mesh);
    }
    m3_texture_destroy(t);
}
TEST(perspective_uvs) {
    const uint8_t pixels[]={255,0,0,255, 0,255,0,255};
    m3_texture* t=m3_texture_create(&(m3_texture_desc){pixels,2,1,M3_TEXTURE_RGBA8});
    m3_texture_set_wrap(t,M3_TEXTURE_WRAP_CLAMP);
    m3_mesh* mesh=triangle(1,1);
    m3_material* mat=m3_material_create(M3_VEC3(1,1,1),M3_SHADING_GOURAUD);
    m3_material_set_texture(mat,t);
    for (int f=0;f<2;f++) {
        m3_texture_set_filter(t,(m3_texture_filter)f);
        m3_software* b=render(mesh,mat,m3_mat4_identity(),m3_mat4_perspective(90,1,0.1f,10));
        /* Known projected triangle corners (6.4,57.6),(57.6,57.6),(6.4,6.4).
         * Independent analytic expected UV: l1/4 / (l0+l1/4+l2). */
        for (int y=12;y<56;y+=4) for (int x=8;x<56;x+=4) {
            float l1=(x+0.5f-6.4f)/51.2f, l2=(57.6f-y-0.5f)/51.2f;
            if (l1+l2>=0.98f) continue;
            float u=(l1/4)/(1-l1+l1/4);
            float green=f ? fmaxf(0,fminf(1,u*2-0.5f)) : (u>=0.5f ? 1 : 0);
            float rgb[3]; m3_software_get_pixel(b,x,y,rgb);
            /* Perspective changes face tilt; Gouraud fallback normal gives light
             * dot = 1/sqrt(1+0.75^2), so intensity = .25 + .25*.8 = .45. */
            float intensity=0.25f+0.25f*(6.4f/sqrtf(6.4f*6.4f+4.8f*4.8f));
            CHECK_NEAR(rgb[0],(1-green)*0.5f*intensity,2e-5f);
            CHECK_NEAR(rgb[1],green*0.5f*intensity,2e-5f);
        }
        float rgb[3]; m3_software_get_pixel(b,38,48,rgb);
        CHECK(rgb[0] > rgb[1]); /* affine U would sample green here */
        m3_software_destroy(b);
    }
    m3_material_destroy(mat); m3_mesh_destroy(mesh); m3_texture_destroy(t);
}
TEST(textured_plane) {
    const uint8_t pixels[]={255,0,0, 0,255,0, 0,0,255, 255,255,255};
    m3_texture* t=m3_texture_create(&(m3_texture_desc){pixels,2,2,M3_TEXTURE_RGB8});
    m3_mesh* mesh=m3_mesh_plane(2,2);
    m3_material* mat=m3_material_create(M3_VEC3(1,1,1),M3_SHADING_FLAT);
    m3_material_set_texture(mat,t);
    /* Rotate the view only: lighting stays in world space, normal remains +Y. */
    m3_mat4 view=m3_mat4_identity(); view.m[5]=0; view.m[6]=1; view.m[9]=-1; view.m[10]=0;
    m3_software* b=render(mesh,mat,view,m3_mat4_identity());
    for (int y=0;y<2;y++) for (int x=0;x<2;x++) {
        float rgb[3]; m3_software_get_pixel(b,x*32+16,y*32+16,rgb);
        for (int c=0;c<3;c++) CHECK_NEAR(rgb[c],pixels[(y*2+x)*3+c]/255.0f*0.25f,1e-6f);
    }
    m3_software_destroy(b); m3_material_destroy(mat); m3_mesh_destroy(mesh); m3_texture_destroy(t);
}
TEST(depth_and_live_sampler_state) {
    const uint8_t pixels[]={255,0,0, 0,255,0};
    m3_texture* t=m3_texture_create(&(m3_texture_desc){pixels,2,1,M3_TEXTURE_RGB8});
    m3_material* front=m3_material_create(M3_VEC3(1,1,1),M3_SHADING_FLAT);
    m3_material* back=m3_material_create(M3_VEC3(0,0,1),M3_SHADING_FLAT);
    m3_material_set_texture(front,t);
    m3_vec3 p[]={{-1,-1,0},{3,-1,0},{-1,3,0}};
    float uv[]={1.25f,0.25f, 1.25f,0.25f, 1.25f,0.25f};
    uint32_t idx[]={0,1,2};
    m3_mesh* mesh=m3_mesh_create_with_uvs(&(m3_mesh_desc){.positions=p,.uvs=uv,.indices=idx,.vertex_count=3,.index_count=3});
    const m3_renderer_interface* r=&m3_software_renderer;
    m3_software* b=m3_software_create(); CHECK(r->set_viewport(b,0,0,64,64));
    void* g=r->create_geometry(b,mesh); void* shader=r->create_shader(b,M3_SHADING_FLAT);
    CHECK(g != NULL); CHECK(shader != NULL);
    m3_frame f={0}; f.view=m3_mat4_identity(); f.proj=m3_mat4_identity();
    m3_lighting_init(&f.lights); m3_lighting_set_ambient(&f.lights,M3_VEC3(1,1,1));
    m3_draw_item near_draw={mesh,front,m3_mat4_translation(M3_VEC3(0,0,-0.5f))};
    m3_draw_item far_draw={mesh,back,m3_mat4_translation(M3_VEC3(0,0,0.5f))};
    for (int wrap=0;wrap<2;wrap++) for (int order=0;order<2;order++) {
        /* Changed sampler state must be visible without recreating geometry. */
        m3_texture_set_wrap(t,(m3_texture_wrap)wrap);
        r->begin_frame(b,&f);
        r->submit(b,&f,order ? &near_draw : &far_draw,g,shader);
        r->submit(b,&f,order ? &far_draw : &near_draw,g,shader);
        r->end_frame(b,&f);
        float rgb[3]; m3_software_get_pixel(b,32,32,rgb);
        CHECK_NEAR(rgb[0],wrap ? 0 : 1,1e-6f);
        CHECK_NEAR(rgb[1],wrap ? 1 : 0,1e-6f);
        CHECK_NEAR(rgb[2],0,1e-6f);
    }
    r->destroy_shader(b,shader); r->destroy_geometry(b,g); m3_software_destroy(b);
    m3_mesh_destroy(mesh); m3_material_destroy(front); m3_material_destroy(back); m3_texture_destroy(t);
}
TEST_MAIN(RUN(modulation_and_fallbacks),RUN(perspective_uvs),RUN(textured_plane),RUN(depth_and_live_sampler_state));
