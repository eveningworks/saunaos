# docs/

SaunaOS's documentation, by role. Start at the root `README.md` for what
the OS is; `CLAUDE.md` has the rules a change has to follow.

| Folder | What is in it |
|---|---|
| [roadmap/](roadmap/) | what is left to build ([roadmap.md](roadmap/roadmap.md)), what is built ([roadmap-done.md](roadmap/roadmap-done.md)), the long form of both, what is broken ([bugs.md](roadmap/bugs.md)) and what goes red for no known reason ([test-flakes.md](roadmap/test-flakes.md)) |
| [design/](design/) | a staged plan per area (`<area>-design.md`), often with the case against, and the on-disk specs (`tfs3-spec.md`) |
| [guides/](guides/) | how to do something: build, set up a machine, test, write a driver or a GUI app, write release notes |
| [reference/](reference/) | what is there, looked up rather than read through: features, devices, boot flags, the filesystem layout, settings, the ring-3 toolkit |
| [decisions/](decisions/) | why SaunaOS works the way it does, indexed by [decisions.md](decisions.md) |
| [conventions/](conventions/) | the conventions by area, indexed by [conventions/INDEX.md](conventions/INDEX.md) |
| [commands/](commands/) | a page per shell command, indexed by [commands.md](commands.md); also staged onto the disk, where Help and `doc` read them |
| [tools/](tools/) | the full entry for each script under `tools/`, indexed by [tools.md](tools.md) |

Also at the top: [architecture.md](architecture.md), which directory
holds what and why, and [gui-guidelines.md](gui-guidelines.md), how the
GUI looks and behaves -- binding for anything drawn.
