#ifdef NDEBUG
#undef NDEBUG // Keep test assertions active in Release/warnings-as-errors builds.
#endif
#include "myx_input.h"
#include <cassert>
#include <cmath>
#include <memory>
#include <vector>
using namespace myx;

class CustomSource final : public InputMethod {
public:
    MethodKind kind() const noexcept override { return MethodKind::CUSTOM; }
    const char *type_id() const noexcept override { return "test.custom"; }
    const char *display_name() const noexcept override { return "Custom"; }
    bool configure(const MethodSettings &) override { return true; }
    void send() { auto call=call_scope(); InputEvent e; e.kind=InputKind::ACTION; e.phase=InputPhase::PRESSED; e.control="interact"; e.active=true; emit(e,"p"); }
};
int main() {
    InputSystem s(InputPolicy::OPEN); std::vector<InputEvent> seen;
    auto token=s.subscribe([&](const InputEvent&e,const InputContext&){seen.push_back(e);});
    auto custom=std::make_unique<CustomSource>(); auto *customPtr=custom.get();
    assert(s.register_method("custom",std::move(custom),true,false));
    assert(s.attach("custom","p")); customPtr->send();
    assert(seen.size()==1 && seen.back().kind==InputKind::ACTION && seen.back().control=="interact");
    assert(s.detach("custom","p")); assert(seen.back().phase==InputPhase::CANCELLED && !seen.back().active);
    assert(!s.detach("custom","p")); assert(s.remove_method("custom"));
    auto removable=std::make_unique<CustomSource>(); auto *removablePtr=removable.get();
    assert(s.register_method("remove-me",std::move(removable),true,false)); assert(s.attach("remove-me","p"));
    removablePtr->send(); assert(s.remove_method("remove-me"));
    assert(seen.back().phase==InputPhase::CANCELLED);

    InputSystem reentrant(InputPolicy::OPEN); std::vector<InputPhase> phases;
    assert(reentrant.register_method("source",std::make_unique<CustomSource>(),true,false));
    assert(reentrant.attach("source","p"));
    reentrant.subscribe([&](const InputEvent&e,const InputContext&){
        phases.push_back(e.phase);
        if(e.phase==InputPhase::PRESSED) assert(reentrant.remove_method("source"));
    });
    reentrant.subscribe([&](const InputEvent&e,const InputContext&){phases.push_back(e.phase);});
    InputEvent press; press.kind=InputKind::BUTTON; press.phase=InputPhase::PRESSED; press.active=true; press.control="confirm";
    assert(reentrant.emit("source","p",press));
    assert(phases.size()==3 && phases[0]==InputPhase::PRESSED && phases[1]==InputPhase::CANCELLED && phases[2]==InputPhase::CANCELLED);

    InputSystem pipeline; std::vector<int> order; int delivered=0;
    pipeline.register_method("src",std::make_unique<CustomSource>(),true,false); pipeline.attach("src","p");
    pipeline.add_interceptor(20,[&](InputEvent&e,const InputContext&){order.push_back(2);e.amount=.25f;return InputDisposition::PASS;});
    pipeline.add_interceptor(-1,[&](InputEvent&e,const InputContext&){order.push_back(1);e.device="filtered";return InputDisposition::PASS;});
    pipeline.subscribe([&](const InputEvent&e,const InputContext&){assert(e.amount==.25f&&e.device=="filtered");++delivered;});
    // Emit through the public system API, independent of a character controller.
    InputEvent e; e.kind=InputKind::TRIGGER; e.phase=InputPhase::VALUE; e.control="pressure"; e.scalar=.6f; e.amount=.6f;
    assert(pipeline.emit("src","p",e)); assert((order==std::vector<int>{1,2})&&delivered==1);
    pipeline.add_interceptor(0,[](InputEvent&,const InputContext&){return InputDisposition::CONSUME;});
    // InputSystem::emit reports that the attached source was accepted, not that
    // its event propagated beyond interceptors.
    assert(pipeline.emit("src","p",e)); assert(delivered==1);

    InputSystem joystickPipeline(InputPolicy::OPEN);
    auto transformedStick=std::make_unique<VirtualJoystick>(); auto *transformedStickPtr=transformedStick.get();
    assert(joystickPipeline.register_method("stick",std::move(transformedStick),true,true));
    assert(joystickPipeline.attach("stick","p"));
    int movementEvents=0; InputEvent finalMovement;
    joystickPipeline.add_interceptor(0,[](InputEvent &event,const InputContext &) {
        event.direction.x=-1.0f; event.amount=0.4f; return InputDisposition::PASS;
    });
    joystickPipeline.subscribe([&](const InputEvent &event,const InputContext &) { ++movementEvents; finalMovement=event; });
    assert(transformedStickPtr->set_legacy_move(0.7f,0.0f,"p"));
    assert(movementEvents==1 && finalMovement.direction.x==-1.0f && finalMovement.amount==0.4f);
    joystickPipeline.add_interceptor(1,[](InputEvent &,const InputContext &) { return InputDisposition::CONSUME; });
    assert(!transformedStickPtr->set_legacy_move(0.0f,0.8f,"p"));
    assert(movementEvents==1); // consumed input never reaches movement subscribers

    InputSystem grouped(InputPolicy::OPEN);
    assert(grouped.register_method("stick",std::make_unique<VirtualJoystick>(),true,true,"primary"));
    assert(grouped.register_method("pad",std::make_unique<DPad>(),true,true,"primary"));
    assert(grouped.attach("stick","p"));
    assert(grouped.method_selected("stick","p") && !grouped.method_selected("pad","p"));
    auto menu=grouped.menu_methods("p");
    assert(menu.size()==2 && menu[0].selection_group=="primary" && menu[1].selection_group=="primary");
    assert(grouped.player_select("pad","p",true));
    assert(!grouped.method_selected("stick","p") && grouped.method_selected("pad","p"));
    assert(grouped.available_count("p")==2); // available does not mean selected

    InputSystem policies(InputPolicy::OPEN);
    auto playerMethod=std::make_unique<CustomSource>();
    assert(policies.player_add("owned",std::move(playerMethod),"p"));
    assert(policies.available_count("p")==1 && policies.available_count("q")==0);
    assert(!policies.player_select("owned","q",false));
    assert(!policies.player_remove("owned","q"));
    assert(policies.player_remove("owned","p"));
    assert(policies.player_add("owned2",std::make_unique<CustomSource>(),"p"));
    policies.set_policy(InputPolicy::RESTRICTED);
    assert(!policies.method_available("owned2"));
    policies.register_method("allowed",std::make_unique<CustomSource>(),true,false);
    policies.register_method("blocked",std::make_unique<CustomSource>(),false,false);
    assert(!policies.player_configure("allowed","p",MethodSettings{}));
    assert(policies.player_select("allowed","p",true));
    assert(!policies.player_select("blocked","p",true));
    assert(policies.register_method("managed",std::make_unique<CustomSource>(),true,true));
    assert(policies.attach("managed","p"));
    assert(!policies.player_add("new",std::make_unique<CustomSource>(),"p"));
    policies.set_policy(InputPolicy::NONE);
    assert(policies.available_count("p")==0);
    InputEvent managedEvent; managedEvent.kind=InputKind::ACTION; managedEvent.control="managed";
    assert(!policies.emit("managed","p",managedEvent));
    assert(!policies.player_select("allowed","p",true));
    assert(!policies.player_configure("allowed","p",MethodSettings{}));
    assert(policies.menu_status("p")=="The developer has removed all input methods.");
    assert(policies.register_method("private-interaction",std::make_unique<CustomSource>(),true,false));
    assert(policies.attach("private-interaction","p"));
    InputEvent privateEvent; privateEvent.kind=InputKind::ACTION; privateEvent.control="inspect";
    assert(policies.emit("private-interaction","p",privateEvent));
    InputSystem empty; assert(empty.menu_status("p")=="The developer has removed all input methods.");
    empty.register_method("m",std::make_unique<CustomSource>(),true,false);
    assert(empty.menu_status("p")=="No input method selected.");
    assert(empty.attach("m","p")); assert(empty.menu_status("p")=="Input methods available and selected.");
    assert(empty.register_custom_type("example.payload"));
    InputEvent payload; payload.kind=InputKind::CUSTOM; payload.custom_type="example.payload"; payload.custom={1,2,3};
    assert(empty.emit("m","p",payload));
    payload.custom_type="unregistered"; assert(!empty.emit("m","p",payload));

    InputSystem builtins(InputPolicy::OPEN); std::vector<InputEvent> movement;
    builtins.register_method("stick",std::make_unique<VirtualJoystick>(),true,true); builtins.attach("stick","p");
    builtins.register_method("dpad",std::make_unique<DPad>(),true,true); builtins.attach("dpad","p");
    builtins.subscribe([&](const InputEvent&e,const InputContext&){movement.push_back(e);});
    // The source is retained before ownership transfers, as plugins normally do.
    auto stick2=std::make_unique<VirtualJoystick>(); auto *stickPtr=stick2.get();
    builtins.register_method("stick2",std::move(stick2),true,true); builtins.attach("stick2","p");
    stickPtr->set_displacement(.1f,.1f,"p"); assert(movement.back().amount>0&&movement.back().amount<1);
    assert(movement.back().kind==InputKind::DIRECTION_2D&&movement.back().phase==InputPhase::PRESSED);
    stickPtr->release("p"); assert(movement.back().phase==InputPhase::RELEASED&&!movement.back().active);
    stickPtr->set_displacement(.8f,0,"p"); assert(movement.back().phase==InputPhase::PRESSED);
    assert(builtins.detach("stick2","p")); assert(movement.back().phase==InputPhase::CANCELLED);
    assert(builtins.attach("stick2","p")); stickPtr->set_displacement(.8f,0,"p");
    assert(movement.back().phase==InputPhase::PRESSED);
    auto dpad2=std::make_unique<DPad>(); auto *dpadPtr=dpad2.get();
    builtins.register_method("dpad2",std::move(dpad2),true,true); builtins.attach("dpad2","p");
    dpadPtr->set_buttons(1|8,"p"); assert(movement.back().amount==1&&movement.back().phase==InputPhase::PRESSED);
    assert(std::fabs(std::sqrt(movement.back().direction.x*movement.back().direction.x+movement.back().direction.y*movement.back().direction.y)-1)<.001f);
    dpadPtr->set_buttons(1|8,"p"); assert(movement.back().phase==InputPhase::HELD);
    dpadPtr->set_buttons(0,"p"); assert(movement.back().phase==InputPhase::RELEASED);
    dpadPtr->set_buttons(1,"p");
    const size_t beforeDpadDetach=movement.size();
    assert(builtins.detach("dpad2","p"));
    bool dpadCancelled=false;
    for(size_t i=beforeDpadDetach;i<movement.size();++i)
        if(movement[i].kind==InputKind::DIRECTION_2D && movement[i].control=="move" && movement[i].phase==InputPhase::CANCELLED) dpadCancelled=true;
    assert(dpadCancelled);
    auto cfg=MethodSettings{}; cfg.numbers["deadzone"]=.2; cfg.numbers["sensitivity"]=1.2;
    assert(builtins.configure("stick2","p",cfg));
    assert(std::fabs(stickPtr->sensitivity()-1.2f)<0.0001f);
    assert(builtins.player_configure("stick2","p",cfg));
    cfg.numbers["deadzone"]=1.5; assert(!builtins.configure("stick2","p",cfg));
    CameraState camera; camera.valid=true; camera.position={1,2,3}; builtins.set_camera(camera); assert(builtins.context().ccam.valid&&builtins.context().ccam.position.y==2);

    // CANCELLED subscribers may recursively mutate methods. The cancellation
    // queue is removed from held state before callbacks, so every held control
    // is cancelled at most once and no map iterator survives user code.
    InputSystem nestedRemoval(InputPolicy::OPEN);
    assert(nestedRemoval.register_method("outer",std::make_unique<CustomSource>(),true,true));
    assert(nestedRemoval.register_method("inner",std::make_unique<CustomSource>(),true,true));
    assert(nestedRemoval.attach("outer","p") && nestedRemoval.attach("inner","p"));
    InputEvent held; held.kind=InputKind::BUTTON; held.phase=InputPhase::PRESSED; held.active=true; held.control="held";
    assert(nestedRemoval.emit("outer","p",held));
    assert(nestedRemoval.emit("inner","p",held));
    int outerCancelled=0, innerCancelled=0; bool nestedMutation=false;
    nestedRemoval.subscribe([&](const InputEvent &event,const InputContext &) {
        if(event.phase!=InputPhase::CANCELLED) return;
        if(event.method_id=="outer") {
            ++outerCancelled;
            if(!nestedMutation) {
                nestedMutation=true;
                assert(!nestedRemoval.attach("outer","p")); // detach is not resurrected mid-cancellation
                assert(nestedRemoval.remove_method("inner"));
                assert(nestedRemoval.remove_method("outer")); // nested self-removal is idempotent
            }
        } else if(event.method_id=="inner") {
            ++innerCancelled;
            assert(nestedRemoval.remove_method("inner")); // nested removal of the active teardown
        }
    });
    assert(nestedRemoval.detach("outer","p"));
    assert(outerCancelled==1 && innerCancelled==1);
    assert(!nestedRemoval.method_available("outer") && !nestedRemoval.method_available("inner"));

    // A source may be removed from a synchronous subscriber while one of its
    // own input methods is still on the stack; CallScope defers destruction
    // until the method returns.
    InputSystem sourceSelfRemoval(InputPolicy::OPEN);
    auto selfRemovingJoystick=std::make_unique<VirtualJoystick>();
    auto *selfRemovingJoystickPtr=selfRemovingJoystick.get();
    assert(sourceSelfRemoval.register_method("self-stick",std::move(selfRemovingJoystick),true,true));
    assert(sourceSelfRemoval.attach("self-stick","p"));
    sourceSelfRemoval.subscribe([&](const InputEvent &event,const InputContext &) {
        if(event.phase==InputPhase::PRESSED) assert(sourceSelfRemoval.remove_method("self-stick"));
    });
    assert(selfRemovingJoystickPtr->set_legacy_move(0.5f,0.0f,"p"));
    assert(!sourceSelfRemoval.method_available("self-stick"));

    InputSystem policyMutation(InputPolicy::OPEN);
    assert(policyMutation.register_method("policy-trigger",std::make_unique<CustomSource>(),true,true));
    assert(policyMutation.register_method("policy-peer",std::make_unique<CustomSource>(),true,true));
    assert(policyMutation.attach("policy-trigger","p") && policyMutation.attach("policy-peer","p"));
    assert(policyMutation.emit("policy-trigger","p",held));
    assert(policyMutation.emit("policy-peer","p",held));
    int policyTriggerCancelled=0, policyPeerCancelled=0;
    policyMutation.subscribe([&](const InputEvent &event,const InputContext &) {
        if(event.phase!=InputPhase::CANCELLED) return;
        if(event.method_id=="policy-trigger") {
            ++policyTriggerCancelled;
            policyMutation.set_policy(InputPolicy::NONE);
        } else if(event.method_id=="policy-peer") ++policyPeerCancelled;
    });
    assert(policyMutation.detach("policy-trigger","p"));
    assert(policyMutation.policy()==InputPolicy::NONE);
    assert(!policyMutation.method_selected("policy-trigger","p") && !policyMutation.method_selected("policy-peer","p"));
    assert(policyTriggerCancelled==1 && policyPeerCancelled==1);

    s.unsubscribe(token);
    return 0;
}
