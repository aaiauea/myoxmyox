/* SPDX-License-Identifier: GPL-3.0-only */
/* Public, controller-independent input API for Myoxmyox. */
#ifndef MYX_INPUT_H
#define MYX_INPUT_H
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace myx {

enum class InputPolicy { OPEN, RESTRICTED, NONE };
enum class InputKind { DIRECTION_2D, DIRECTION_3D, AXIS, BUTTON, TRIGGER, ACTION, CUSTOM };
enum class InputPhase { PRESSED, HELD, RELEASED, CANCELLED, VALUE };
enum class InputDisposition { PASS, CONSUME };
enum class MethodKind { JOYSTICK, DPAD, CUSTOM };

struct Vec2 { float x = 0, y = 0; };
struct Vec3 { float x = 0, y = 0, z = 0; };
struct CameraState { Vec3 position{}; float rotation_xyzw[4] = {0,0,0,1}; bool valid = false; };
struct InputContext { CameraState ccam{}; uint64_t frame = 0; double time_seconds = 0; };

/* Direction values are normalized to [-1,1]. `amount` is [0,1]. The camera
 * remains separate: consumers choose whether/how to interpret input relative
 * to ccam. `custom` allows versionable developer payloads. */
struct InputEvent {
    InputKind kind = InputKind::DIRECTION_2D;
    InputPhase phase = InputPhase::VALUE;
    Vec3 direction{};
    float amount = 0;
    float scalar = 0;                 // axes / triggers, normally [-1,1] / [0,1]
    bool active = false;             // neutral and inactive are distinct
    std::string control;             // e.g. "move", "jump", developer action name
    std::string custom_type;         // registered schema/type id for CUSTOM payloads
    std::string method_id;
    std::string player_id;
    std::string device;
    uint64_t sequence = 0;
    double timestamp_seconds = 0;
    std::vector<uint8_t> custom;
};

struct MethodSettings { std::map<std::string, double> numbers; std::map<std::string, std::string> text; };
struct InputMethodInfo { std::string id; std::string display_name; std::string selection_group; bool selected = false; bool configurable = false; };

class InputSystem;
class InputMethod {
public:
    virtual ~InputMethod() = default;
    virtual MethodKind kind() const noexcept = 0;
    virtual const char *type_id() const noexcept = 0;
    virtual const char *display_name() const noexcept = 0;
    virtual bool configure(const MethodSettings &settings) = 0;
    virtual void on_attached(const std::string &player) { (void)player; }
    virtual void on_detached(const std::string &player) { (void)player; }
    const MethodSettings &settings() const noexcept { return settings_; }
protected:
    class CallScope {
    public:
        CallScope(const CallScope &) = delete;
        CallScope &operator=(const CallScope &) = delete;
        CallScope(CallScope &&other) noexcept;
        ~CallScope();
    private:
        friend class InputMethod;
        explicit CallScope(InputMethod *method);
        InputMethod *method_ = nullptr;
        InputSystem *owner_ = nullptr;
        std::string id_;
        bool active_ = false;
    };
    /* Protect this source across synchronous callbacks that may remove it.
       Custom InputMethod operations which call emit() and then touch their
       state should hold this scope for the whole operation. */
    CallScope call_scope() { return CallScope(this); }
    /* Returns dispatch propagation status (false if the source is invalid or
       dispatch is consumed/invalidated). This differs from InputSystem::emit(),
       which reports source acceptance before callbacks and remains true even
       for consumed events. */
    bool emit(InputEvent event, const std::string &player = "default");
private:
    friend class InputSystem;
    InputSystem *owner_ = nullptr;
    std::string registered_id_;
    MethodSettings settings_;
    void end_call(InputSystem *owner, const std::string &id);
};

class VirtualJoystick final : public InputMethod {
public:
    MethodKind kind() const noexcept override { return MethodKind::JOYSTICK; }
    const char *type_id() const noexcept override { return "myoxmyox.virtual_joystick"; }
    const char *display_name() const noexcept override { return "Virtual joystick"; }
    bool configure(const MethodSettings &settings) override;
    float sensitivity() const noexcept { return sensitivity_; }
    void on_detached(const std::string &player) override;
    /* Submit normalized stick displacement. Coordinates use x=right, y=forward. */
    bool set_displacement(float x, float y, const std::string &player = "default", const char *control = "move");
    /* Legacy scalar C API path: preserve its exact clamped values while still
       passing through interceptors and the processed-event subscriber chain. */
    bool set_legacy_move(float strafe, float forward, const std::string &player = "default");
    bool release(const std::string &player = "default", const char *control = "move");
private:
    float deadzone_ = 0.12f, sensitivity_ = 1.0f;
    std::map<std::pair<std::string, std::string>, bool> active_;
};

class DPad final : public InputMethod {
public:
    MethodKind kind() const noexcept override { return MethodKind::DPAD; }
    const char *type_id() const noexcept override { return "myoxmyox.dpad"; }
    const char *display_name() const noexcept override { return "D-pad"; }
    bool configure(const MethodSettings &settings) override;
    void on_detached(const std::string &player) override;
    /* Bit flags: up=1, down=2, left=4, right=8. Opposites cancel; diagonals
       are normalized to full total magnitude. */
    bool set_buttons(uint8_t mask, const std::string &player = "default", const char *control = "move");
private:
    std::map<std::string, uint8_t> previous_;
};

class InputSystem {
public:
    using Interceptor = std::function<InputDisposition(InputEvent &, const InputContext &)>;
    using Subscriber = std::function<void(const InputEvent &, const InputContext &)>;
    explicit InputSystem(InputPolicy policy = InputPolicy::RESTRICTED);
    ~InputSystem();
    InputSystem(const InputSystem &) = delete;
    InputSystem &operator=(const InputSystem &) = delete;

    InputPolicy policy() const noexcept { return policy_; }
    void set_policy(InputPolicy policy);
    /* Developer registration/attachment is always available. IDs must be unique. */
    bool register_method(const std::string &id, std::unique_ptr<InputMethod> method,
                         bool developer_allowed = true, bool player_configurable = false,
                         const std::string &selection_group = {});
    bool register_custom_type(const std::string &type_id);
    bool has_custom_type(const std::string &type_id) const;
    bool attach(const std::string &id, const std::string &player);
    bool detach(const std::string &id, const std::string &player);
    bool remove_method(const std::string &id);
    bool select(const std::string &id, const std::string &player, bool selected);
    bool configure(const std::string &id, const std::string &player, const MethodSettings &settings);
    /* Player-facing operations enforce policy and allowed-method metadata. */
    bool player_add(const std::string &id, std::unique_ptr<InputMethod> method, const std::string &player,
                    const std::string &selection_group = {});
    bool player_remove(const std::string &id, const std::string &player);
    bool player_select(const std::string &id, const std::string &player, bool selected);
    bool player_configure(const std::string &id, const std::string &player, const MethodSettings &settings);

    uint64_t add_interceptor(int priority, Interceptor callback);
    uint64_t subscribe(Subscriber callback);
    void unsubscribe(uint64_t token);
    void set_camera(const CameraState &camera);
    void set_update_context(uint64_t frame, double time_seconds);
    InputContext context() const;
    /* Returns true when a valid attached/selected source is accepted for
       dispatch; consumption by an interceptor does not change this result. */
    bool emit(const std::string &id, const std::string &player, InputEvent event);
    bool method_available(const std::string &id) const;
    bool method_selected(const std::string &id, const std::string &player) const;
    size_t available_count(const std::string &player) const;
    size_t selected_count(const std::string &player) const;
    std::vector<std::string> methods_for(const std::string &player) const;
    std::vector<InputMethodInfo> menu_methods(const std::string &player) const;
    /* Menu view model exposes the three required states without conflating them. */
    std::string menu_status(const std::string &player) const;
private:
    friend class InputMethod;
    struct Entry {
        std::unique_ptr<InputMethod> method;
        bool developer_allowed = true;
        bool player_configurable = false;
        bool player_created = false;
        bool removing = false;
        bool pending_remove = false;
        size_t lifecycle_callback_depth = 0;
        size_t active_calls = 0;
        std::set<std::string> pending_detached;
        std::string created_for_player;
        std::string selection_group;
        std::map<std::string, bool> attached;
    };
    struct Hook {
        int priority = 0;
        uint64_t order = 0;
        Interceptor interceptor;
        Subscriber subscriber;
    };
    bool allowed_for_player(const Entry &entry) const;
    bool begin_method_call(const std::string &id, InputMethod *method);
    void end_method_call(const std::string &id, InputMethod *method);
    bool emit_processed(const std::string &id, const std::string &player, InputEvent event);
    void cancel_method(const std::string &id, const std::string &player);
    void notify_detached(const std::string &id, const std::string &player);
    bool dispatch(InputEvent event, bool track_state = false);
    InputPolicy policy_;
    InputContext context_{};
    uint64_t next_token_ = 1, sequence_ = 1, policy_epoch_ = 0;
    std::map<std::string, Entry> methods_;
    std::set<std::string> custom_types_;
    std::map<std::string, std::map<std::string, bool>> selected_;
    std::map<uint64_t, Hook> hooks_;
    std::map<std::tuple<std::string, std::string, std::string, int>, InputEvent> held_;
};

} // namespace myx
#endif
