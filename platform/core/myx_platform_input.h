/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_input.h - Native input / event integration.
 *
 * A platform adapter translates its native events (Android touch, desktop
 * keyboard/gamepad, DOM pointer events, UIKit touch, ...) into the typed input
 * model (runtime/myx_input.h). This interface names the state an adapter may
 * drive. The runtime input system is intentionally single-thread-affine: the
 * adapter is responsible for marshalling calls onto the runtime owner thread
 * (Android queues UI commands to its render thread; a desktop adapter pumps
 * events on the loop thread). No lock is added inside InputSystem to paper over
 * a cross-thread adapter.
 */
#ifndef MYX_PLATFORM_INPUT_H
#define MYX_PLATFORM_INPUT_H

namespace myx {

class PlatformInputAdapter {
public:
    virtual ~PlatformInputAdapter() = default;

    /* Normalized movement in [-1, 1]. */
    virtual void set_move(float forward, float strafe) = 0;

    /* Game action id (MYX_ACTION_*) down state. */
    virtual void set_action(int action, int down) = 0;
};

} /* namespace myx */

#endif /* MYX_PLATFORM_INPUT_H */
