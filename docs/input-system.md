# Myoxmyox input system

The input system is an engine service, not a character-controller feature.
Input sources publish typed events; games decide whether those events move a
character, move a camera, change a menu, or do something else. The current
camera is delivered separately as `InputContext::ccam` (position, quaternion,
valid flag), never baked into a source's raw direction.

## Native method API

Include `runtime/myx_input.h` and link the engine runtime. A custom method owns
its source-specific state and emits through the common manager; it need not
know about a character controller:

```cpp
class InteractMethod final : public myx::InputMethod {
public:
    myx::MethodKind kind() const noexcept override { return myx::MethodKind::CUSTOM; }
    const char *type_id() const noexcept override { return "example.interact"; }
    const char *display_name() const noexcept override { return "Interact key"; }
    bool configure(const myx::MethodSettings &) override { return true; }
    void press() {
        auto call = call_scope(); // pin this method across synchronous callbacks
        myx::InputEvent e;
        e.kind = myx::InputKind::ACTION;
        e.phase = myx::InputPhase::PRESSED;
        e.control = "interact";
        e.active = true;
        emit(std::move(e), "player-1");
    }
};

myx::InputSystem input(myx::InputPolicy::RESTRICTED);
input.register_method("example.interact", std::make_unique<InteractMethod>(),
                      true, false); // game-allowed; not player-created
input.attach("example.interact", "player-1");
const auto subscription = input.subscribe([](const auto &event, const auto &ctx) {
    if (event.kind == myx::InputKind::ACTION && event.control == "interact") {
        // Run any game behavior here; no Myoxmyox controller is involved.
    }
});
```

`InputSystem` supports registering, attaching, detaching, removing, selecting,
and configuring methods. Registration and direct attachment are developer
operations. `player_add`, `player_remove`, `player_select`, and
`player_configure` are native C++ player-facing operations and enforce policy.
Player-created methods are scoped to their creator: other players do not see
or select/configure/remove them. A method can be detached/removed at any time;
held events are sent to consumers as `CANCELLED`, then source lifecycle hooks
are reset. Reattaching a built-in
method therefore begins with fresh state. Optional selection groups make
selection exclusive per player while keeping all grouped methods available;
register a method with the same non-empty group identifier to opt into that
behavior. The built-in joystick and D-pad use the `primary` group.

`InputEvent` supports 2D/3D directions, axes, buttons, triggers, actions and
custom payload bytes. Directions are component-bounded to [-1,1], `amount` is
[0,1], axis values conventionally use [-1,1], trigger values [0,1], and digital
inputs use amount 1. `active=false` is a neutral/inactive state; `VALUE` with
zero amount is distinct from a release/cancellation. Each event has a control,
method/player identifiers, device metadata, sequence number and timestamp.
`InputContext` adds the current frame/time and camera state. Unknown/custom
fields are optional rather than assumed to exist on every method.

`InputSystem::emit(id, player, event)` returns **source acceptance**: `true`
means the ID is a valid attached/selected source and the event passed input
validation. It remains `true` if an interceptor later consumes the event. The
protected `InputMethod::emit(event, player)` returns the **dispatch propagation
result** instead: it is `false` when the source is invalid or dispatch is
consumed/invalidated before subscriber delivery, and `true` when dispatch
proceeds without consumption (including when there are no subscribers). The distinction is intentional and
preserves existing `InputSystem::emit` behavior; callers must not interpret
either result as a count of subscribers invoked.

`InputSystem` and its registered methods are not internally synchronized.
Mutations, event dispatch, lifecycle operations and reads must be serialized
by the host/game owner thread. Callbacks are synchronous and can re-enter the
system; mutation-safe cancellation snapshots are used, but callbacks should
still avoid unbounded recursive event dispatch. Platform adapters should queue
cross-thread input commands to the owner thread rather than add locks around
synchronous callbacks. A custom method operation that can be removed by a
synchronous subscriber must hold `auto call = call_scope();` for the operation;
that pins the source until it exits, while the system immediately marks it
unavailable and defers destruction.

