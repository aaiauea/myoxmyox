/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_input.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace myx {
namespace {
float clamp(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }
std::tuple<std::string,std::string,std::string,int> state_key(const InputEvent &e) {
    return {e.player_id,e.method_id,e.control,(int)e.kind};
}
}

InputMethod::CallScope::CallScope(InputMethod *method):method_(method) {
    if(!method_ || !method_->owner_ || method_->registered_id_.empty()) return;
    owner_=method_->owner_;
    id_=method_->registered_id_;
    active_=owner_->begin_method_call(id_,method_);
}
InputMethod::CallScope::CallScope(CallScope &&other) noexcept
    :method_(other.method_),owner_(other.owner_),id_(std::move(other.id_)),active_(other.active_) {
    other.method_=nullptr; other.owner_=nullptr; other.active_=false;
}
InputMethod::CallScope::~CallScope() {
    if(active_ && method_) method_->end_call(owner_,id_);
}
void InputMethod::end_call(InputSystem *owner,const std::string &id) {
    if(owner) owner->end_method_call(id,this);
}
bool InputMethod::emit(InputEvent event, const std::string &player) {
    return owner_ && !registered_id_.empty() && owner_->emit_processed(registered_id_, player, std::move(event));
}

bool VirtualJoystick::configure(const MethodSettings &s) {
    auto call=call_scope();
    float dead = deadzone_, sensitivity = sensitivity_;
    if (auto i=s.numbers.find("deadzone"); i!=s.numbers.end()) dead=(float)i->second;
    if (auto i=s.numbers.find("sensitivity"); i!=s.numbers.end()) sensitivity=(float)i->second;
    if (!std::isfinite(dead) || !std::isfinite(sensitivity) || dead < 0 || dead >= 1 || sensitivity <= 0 || sensitivity > 4) return false;
    deadzone_=dead; sensitivity_=sensitivity; return true;
}
bool VirtualJoystick::set_displacement(float x, float y, const std::string &player, const char *control) {
    auto call=call_scope();
    if (!std::isfinite(x) || !std::isfinite(y)) return release(player, control);
    x=clamp(x,-1,1); y=clamp(y,-1,1);
    float magnitude=std::sqrt(x*x+y*y);
    if (magnitude > 1) { x/=magnitude; y/=magnitude; magnitude=1; }
    float adjusted=0;
    if (magnitude > deadzone_) adjusted=clamp((magnitude-deadzone_)/(1-deadzone_)*sensitivity_,0,1);
    const std::string key=control ? control : "move";
    const std::pair<std::string,std::string> state{player,key};
    InputEvent e; e.kind=InputKind::DIRECTION_2D; e.phase=adjusted==0 ? (active_[state]?InputPhase::RELEASED:InputPhase::VALUE) : (active_[state]?InputPhase::HELD:InputPhase::PRESSED);
    e.control=key; e.active=adjusted>0; e.amount=adjusted;
    if (adjusted>0 && magnitude>0) { e.direction.x=x/magnitude; e.direction.y=y/magnitude; }
    const bool propagated=emit(std::move(e), player);
    active_[state]=adjusted>0;
    return propagated;
}
void VirtualJoystick::on_detached(const std::string &player) {
    for(auto it=active_.begin();it!=active_.end();) if(it->first.first==player) it=active_.erase(it); else ++it;
}
bool VirtualJoystick::set_legacy_move(float strafe, float forward, const std::string &player) {
    auto call=call_scope();
    if (!std::isfinite(strafe) || !std::isfinite(forward)) return release(player, "move");
    strafe=clamp(strafe,-1,1); forward=clamp(forward,-1,1);
    const bool active=strafe!=0 || forward!=0;
    const std::pair<std::string,std::string> state{player,"move"};
    InputEvent event; event.kind=InputKind::DIRECTION_2D;
    event.phase=!active ? (active_[state]?InputPhase::RELEASED:InputPhase::VALUE) : (active_[state]?InputPhase::HELD:InputPhase::PRESSED);
    event.control="move"; event.active=active; event.amount=active?1.0f:0.0f;
    event.direction={strafe,forward,0};
    const bool propagated=emit(std::move(event),player);
    active_[state]=active;
    return propagated;
}
bool VirtualJoystick::release(const std::string &player, const char *control) {
    auto call=call_scope();
    const std::string key=control ? control : "move";
    const std::pair<std::string,std::string> state{player,key};
    InputEvent e; e.kind=InputKind::DIRECTION_2D; e.control=key;
    e.phase=active_[state]?InputPhase::RELEASED:InputPhase::VALUE; e.active=false; e.amount=0;
    const bool propagated=emit(std::move(e), player); active_[state]=false;
    return propagated;
}

bool DPad::configure(const MethodSettings &s) { (void)s; return true; }
void DPad::on_detached(const std::string &player) { previous_.erase(player); }
bool DPad::set_buttons(uint8_t mask, const std::string &player, const char *control) {
    auto call=call_scope();
    mask &= 0x0f;
    uint8_t previous=previous_[player];
    // Send button/action edges independently so game logic can bind individual keys.
    static const uint8_t bits[4]={1,2,4,8};
    static const char *names[4]={"up","down","left","right"};
    bool propagated=true;
    for (int i=0;i<4;i++) {
        bool now=(mask&bits[i])!=0, was=(previous&bits[i])!=0;
        if (now || was) {
            InputEvent b; b.kind=InputKind::BUTTON; b.control=names[i]; b.active=now;
            b.phase=now?(was?InputPhase::HELD:InputPhase::PRESSED):InputPhase::RELEASED;
            b.amount=now?1.0f:0.0f; propagated=emit(std::move(b), player)&&propagated;
        }
    }
    float x=((mask&8)?1.0f:0.0f)-((mask&4)?1.0f:0.0f);
    float y=((mask&1)?1.0f:0.0f)-((mask&2)?1.0f:0.0f);
    float len=std::sqrt(x*x+y*y); if(len>0){x/=len;y/=len;}
    const int previous_x=((previous&8)?1:0)-((previous&4)?1:0);
    const int previous_y=((previous&1)?1:0)-((previous&2)?1:0);
    const bool now=len>0, was=previous_x!=0||previous_y!=0;
    InputEvent e; e.kind=InputKind::DIRECTION_2D; e.phase=now?(was?InputPhase::HELD:InputPhase::PRESSED):(was?InputPhase::RELEASED:InputPhase::VALUE);
    e.control=control?control:"move"; e.active=now; e.amount=now?1.0f:0.0f; e.direction={x,y,0}; propagated=emit(std::move(e), player)&&propagated;
    previous_[player]=mask;
    return propagated;
}

InputSystem::InputSystem(InputPolicy p):policy_(p){}
InputSystem::~InputSystem() {
    for(auto &pair:methods_) { pair.second.method->owner_=nullptr; pair.second.method->registered_id_.clear(); }
}
bool InputSystem::begin_method_call(const std::string &id,InputMethod *method) {
    auto i=methods_.find(id);
    if(i==methods_.end()||i->second.method.get()!=method||i->second.removing) return false;
    ++i->second.active_calls;
    return true;
}
void InputSystem::end_method_call(const std::string &id,InputMethod *method) {
    bool erase=false, remove=false;
    {
        auto i=methods_.find(id);
        if(i==methods_.end()||i->second.method.get()!=method) return;
        if(i->second.active_calls) --i->second.active_calls;
        erase=i->second.removing && i->second.active_calls==0 && i->second.lifecycle_callback_depth==0;
        remove=i->second.pending_remove && i->second.active_calls==0 && i->second.lifecycle_callback_depth==0 && !i->second.removing;
    }
    if(remove) remove_method(id);
    else if(erase) {
        auto i=methods_.find(id);
        if(i!=methods_.end()&&i->second.method.get()==method&&i->second.active_calls==0&&i->second.removing)
            methods_.erase(i);
    }
}
bool InputSystem::allowed_for_player(const Entry &e) const {
    if(e.removing || policy_==InputPolicy::NONE) return false;
    return policy_==InputPolicy::OPEN || (e.developer_allowed && !e.player_created);
}
void InputSystem::set_policy(InputPolicy p) {
    if(policy_==p) return;
    policy_=p;
    const uint64_t epoch=++policy_epoch_;
    std::vector<std::string> ids;
    ids.reserve(methods_.size());
    for(const auto &entry:methods_) ids.push_back(entry.first);
    if(p==InputPolicy::RESTRICTED) {
        for(const auto &id:ids) {
            if(policy_epoch_!=epoch) return;
            bool player_created=false;
            {
                const auto method=methods_.find(id);
                player_created=method!=methods_.end() && method->second.player_created;
            }
            if(player_created) remove_method(id);
        }
    } else if(p==InputPolicy::NONE) {
        for(const auto &id:ids) {
            if(policy_epoch_!=epoch) return;
            std::vector<std::string> players;
            {
                const auto method=methods_.find(id);
                if(method==methods_.end() || method->second.removing || !method->second.player_configurable) continue;
                for(const auto &attached:method->second.attached) players.push_back(attached.first);
            }
            for(const auto &player:players) {
                if(policy_epoch_!=epoch) return;
                detach(id,player);
            }
        }
    }
}
bool InputSystem::register_custom_type(const std::string &id) {
    if(id.empty()) return false;
    return custom_types_.insert(id).second;
}
bool InputSystem::has_custom_type(const std::string &id) const { return custom_types_.count(id)!=0; }
bool InputSystem::register_method(const std::string &id,std::unique_ptr<InputMethod> m,bool allowed,bool player_configurable,const std::string &selection_group) {
    if(id.empty()||!m||methods_.count(id)) return false;
    m->owner_=this; m->registered_id_=id;
    Entry e; e.method=std::move(m); e.developer_allowed=allowed; e.player_configurable=player_configurable; e.selection_group=selection_group;
    methods_.emplace(id,std::move(e)); return true;
}
bool InputSystem::attach(const std::string &id,const std::string &player) {
    std::string selection_group;
    {
        auto i=methods_.find(id);
        if(i==methods_.end()||player.empty()||i->second.removing||i->second.pending_detached.count(player)) return false;
        if(policy_==InputPolicy::NONE && i->second.player_configurable) return false;
        selection_group=i->second.selection_group;
    }
    if(!selection_group.empty()) {
        std::vector<std::string> conflicts;
        auto selection=selected_.find(player);
        if(selection!=selected_.end()) for(const auto &selected:selection->second) {
            auto other=methods_.find(selected.first);
            if(selected.second && selected.first!=id && other!=methods_.end() && other->second.selection_group==selection_group) conflicts.push_back(selected.first);
        }
        for(const auto &conflict:conflicts) detach(conflict,player);
    }
    bool fresh=false;
    InputMethod *method=nullptr;
    {
        auto i=methods_.find(id);
        if(i==methods_.end()||i->second.removing||i->second.pending_detached.count(player)) return false;
        if(policy_==InputPolicy::NONE && i->second.player_configurable) return false;
        fresh=i->second.attached.emplace(player,true).second;
        selected_[player][id]=true;
        if(fresh) {
            ++i->second.lifecycle_callback_depth;
            method=i->second.method.get();
        }
    }
    if(fresh) {
        method->on_attached(player); // callback depth defers deletion of this object
        bool remove=false;
        {
            auto i=methods_.find(id);
            if(i==methods_.end()) return true;
            if(i->second.lifecycle_callback_depth) --i->second.lifecycle_callback_depth;
            remove=i->second.pending_remove && i->second.lifecycle_callback_depth==0 && !i->second.removing;
        }
        if(remove) remove_method(id);
    }
    return true;
}
bool InputSystem::detach(const std::string &id,const std::string &player) {
    {
        auto i=methods_.find(id);
        if(i==methods_.end()||i->second.removing) return false;
        auto a=i->second.attached.find(player); if(a==i->second.attached.end()) return false;
        i->second.attached.erase(a);
        selected_[player].erase(id);
        i->second.pending_detached.insert(player);
    }
    cancel_method(id,player);
    bool notify=false;
    {
        const auto current=methods_.find(id);
        notify=current!=methods_.end() && current->second.pending_detached.count(player);
    }
    if(notify) notify_detached(id,player);
    return true;
}
bool InputSystem::remove_method(const std::string &id) {
    std::vector<std::string> players;
    {
        auto i=methods_.find(id); if(i==methods_.end()) return false;
        if(i->second.removing) return true;
        if(i->second.lifecycle_callback_depth) { i->second.pending_remove=true; return true; }
        i->second.removing=true;
        for(const auto &a:i->second.attached) players.push_back(a.first);
        for(const auto &a:i->second.pending_detached)
            if(std::find(players.begin(),players.end(),a)==players.end()) players.push_back(a);
        i->second.attached.clear();
        i->second.pending_detached.clear();
        for(auto &p:selected_) p.second.erase(id);
    }
    for(const auto &player:players) cancel_method(id,player);
    for(const auto &player:players) {
        InputMethod *method=nullptr;
        {
            auto current=methods_.find(id);
            if(current==methods_.end()) return true;
            ++current->second.lifecycle_callback_depth;
            method=current->second.method.get();
        }
        method->on_detached(player); // removing flag keeps the method alive through this callback
        auto current=methods_.find(id);
        if(current!=methods_.end() && current->second.lifecycle_callback_depth)
            --current->second.lifecycle_callback_depth;
    }
    auto current=methods_.find(id);
    if(current==methods_.end()) return true;
    current->second.method->owner_=nullptr;
    current->second.method->registered_id_.clear();
    if(current->second.active_calls==0) methods_.erase(current);
    return true;
}
void InputSystem::notify_detached(const std::string &id,const std::string &player) {
    InputMethod *method=nullptr;
    {
        auto i=methods_.find(id); if(i==methods_.end()||!i->second.pending_detached.count(player)) return;
        ++i->second.lifecycle_callback_depth;
        method=i->second.method.get();
    }
    method->on_detached(player); // callback depth defers any nested removal
    bool remove=false;
    {
        auto i=methods_.find(id);
        if(i==methods_.end()) return;
        if(i->second.lifecycle_callback_depth) --i->second.lifecycle_callback_depth;
        i->second.pending_detached.erase(player);
        remove=i->second.pending_remove && i->second.lifecycle_callback_depth==0 && !i->second.removing;
    }
    if(remove) remove_method(id);
}
bool InputSystem::select(const std::string &id,const std::string &player,bool on) {
    bool available=false;
    {
        const auto i=methods_.find(id);
        available=i!=methods_.end() && allowed_for_player(i->second);
    }
    if(!available) return false;
    if(on) return attach(id,player);
    if(method_selected(id,player)) return detach(id,player);
    return true;
}
bool InputSystem::configure(const std::string &id,const std::string &player,const MethodSettings &s) {
    InputMethod *method=nullptr;
    {
        auto i=methods_.find(id); if(i==methods_.end()||player.empty()||i->second.removing) return false;
        ++i->second.lifecycle_callback_depth;
        method=i->second.method.get();
    }
    const bool configured=method->configure(s); // callback depth defers method deletion
    bool remove=false;
    {
        auto i=methods_.find(id);
        if(i==methods_.end()) return false;
        if(i->second.lifecycle_callback_depth) --i->second.lifecycle_callback_depth;
        if(configured && !i->second.removing) i->second.method->settings_=s;
        remove=i->second.pending_remove && i->second.lifecycle_callback_depth==0 && !i->second.removing;
    }
    if(remove) remove_method(id);
    return configured;
}
bool InputSystem::player_add(const std::string &id,std::unique_ptr<InputMethod> method,const std::string &player,const std::string &selection_group) {
    if(policy_!=InputPolicy::OPEN||id.empty()||player.empty()||methods_.count(id)||!method) return false;
    if(!register_method(id,std::move(method),true,true,selection_group)) return false;
    methods_[id].player_created=true;
    methods_[id].created_for_player=player;
    return attach(id,player);
}
bool InputSystem::player_remove(const std::string &id,const std::string &player) {
    if(policy_!=InputPolicy::OPEN) return false;
    bool created=false;
    {
        const auto i=methods_.find(id);
        if(i==methods_.end()||!i->second.attached.count(player)) return false;
        if(i->second.player_created && i->second.created_for_player!=player) return false;
        created=i->second.player_created;
    }
    if(!detach(id,player)) return false;
    return created ? remove_method(id) : true;
}
bool InputSystem::player_select(const std::string &id,const std::string &player,bool on) {
    if(policy_==InputPolicy::NONE) return false;
    bool permitted=false;
    {
        const auto i=methods_.find(id);
        permitted=i!=methods_.end() && allowed_for_player(i->second) &&
            (!i->second.player_created || i->second.created_for_player==player) &&
            (policy_!=InputPolicy::RESTRICTED || i->second.developer_allowed);
    }
    return permitted && select(id,player,on);
}
bool InputSystem::player_configure(const std::string &id,const std::string &player,const MethodSettings &s) {
    if(policy_==InputPolicy::NONE) return false;
    bool permitted=false;
    {
        const auto i=methods_.find(id);
        permitted=i!=methods_.end() && allowed_for_player(i->second) && i->second.player_configurable &&
            (!i->second.player_created || i->second.created_for_player==player) &&
            (policy_!=InputPolicy::RESTRICTED || i->second.developer_allowed);
    }
    return permitted && configure(id,player,s);
}
uint64_t InputSystem::add_interceptor(int priority,Interceptor fn) {
    if(!fn) return 0;
    uint64_t t=next_token_++;
    Hook h; h.priority=priority; h.order=t; h.interceptor=std::move(fn);
    hooks_.emplace(t,std::move(h));
    return t;
}
uint64_t InputSystem::subscribe(Subscriber fn) {
    if(!fn) return 0;
    uint64_t t=next_token_++;
    Hook h; h.order=t; h.subscriber=std::move(fn);
    hooks_.emplace(t,std::move(h));
    return t;
}
void InputSystem::unsubscribe(uint64_t t){hooks_.erase(t);}
void InputSystem::set_camera(const CameraState &c){context_.ccam=c;}
void InputSystem::set_update_context(uint64_t frame,double time){context_.frame=frame;context_.time_seconds=time;}
InputContext InputSystem::context() const{return context_;}
bool InputSystem::emit(const std::string &id,const std::string &player,InputEvent e) {
    bool accepted=false;
    {
        const auto i=methods_.find(id);
        accepted=i!=methods_.end() && !i->second.removing && i->second.attached.count(player) &&
            method_selected(id,player) && (e.kind!=InputKind::CUSTOM || has_custom_type(e.custom_type)) &&
            !(policy_==InputPolicy::NONE && i->second.player_configurable);
    }
    if(!accepted) return false;
    (void)emit_processed(id,player,std::move(e));
    return true; // API compatibility: true means accepted from a valid attached source.
}
bool InputSystem::emit_processed(const std::string &id,const std::string &player,InputEvent e) {
    double timestamp=0;
    {
        const auto i=methods_.find(id);
        if(i==methods_.end()||i->second.removing||!i->second.attached.count(player)||!method_selected(id,player)) return false;
        if(e.kind==InputKind::CUSTOM && !has_custom_type(e.custom_type)) return false;
        if(policy_==InputPolicy::NONE && i->second.player_configurable) return false;
        timestamp=context_.time_seconds;
    }
    e.method_id=id; e.player_id=player; e.sequence=sequence_++; e.timestamp_seconds=timestamp;
    return dispatch(std::move(e),true);
}
bool InputSystem::dispatch(InputEvent e,bool track_state) {
    e.sequence=e.sequence?e.sequence:sequence_++;
    std::vector<Hook> interceptors,subscribers;
    for(const auto &it:hooks_) {
        if(it.second.interceptor) interceptors.push_back(it.second);
        if(it.second.subscriber) subscribers.push_back(it.second);
    }
    std::stable_sort(interceptors.begin(),interceptors.end(),[](const Hook &a,const Hook &b){
        return a.priority==b.priority?a.order<b.order:a.priority<b.priority;
    });
    const bool cancelling=e.phase==InputPhase::CANCELLED;
    const InputContext dispatch_context=context_;
    auto source_live=[this,&e]() {
        auto method=methods_.find(e.method_id);
        return method!=methods_.end() && method->second.attached.count(e.player_id) && method_selected(e.method_id,e.player_id);
    };
    for(auto &hook:interceptors) {
        if(hook.interceptor(e,dispatch_context)==InputDisposition::CONSUME && !cancelling) return false;
        if(!cancelling && !source_live()) return false;
    }
    if(cancelling) { e.phase=InputPhase::CANCELLED; e.active=false; e.amount=0; e.scalar=0; }
    if(!cancelling && !source_live()) return false;
    e.direction.x=clamp(e.direction.x,-1,1); e.direction.y=clamp(e.direction.y,-1,1); e.direction.z=clamp(e.direction.z,-1,1);
    e.amount=clamp(e.amount,0,1);
    e.scalar=e.kind==InputKind::TRIGGER?clamp(e.scalar,0,1):clamp(e.scalar,-1,1);
    if(track_state) {
        const auto key=state_key(e);
        if(e.phase==InputPhase::PRESSED||e.phase==InputPhase::HELD||
           (e.phase==InputPhase::VALUE&&e.active)) held_[key]=e;
        else if(e.phase==InputPhase::RELEASED||e.phase==InputPhase::CANCELLED||!e.active) held_.erase(key);
    }
    bool delivered=false;
    for(auto &hook:subscribers) {
        if(!cancelling && !source_live()) return delivered;
        hook.subscriber(e,dispatch_context);
        delivered=true;
    }
    return true;
}
void InputSystem::cancel_method(const std::string &id,const std::string &player) {
    std::vector<InputEvent> cancellations;
    for(auto it=held_.begin();it!=held_.end();) {
        if(it->second.method_id==id&&it->second.player_id==player) {
            InputEvent cancelled=it->second;
            cancelled.phase=InputPhase::CANCELLED; cancelled.active=false; cancelled.amount=0; cancelled.scalar=0;
            cancellations.push_back(std::move(cancelled));
            it=held_.erase(it);
        } else ++it;
    }
    // Clear all held state before invoking user code. Cancellation subscribers
    // may recursively detach/remove methods or change policy.
    for(auto &cancelled:cancellations) dispatch(std::move(cancelled));
}
bool InputSystem::method_available(const std::string &id) const {
    auto i=methods_.find(id); return i!=methods_.end()&&allowed_for_player(i->second);
}
bool InputSystem::method_selected(const std::string &id,const std::string &p) const {
    auto i=selected_.find(p); if(i==selected_.end())return false; auto j=i->second.find(id); return j!=i->second.end()&&j->second;
}
size_t InputSystem::available_count(const std::string &p) const { return methods_for(p).size(); }
size_t InputSystem::selected_count(const std::string &p) const { auto i=selected_.find(p); return i==selected_.end()?0:i->second.size(); }
std::vector<std::string> InputSystem::methods_for(const std::string &p) const {
    std::vector<std::string> result; if(policy_==InputPolicy::NONE)return result;
    for(const auto &m:methods_) if(allowed_for_player(m.second) && (!m.second.player_created || m.second.created_for_player==p)) result.push_back(m.first);
    (void)p; return result;
}
std::vector<InputMethodInfo> InputSystem::menu_methods(const std::string &p) const {
    std::vector<InputMethodInfo> result;
    if(policy_==InputPolicy::NONE) return result;
    for(const auto &m:methods_) if(allowed_for_player(m.second) && (!m.second.player_created || m.second.created_for_player==p)) {
        InputMethodInfo info; info.id=m.first; info.display_name=m.second.method->display_name(); info.selection_group=m.second.selection_group;
        info.selected=method_selected(m.first,p); info.configurable=m.second.player_configurable;
        result.push_back(std::move(info));
    }
    return result;
}
std::string InputSystem::menu_status(const std::string &p) const {
    if(available_count(p)==0)return "The developer has removed all input methods.";
    if(selected_count(p)==0)return "No input method selected.";
    return "Input methods available and selected.";
}
} // namespace myx
