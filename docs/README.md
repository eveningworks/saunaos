# docs/

SaunaOS's documentation, by role. Start at the root `README.md` for what
the OS is; `CLAUDE.md` has the rules a change has to follow.

## Start here

Read in order; stop when you have what you need.

| To... | Read |
|---|---|
| find whether a doc already covers something | `tools/t docs <words>` -- every headline: headings, roadmap items, conventions |
| understand what SaunaOS is | `../README.md`, [reference/features.md](reference/features.md), [architecture.md](architecture.md) |
| build it and boot it | [guides/development-setup.md](guides/development-setup.md), [guides/building.md](guides/building.md), [reference/boot-flags.md](reference/boot-flags.md) |
| prove a change works | [guides/testing.md](guides/testing.md), then [tools.md](tools.md) for the tool that answers your question |
| find out why a test went red | [tools.md](tools.md)'s question table (`test_history.py` first), [roadmap/test-flakes.md](roadmap/test-flakes.md), [roadmap/bugs.md](roadmap/bugs.md) |
| change anything | [conventions/INDEX.md](conventions/INDEX.md), then that area's `conventions/<area>.md`, then [decisions.md](decisions.md) for why it is the way it is |
| change something in the kernel | [design/README.md](design/README.md) for the area's design doc, [reference/settings-and-queries.md](reference/settings-and-queries.md), [reference/filesystem-layout.md](reference/filesystem-layout.md) |
| write a GUI app or widget | [gui-guidelines.md](gui-guidelines.md) (binding), [guides/gui-app-tutorial.md](guides/gui-app-tutorial.md), [reference/toolkit.md](reference/toolkit.md) |
| write a driver | [guides/driver-guide.md](guides/driver-guide.md), [reference/devices.md](reference/devices.md) |
| pick what to build next | [roadmap/roadmap.md](roadmap/roadmap.md) (its At a glance table and Next up), then the area's design doc |

## Folders

| Folder | What is in it |
|---|---|
| [roadmap/](roadmap/) | what is left to build ([roadmap.md](roadmap/roadmap.md)), what is built ([roadmap-done.md](roadmap/roadmap-done.md)), the long form of both, what is broken ([bugs.md](roadmap/bugs.md)) and what goes red for no known reason ([test-flakes.md](roadmap/test-flakes.md)) |
| [design/](design/) | a staged plan per area (`<area>-design.md`), often with the case against, and the on-disk specs (`tfs3-spec.md`); [its README](design/README.md) lists them by status |
| [guides/](guides/) | how to do something: build, set up a machine, test, write a driver or a GUI app, write release notes |
| [reference/](reference/) | what is there, looked up rather than read through: features, devices, boot flags, the filesystem layout, settings, the ring-3 toolkit |
| [decisions/](decisions/) | why SaunaOS works the way it does, indexed by [decisions.md](decisions.md) |
| [conventions/](conventions/) | the conventions by area, indexed by [conventions/INDEX.md](conventions/INDEX.md) |
| [commands/](commands/) | a page per shell command, indexed by [commands.md](commands.md); also staged onto the disk, where Help and `doc` read them |
| [tools/](tools/) | the full entry for each script under `tools/`, indexed by [tools.md](tools.md) |

Also at the top: [architecture.md](architecture.md), which directory
holds what and why, and [gui-guidelines.md](gui-guidelines.md), how the
GUI looks and behaves -- binding for anything drawn.
