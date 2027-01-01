# Myoxmyox

> **The previous implementation has been retired. A rewrite is beginning.**

Myoxmyox is an experimental, Android-first game platform inspired by the freedom and
extensibility of user-created game platforms.

## Project reset

The previous implementation grew in directions that made its architecture difficult
to maintain and its continued development unnecessarily expensive. Rather than keep
patching a foundation that no longer serves the project, the owner has deliberately
cleared the implementation and is starting again.

This is an intentional project decision. It is not an accidental deletion, an
unprovoked action by an automated agent, or a claim that the previous work had no
value.

The old implementation has been removed from the current `main` tree. Its Git
history remains available, so previous code, experiments, documentation, and design
decisions can still be inspected for reference. Nothing from that implementation
should be assumed to be part of the new architecture.

## What comes next

The rewrite will establish a smaller, coherent foundation before rebuilding
higher-level features. Architecture and subsystem boundaries will be decided
deliberately, and implementation will proceed in independently reviewable steps.

The intended direction remains:

- An Android-first game platform.
- A game runtime and API for creating games.
- A launcher and player-facing interface.
- Character creation and customization.
- Extensible graphics and other game systems.
- Desktop development and testing support.

These are project goals, not promises that the features currently exist. The new
implementation has not been started yet, and there are no working build or run
instructions at this stage.

## Development principles

- Prefer a small working foundation over a broad unfinished framework.
- Keep subsystem interfaces explicit and responsibilities separate.
- Treat Mini3 as an upstream dependency with a clearly defined integration boundary.
- Do not add abstractions or features solely because an agent can generate them.
- Make agent tasks narrow, specified, and independently reviewable.
- Inspect actual changes and test behavior; summaries and green CI are not sufficient
  proof of correctness.
- Preserve useful lessons from the previous implementation without inheriting its
  architecture by default.

## Contributing

The rewrite is in its planning stage. Please do not base new contributions on the
retired implementation or assume its old APIs and directory structure will return.
Once the new foundation and contribution workflow are established, this section
will be updated with concrete instructions.

## License

Myoxmyox is licensed under the GNU General Public License v3.0 only. See
[LICENSE](LICENSE).
