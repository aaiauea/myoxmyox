#include "mini3/m3_math.h"
#include "mini3/m3_mesh.h"
#include "mini3/m3_material.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_lighting.h"
#include "software/m3_software.h"

int main(int argc, char** argv) {
    const m3_vec3 positions[] = {{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    const float uvs[] = {0,0, 1,0, 1,1, 0,1};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    m3_mesh_desc mesh_desc = {.positions=positions, .indices=indices,
        .vertex_count=4, .index_count=6, .uvs=uvs};
    const uint8_t pixels[] = {
        255,255,255,255, 30,90,220,255,
        30,90,220,255, 255,255,255,255
    };
    m3_texture_desc texture_desc = {pixels,2,2,M3_TEXTURE_RGBA8};
    m3_mesh* mesh = m3_mesh_create_with_uvs(&mesh_desc);
    m3_texture* texture = m3_texture_create(&texture_desc);
    m3_material* material = m3_material_create(M3_VEC3(1,0.8f,0.6f),M3_SHADING_FLAT);
    m3_camera* camera = m3_camera_create(60,1,0.1f,100);
    m3_scene* scene = m3_scene_create();
    m3_software* backend = m3_software_create();
    const m3_renderer_interface* renderer = &m3_software_renderer;
    m3_frame frame = {0};
    void* geometry = NULL;
    void* shader = NULL;
    int result = 1;
    if (!mesh || !texture || !material || !camera || !scene || !backend) goto cleanup;
    m3_texture_set_filter(texture,M3_TEXTURE_FILTER_NEAREST);
    m3_texture_set_wrap(texture,M3_TEXTURE_WRAP_CLAMP);
    m3_material_set_texture(material,texture); /* no ownership transfer */
    m3_node* node = m3_scene_add_node(scene,"textured quad");
    if (!node) goto cleanup;
    m3_node_set_drawable(node,mesh,material);
    m3_camera_look_at(camera,M3_VEC3(0,0,3),M3_VEC3(0,0,0),M3_VEC3(0,1,0));
    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights,M3_VEC3(1,1,1));
    if (!m3_frame_build(&frame,scene,camera,&lights) ||
        !renderer->set_viewport(backend,0,0,256,256)) goto cleanup;
    geometry = renderer->create_geometry(backend,mesh);
    shader = renderer->create_shader(backend,M3_SHADING_FLAT);
    if (!geometry || !shader) goto cleanup;
    renderer->begin_frame(backend,&frame);
    for (size_t i=0; i<frame.draw_count; i++)
        renderer->submit(backend,&frame,&frame.draws[i],geometry,shader);
    renderer->end_frame(backend,&frame);
    const char* output = argc>1 ? argv[1] : "texture.ppm";
    if (!m3_software_write_ppm(backend,output)) goto cleanup;
    printf("Wrote %s\n",output);
    result = 0;
cleanup:
    renderer->destroy_shader(backend,shader);
    renderer->destroy_geometry(backend,geometry);
    m3_frame_free(&frame);
    m3_software_destroy(backend);
    m3_scene_destroy(scene);
    m3_camera_destroy(camera);
    m3_material_destroy(material); /* does NOT free texture */
    m3_texture_destroy(texture);
    m3_mesh_destroy(mesh);
    if (result) fprintf(stderr,"Textured example failed\n");
    return result;
}
