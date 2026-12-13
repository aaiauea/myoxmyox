#ifdef NDEBUG
#undef NDEBUG // Keep test assertions active in Release/warnings-as-errors builds.
#endif
#include "myx_runtime.h"
#include <cassert>
#include <cstdint>
#include <cmath>
#include <vector>
static int g_input_events=0;
static bool g_context_camera=false;
static void input_seen(const myx_input_event *event,const myx_input_context *context,void *) {
    assert(event && event->struct_size==sizeof(myx_input_event));
    assert(event->method_id && event->control);
    if(event->phase==MYX_INPUT_CANCELLED) assert(event->amount==0 && !event->active);
    else assert(event->amount==0.5f);
    if(event->kind==MYX_INPUT_CUSTOM) assert(event->custom_type && event->custom_size==3 && event->custom_data[0]==7);
    ++g_input_events; g_context_camera=context->camera_valid && context->camera_position[2]==3.0f;
}
static int input_filter(myx_input_event *event,const myx_input_context *,void *) {
    event->amount=0.5f;
    return MYX_INPUT_PASS;
}
int main() {
    myx_runtime *rt=myx_runtime_create("/tmp/myx-feature-saves","/tmp/myx-feature-chars");
    assert(rt);
    const myx_game_api *api=myx_runtime_api(rt); assert(api && api->struct_size>=sizeof(myx_game_api));
    assert(api->input_get_policy()==MYX_INPUT_POLICY_RESTRICTED);
    assert(api->input_register_custom_type("example.payload")==1);
    assert(api->input_register_custom_type("example.payload")==0);
    myx_world *world=api->world_create(); assert(world);
    api->camera_look_at(0,0,3,0,0,0,0,1,0);

    // The public C method API can publish typed events without a controller.
    uint64_t subscription=api->input_subscribe(input_seen,nullptr);
    uint64_t interceptor=api->input_intercept(0,input_filter,nullptr);
    assert(subscription && interceptor);
    myx_runtime_set_move(rt,0.5f,-0.25f);
    assert(g_input_events==1 && g_context_camera);
    assert(api->input_method_register("test.c_source","C custom source",1,0)==1);
    assert(api->input_method_attach("test.c_source","default")==1);
    uint8_t payload[]={7,8,9}; myx_input_event custom{}; custom.struct_size=sizeof(custom);
    custom.kind=MYX_INPUT_CUSTOM; custom.phase=MYX_INPUT_VALUE; custom.amount=.2f; custom.active=1;
    custom.control="custom-action"; custom.custom_type="example.payload"; custom.custom_data=payload; custom.custom_size=sizeof(payload);
    assert(api->input_method_emit("test.c_source","default",&custom)==1);
    assert(g_input_events==2);
    assert(api->input_method_remove("test.c_source")==1);
    assert(g_input_events==3);
    api->input_unsubscribe(subscription); api->input_unsubscribe(interceptor);

    // Exercise updated point lighting, emissive material and skybox through the
    // actual Myoxmyox Game API -> frame -> renderer -> software framebuffer.
    myx_skybox sky=api->skybox_create_solid(0.1f,0.7f,0.2f); assert(sky);
    api->world_set_skybox(world,sky);
    myx_node node=api->world_add_node(world,"feature-cube"); assert(node);
    myx_mesh cube=api->mesh_cube(0.8f); assert(cube);
    myx_material lit=api->material_create(0.3f,0.3f,0.3f,1); assert(lit);
    api->node_set_mesh(node,cube); api->node_set_material(node,lit);
    assert(api->present()>=0);
    const int w=myx_runtime_width(rt),h=myx_runtime_height(rt); assert(w>0&&h>0);
    std::vector<uint8_t> base((size_t)w*h*4),with_point((size_t)w*h*4);
    assert(myx_runtime_read_pixels(rt,base.data(),w,h)==0);
    const size_t center=((size_t)(h/2)*w+(w/2))*4;
    assert(api->lighting_add_point(world,0,0,3,2,0,0,1,0,0)==0);
    assert(api->present()>=0);
    assert(myx_runtime_read_pixels(rt,with_point.data(),w,h)==0);
    assert(with_point[center]>base[center]);

    myx_material emitter=api->material_create(0,0,0,1); assert(emitter);
    api->material_set_emissive(emitter,0.2f,0.3f,0.4f);
    api->node_set_material(node,emitter);
    assert(api->present()>=0);
    std::vector<uint8_t> final((size_t)w*h*4);
    assert(myx_runtime_read_pixels(rt,final.data(),w,h)==0);
    assert(std::abs((int)final[center]-51)<=2);
    assert(std::abs((int)final[center+1]-76)<=2);
    assert(std::abs((int)final[center+2]-102)<=2);
    const size_t corner=4; // skybox behind geometry
    assert(final[corner+1]>150 && final[corner+0]<60 && final[corner+2]<80);

    api->skybox_destroy(sky);
    api->input_set_policy(MYX_INPUT_POLICY_NONE);
    assert(api->input_get_policy()==MYX_INPUT_POLICY_NONE);
    assert(myx_runtime_input_system(rt)->menu_status("default")=="The developer has removed all input methods.");
    myx_runtime_destroy(rt);
    return 0;
}
