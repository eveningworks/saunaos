---
paths:
  - "kernel/**"
  - "userland/**"
---

# The sandbox

Loads only when a matching file is read or edited.

- **A program parsing hostile input pledges before the first byte**, or
  refuses to run (`docs/conventions/kernel-processes.md`, `abi/sandbox_abi.h`).
- **`shm_unlink` is the CREATOR's alone** (-EPERM otherwise), and a
  uchan server adopts a ring only from the pid that made it.
