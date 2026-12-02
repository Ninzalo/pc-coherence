# Architecture Decision Records (ADRs)

ADRs in this repository are organized **by product tree / decision
directory**, and each directory is its own numbered series:

- `docs/decisions/` — **cross-cutting** repo-level decisions (they concern
  the whole repository, not one tree).
- `remote-windows-host/docs/decisions/` — the **Windows Host** series.
- `remote-windows-client/docs/decisions/` — the **macOS Client** series.

## Numbering scheme (read this first)

The numbers are **not globally unique** across the three directories — the
cross-cutting root series and the Host series were started in parallel and
reuse a few numbers (0001, 0008, 0009). Treat each directory as its own
namespace. Consequences:

- A bare `ADR-NNNN` reference is **ambiguous** whenever the number appears in
  more than one directory (e.g. `ADR-0008` is the root *single-repo-layout*
  ADR **and** the Host *mvp-media-transport* ADR). **Prefer path-qualified
  references** (`docs/decisions/ADR-0008-single-repo-layout.md`) in any
  document that lives at the repo root or spans both trees.
- The **single-repository topology** decision is recorded in two places on
  purpose and is the *same* decision, not two:
  - `docs/decisions/ADR-0008-single-repo-layout.md` — the cross-cutting
    record (kept next to `AGENTS.md`/`README.md`, which reference it), and
  - `remote-windows-host/docs/decisions/ADR-0009-repo-topology.md` — the
    detailed, `git worktree`-verified tree-level record (the one the Host
    agent-tasks and `LOCAL_MODEL_PREFLIGHT.md` cite as "ADR-0009").
  When a root document says "one Git repository, two product trees", it means
  this decision; the exact ADR number depends on which record the reader
  wants.

The Host series (`remote-windows-host/docs/decisions/`, ADR-0001–0009) is the
complete, gapless, canonical series for the Host and is the one referenced by
number inside the Host tree.

## Inventory

### Cross-cutting (root `docs/decisions/`)

| ADR | Title | Date | Status |
|---|---|---|---|
| [ADR-0008](ADR-0008-single-repo-layout.md) | Single repository containing both product trees | 2026-11-23 | accepted |
| [ADR-0009](ADR-0009-mvp-scope-for-current-delivery.md) | Scope of the first full-project delivery | 2026-11-23 | accepted |

### Windows Host (`remote-windows-host/docs/decisions/`)

| ADR | Title | Date | Status |
|---|---|---|---|
| [ADR-0001](../../remote-windows-host/docs/decisions/ADR-0001-transport.md) | Transport — WebRTC media + direct LAN TCP signaling/control | 2026-11-23 | accepted |
| [ADR-0002](../../remote-windows-host/docs/decisions/ADR-0002-wire-format-json-v010.md) | v0.x wire format — length-prefixed JSON over TCP | 2026-11-23 | accepted |
| [ADR-0003](../../remote-windows-host/docs/decisions/ADR-0003-catalog-sources.md) | Application catalog sources | 2026-11-23 | accepted |
| [ADR-0004](../../remote-windows-host/docs/decisions/ADR-0004-power-control.md) | Typed, privileged, non-retriable power control | 2026-11-23 | accepted |
| [ADR-0005](../../remote-windows-host/docs/decisions/ADR-0005-shortcut-adaptation-client-side.md) | Keyboard shortcut adaptation lives in the macOS Client | 2026-11-23 | accepted |
| [ADR-0006](../../remote-windows-host/docs/decisions/ADR-0006-window-relationship-correlation.md) | Auxiliary-window correlation without PID-only evidence | 2026-11-23 | accepted |
| [ADR-0007](../../remote-windows-host/docs/decisions/ADR-0007-codec-h264.md) | Video codec — H.264, hardware acceleration verified | 2026-11-23 | proposed |
| [ADR-0008](../../remote-windows-host/docs/decisions/ADR-0008-mvp-media-transport.md) | MVP media transport — dedicated TCP 47988 channel, H.264, AES-256-GCM (WebRTC deferred) | 2026-11-24 | accepted |
| [ADR-0009](../../remote-windows-host/docs/decisions/ADR-0009-repo-topology.md) | Repository topology — one git repository, two product trees (deviation from plan §4.3) | 2026-11-24 | accepted |

### macOS Client (`remote-windows-client/docs/decisions/`)

| ADR | Title | Date | Status |
|---|---|---|---|
| [ADR-0001](../../remote-windows-client/docs/decisions/ADR-0001-client-build-system-swiftpm.md) | SwiftPM as the Client build system | 2026-11-24 | accepted |