### Processing order

Interceptors execute synchronously before subscribers, in ascending integer
priority; ties use registration order. Each interceptor may transform the
numeric event fields, return `PASS`, or return `CONSUME`. A consumed event is
not delivered to later interceptors or subscribers. Passing events are clamped
to the documented numeric ranges before subscribers run. Hook registration is
snapshot-based for the current dispatch, so adding/removing hooks during a
callback affects the next event. Unsubscribe with the returned token.

## Built-ins

`VirtualJoystick::set_displacement(x, y, player)` accepts normalized x-right,
y-forward displacement. Its default 0.12 deadzone remaps remaining travel to
[0,1]; sensitivity is configurable (`deadzone` [0,1), `sensitivity` (0,4]).
It emits pressed/held/released direction events, and release/detach produces a
neutral or cancelled state. The legacy `myx_runtime_set_move` C entry point
retains its clamped scalar values (without applying joystick calibration), but
now publishes them through the same intercept/subscribe pipeline; processed
movement is written only by the runtime subscriber, so transformed values are
respected and consumed events do not alter movement.

`DPad::set_buttons(mask, player)` uses up=1, down=2, left=4, right=8. It emits
individual button edges/held states and a full-strength 2D direction; opposite
keys cancel and diagonals are unit-normalized. These are sources only—they do
not call movement code.

## Permission policies

- `OPEN`: player-facing APIs may add/remove player-created methods, select
  available methods and configure them.
- `RESTRICTED`: players can only select/configure developer-registered methods
  explicitly marked as allowed. Player-created methods are removed on policy
  transition to this mode.
- `NONE`: the standard player-configurable method list is unavailable and
  player add/remove/select/configure calls fail. Managed methods are detached
  with cancellation. Developers may still build independent custom interaction
  systems and may directly attach non-player-configurable methods.

The C game ABI can set/query the policy, register custom payload type IDs,
register/attach/detach/remove game-defined C source methods, emit typed events,
and subscribe/intercept through optional tail members of `myx_game_api`
(`struct_size` must be checked). A C method emits only while attached and
selected; custom payloads require a registered type ID. C interceptors can set
`remap_control` or transform numeric values. Event string/payload pointers are
borrowed only during callbacks. The extended native C++ API additionally
supports player-created method objects and source-specific lifecycle/config
callbacks; no C++ runtime objects cross the `.myxm` module ABI. Player-created
method operations are intentionally deferred from the C Game API: the current
C ABI accepts developer-defined source descriptors and does not transfer
ownership of native method objects or expose player-created lifecycle objects.
Its append-only, size-checked table remains unchanged by this deferral.

A C game can register a custom type/method, attach it to a player, and publish
an action without a controller:

```c
api->input_register_custom_type("example.inventory_event");
api->input_method_register("example.inventory", "Inventory", 1, 0);
api->input_method_attach("example.inventory", "player-1");

myx_input_event event = {0};
event.struct_size = sizeof(event);
uint8_t payload[] = {1};
event.kind = MYX_INPUT_CUSTOM;
event.phase = MYX_INPUT_VALUE;
event.active = 1;
event.control = "inventory.toggle";
event.custom_type = "example.inventory_event";
event.custom_data = payload;
event.custom_size = sizeof(payload);
api->input_method_emit("example.inventory", "player-1", &event);
```

Use `input_unsubscribe(token)` for callbacks when a game subsystem shuts down;
method removal/detachment emits cancellation for active events first.

## Android in-game menu

The Android game host adds a Menu button and lists methods registered with the
engine rather than assuming a fixed set. It shows the exact empty-list message
when policy/availability leaves no options, the separate “No input method
selected.” message when options exist but are unchecked, and selection/settings
controls when methods are available. The joystick is the default selected method; joystick
and D-pad remain available as mutually exclusive `primary` choices. The
sensitivity slider is initialized from the native configured value and saves
using its existing 0.25–2.25 UI range. The D-pad control pad appears only while
that method is selected. The engine enforces policy and selection-group rules
even if a UI control is bypassed.
