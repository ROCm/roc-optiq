# AGENTS.md - Remote/SSH (src/view/src/remote)

Use this when changing SSH sessions, remote browsing, or transfers. `src/view/AGENTS.md` and the root `AGENTS.md` still apply; the contracts are in comments in `rocprofvis_ssh_session.h`. Built only with `-DROCPROFVIS_ENABLE_REMOTE=ON`.

- One `SshSession` operation at a time. After a failure, wait for `IsIdle()` before starting the next phase.
- `IsConnected()` does not mean authenticated; check `IsAuthenticated()`.
- Auth prompts and host-key checks are drawn by `RenderSshAuthModals`. A session drawn inside its owner's modal calls `SetAuthModalSelfManaged(true)`, or the second top-level modal dismisses the owner's.
- Filter `AppMonitor` events by operation ID; several phases emit the same event type.
- SSH passwords and passphrases go only through `SecretStore`.
